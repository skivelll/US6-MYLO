#include "mylo/critical_power.hpp"
#include <initializer_list>

namespace mylo::critical {
namespace {
constexpr std::uint32_t half=0x80000000u;
constexpr std::uint32_t format=0x43500101u;
bool usable(const Profile& p) {
    return p.id&&p.critical_mv&&p.critical_mv<p.low_mv&&p.low_mv<p.recover_mv&&
        p.confirm_ms&&p.confirm_ms<half&&p.drain_ms&&p.drain_ms<half&&
        p.max_sample_age_ms&&p.max_sample_age_ms<half&&
        p.usb_stable_ms&&p.usb_stable_ms<half&&p.recover_ms&&p.recover_ms<half&&
        p.max_sample_gap_ms&&p.max_sample_gap_ms<half;
}
std::uint32_t crc_word(std::uint32_t crc,std::uint32_t word) {
    for(unsigned i=0;i<32;++i) {
        const auto carry=(crc^word)&1u;
        crc=(crc>>1)^(carry?0xedb88320u:0);
        word>>=1;
    }
    return crc;
}
std::uint32_t profile_tag(const Profile& p) {
    const std::uint32_t words[]{p.id,p.critical_mv,p.low_mv,p.recover_mv,p.confirm_ms,p.drain_ms,
        p.max_sample_age_ms,p.usb_stable_ms,p.recover_ms,p.max_sample_gap_ms};
    auto crc=0xffffffffu;
    for(const auto word:words)crc=crc_word(crc,word);
    return ~crc;
}
std::uint32_t check(const Record& r) {
    return ~crc_word(crc_word(crc_word(0xffffffffu,r.version),r.profile_tag),
                     static_cast<std::uint32_t>(r.mode));
}
bool blank(const Record& r) {
    return !r.version&&!r.profile_tag&&r.mode==Latch::None&&!r.check;
}
}
Record make_record(const Profile& p,Latch mode) {
    if(!usable(p))return {};
    Record r{format,profile_tag(p),mode,0};
    r.check=check(r);
    return r;
}
bool valid(const Record& r,const Profile& p) {
    return usable(p)&&r.version==format&&r.profile_tag==profile_tag(p)&&
        r.mode<=Latch::Uncertain&&r.check==check(r);
}
Policy::Policy(Profile pr,Record rtc,Record durable,bool interrupted):profile_(pr) {
    if(!usable(pr))return;
    const bool rtc_agrees=valid(rtc,pr)&&rtc.mode==durable.mode;
    if(valid(durable,pr)&&(rtc_agrees||(blank(rtc)&&(!interrupted||durable.mode!=Latch::None)))) {
        latch_=durable.mode;
    } else if(valid(rtc,pr)&&blank(durable)&&rtc.mode!=Latch::None) {
        latch_=rtc.mode; // volatile state may only add a restriction
    } else if(interrupted||!blank(rtc)||!blank(durable)) {
        latch_=Latch::Uncertain;
    }
    // CRC is consistency, not anti-rollback or durability. The future port
    // is responsible for a single ordered durable authority.
}
void Policy::set_latch(Latch l) {
    if(latch_==l)return;
    latch_=l;
    started_drain_=cancel_sent_=sleep_sent_=sleep_failed_=release_pending_=false;
    recovery_.reset();
}
bool Policy::Dwell::qualify(bool fresh,std::uint32_t at,std::uint32_t span,std::uint32_t gap) {
    if(!fresh)return started&&std::uint32_t(last_at-since)>=span;
    if(!started||std::uint32_t(at-last_at)>gap){started=true;since=at;}
    last_at=at;
    const auto elapsed=std::uint32_t(at-since);
    return elapsed>=span&&elapsed<half;
}
bool Policy::confirm_persisted_clear(std::uint32_t now,const Record& proof) {
    if(!release_pending_||std::uint32_t(now-sample_at_)>profile_.max_sample_age_ms||
       !valid(proof,profile_)||proof.mode!=Latch::None)return false;
    set_latch(Latch::None);low_=false;
    return true;
}
Decision Policy::update(const Input& in) {
    Decision d;
    const auto& p=profile_;
    if(!usable(p))return d;
    const auto before=latch_;
    const auto age=std::uint32_t(in.now-in.sample.at);
    const auto generation_delta=std::uint32_t(in.sample.generation-generation_);
    const auto time_delta=std::uint32_t(in.sample.at-sample_at_);
    const bool novel=!seen_||(generation_delta&&generation_delta<half&&time_delta<half);
    const bool same=seen_&&!generation_delta&&!time_delta&&
        in.source==observed_source_&&in.sample.mv==observed_mv_&&
        in.sample.terminal==observed_terminal_&&in.sample.present==observed_present_&&
        in.sample.under_load==observed_load_;
    const bool credible=in.telemetry_ok&&!in.io_failed
        && age<=p.max_sample_age_ms&&(novel||same);
    const bool fresh=credible&&novel;
    if(fresh){
        seen_=true;generation_=in.sample.generation;sample_at_=in.sample.at;
        observed_source_=in.source;observed_mv_=in.sample.mv;observed_terminal_=in.sample.terminal;
        observed_present_=in.sample.present;observed_load_=in.sample.under_load;
    }
    const bool battery=credible&&in.source==Source::Battery&&
        in.sample.terminal&&in.sample.present&&in.sample.mv;
    const bool external=credible&&in.source==Source::Usb&&in.usb_qualified;
    if(in.source!=previous_){
        critical_.reset();usb_.reset();recovery_.reset();
        previous_=in.source;
    }
    if(!external)usb_.reset();
    else d.external_status_ready=usb_.qualify(fresh,in.sample.at,p.usb_stable_ms,p.max_sample_gap_ms);
    const bool critical=battery&&in.sample.mv<=p.critical_mv;
    if(!critical)critical_.reset();
    if(latch_==Latch::None) {
        if(critical&&critical_.qualify(fresh,in.sample.at,p.confirm_ms,p.max_sample_gap_ms))
            set_latch(Latch::Critical);
        else if(in.storage_requested&&in.storage_qualified&&fresh&&battery&&
                in.hold_verified&&in.sample.mv>=p.recover_mv)
            set_latch(Latch::Storage);
    }
    d.latch_changed=before!=latch_;
    if(latch_==Latch::None) {
        if(!battery&&!d.external_status_ready){d.state=State::Fault;d.block_new_work=true;}
        else if(critical){d.state=State::CriticalPending;d.block_new_work=true;}
        else {
            if(battery&&in.sample.mv<=p.low_mv)low_=true;
            if((battery&&in.sample.mv>=p.recover_mv)||d.external_status_ready)low_=false;
            d.state=low_?State::LowBattery:State::Normal;
        }
        return d;
    }

    d.block_new_work=true;
    if(!started_drain_){started_drain_=true;drain_at_=in.now;}
    if(in.sleep_returned&&sleep_sent_)sleep_failed_=true;
    d.sleep_failed=sleep_failed_;
    const auto elapsed=std::uint32_t(in.now-drain_at_);
    d.deadline_overrun=(in.work!=0)&&(elapsed>=p.drain_ms);
    if(d.deadline_overrun&&(in.work&Transfer)&&!cancel_sent_){
        d.cancel_transfer=true;cancel_sent_=true;
    }
    const bool storage_safe=(in.work&~Peripheral)==0&&!in.io_failed;
    d.stop_peripherals=storage_safe&&((in.work&Peripheral)!=0)&&!d.external_status_ready;
    d.state=d.external_status_ready?State::RecoveryPending
        : (in.work?State::CriticalDrain:(latch_==Latch::Storage?State::Storage:State::ProtectedSleep));
    if(!credible||(!battery&&!external)||in.io_failed||sleep_failed_||
       (latch_==Latch::Uncertain&&!d.external_status_ready))
        d.state=State::Fault;

    // A relaxed reading cannot clear a latch. A qualified loaded retest
    // and a newly persisted record are separately required.
    const bool load_recovery=battery&&in.recovery_qualified&&in.sample.under_load&&
        in.hold_verified&&!in.work&&in.sample.mv>=p.recover_mv;
    if(!load_recovery)recovery_.reset();
    release_pending_=load_recovery&&recovery_.qualify(fresh,in.sample.at,p.recover_ms,p.max_sample_gap_ms);
    d.release_pending=release_pending_;
    if(release_pending_)d.state=State::RecoveryPending;

    if(fresh&&!sleep_sent_&&!sleep_failed_&&!in.work&&d.state!=State::Fault&&
       !load_recovery&&battery&&in.hold_verified&&in.sleep_ready){
        sleep_sent_=true;d.request_sleep=true;
    }
    return d;
}

std::uint64_t wake_interval_us(const WakePolicy& p) {
    constexpr unsigned baseline=10;
    if(!p.qualified_wake_contract||!p.autonomous_charge_safe)return 10000000ULL;
    const auto c=p.consecutive_verified_absence_cycles;
    const unsigned target=c>=720?300:c>=180?120:c>=30?60:c>=3?30:baseline;
    for(const unsigned option: {300u,120u,60u,30u,baseline}) {
        if(option<=target&&option<=p.allowed_usb_delay_s)return std::uint64_t(option)*1000000;
    }
    return 10000000ULL;  // Existing behavior, not a guarantee of such a contract.
}
}
