#include "mylo/critical_power.hpp"
#include <cassert>
#include <cstdio>
#include <limits>
#include <initializer_list>
using namespace mylo::critical;
constexpr Profile lab{17,3300,3500,3590,100,300,250,200,300,250};
struct Harness {
    Policy p;
    Input in{};
    Harness(Profile profile=lab, Record rtc={}, Record durable={}, bool interrupted=false)
        :p(profile,rtc,durable,interrupted){
        in.source=Source::Battery;
        in.sample.terminal=true;
        in.sample.present=true;
        in.telemetry_ok=true;
        in.hold_verified=true;
        in.sleep_ready=true;
    }
    Decision set(std::uint32_t t,std::uint16_t mv,bool load=false) {
        in.now=t; in.sample.at=t; ++in.sample.generation;in.sample.mv=mv;in.sample.under_load=load;
        return p.update(in);
    }
    Decision critical() {set(30,3200);set(80,3200);return set(130,3200);}
};
static void ordinary_unqualified_is_nonoperative() {
    Harness h(Profile{});auto d=h.set(20,3200);
    assert(d.state==State::Unconfigured&&!d.block_new_work&&!d.request_sleep&&!d.cancel_transfer);
    Harness malformed(Profile{1,3600,3400,3550,100,300,250,200,300,250});
    assert(malformed.set(10,3200).state==State::Unconfigured);
}
static void slow_decline_and_warning_hysteresis() {
    Harness h; assert(h.set(0,3800).state==State::Normal);
    assert(h.set(100,3490).state==State::LowBattery);
    assert(h.set(200,3510).state==State::LowBattery);
    assert(h.set(300,3600).state==State::Normal);
}
static void short_load_sag_does_not_latch() {
    Harness h; assert(h.set(20,3200,true).state==State::CriticalPending);
    assert(h.set(60,3500).state==State::LowBattery);
    assert(h.p.record().mode==Latch::None);
}
static void critical_drain_and_sleep_are_separated() {
    Harness h;h.in.work=Capture|SdWrite;
    const auto d=h.critical();
    assert(d.state==State::CriticalDrain&&d.block_new_work&&!d.request_sleep&&!d.stop_peripherals);
    h.in.work=Peripheral;assert(h.set(160,3280).stop_peripherals);
    h.in.work=0;assert(h.set(170,3290).request_sleep);
    assert(!h.set(180,3270).request_sleep);
    h.in.sleep_returned=true;
    const auto out=h.set(190,3250);
    assert(out.sleep_failed&&out.block_new_work&&!out.request_sleep);
}
static void deadline_never_forces_sd_or_firmware_update() {
    Harness h;h.in.work=Transfer|SdWrite|Update;
    h.critical();auto d=h.set(450,3210);
    assert(d.cancel_transfer&&d.deadline_overrun&&!d.request_sleep&&!d.stop_peripherals);
    d=h.set(455,3210);assert(!d.cancel_transfer&&d.deadline_overrun&&!d.request_sleep);
    h.in.io_failed=true;h.in.work=0;
    d=h.set(460,3220);assert(d.state==State::Fault&&!d.request_sleep&&d.block_new_work);
}
static void same_sample_and_gaps_are_not_continuous_evidence() {
    Harness h;
    assert(h.set(30,3200).state==State::CriticalPending);
    h.in.now=180;assert(h.p.update(h.in).state==State::CriticalPending);
    h.in.now=290;assert(h.p.update(h.in).state==State::Fault);
    assert(h.set(291,3200).state==State::CriticalPending);
    assert(h.set(600,3200).state==State::CriticalPending);
}
static void reconnect_and_loaded_recovery_do_not_treat_rebound_as_charge() {
    Harness h;h.in.work=SdWrite;h.critical();
    assert(h.set(150,3700).state==State::CriticalDrain); // open-circuit rebound
    h.in.work=0;h.in.source=Source::Usb;h.in.usb_qualified=true;h.in.sample.terminal=false;
    assert(!h.set(190,3600).external_status_ready);
    h.in.source=Source::Uncertain;assert(!h.set(200,3600).external_status_ready);
    h.in.source=Source::Usb;assert(!h.set(220,3600).external_status_ready);
    assert(!h.set(350,3600).external_status_ready);
    assert(h.set(430,3600).external_status_ready);
    assert(h.p.record().mode==Latch::Critical);
    h.in.source=Source::Battery;h.in.sample.terminal=true;
    h.in.recovery_qualified=true;
    assert(h.set(500,3700).state==State::ProtectedSleep);
    assert(h.set(550,3700,true).state==State::ProtectedSleep);
    assert(h.set(750,3700,true).state==State::ProtectedSleep);
    const auto ready=h.set(850,3700,true);
    assert(ready.state==State::RecoveryPending&&ready.block_new_work&&ready.release_pending);
    assert(!h.p.confirm_persisted_clear(850,make_record(lab,Latch::Critical)));
    assert(h.p.confirm_persisted_clear(850,make_record(lab,Latch::None)));
    assert(h.set(900,3700,true).state==State::Normal);
    assert(h.p.record().mode==Latch::None);
}
static void absent_or_untrusted_does_not_sleep_or_infer_cell() {
    Harness h;h.critical();h.in.sample.present=false;
    assert(!h.set(200,3800).request_sleep);
    h.in.sample.present=true;h.in.sample.terminal=false;
    assert(h.set(210,3800).state==State::Fault);
    h.in.sample.terminal=true;h.in.hold_verified=false;h.in.telemetry_ok=false;
    assert(!h.set(220,3400).request_sleep);
    h.in.telemetry_ok=true;
    assert(!h.set(230,3200).request_sleep);
}
static void stale_fault_breaks_confirmation_and_usb_recovery() {
    Harness h;h.set(20,3200);
    h.in.telemetry_ok=false;
    assert(h.set(40,3200).state==State::Fault);
    h.in.telemetry_ok=true;
    assert(h.set(120,3200).state==State::CriticalPending);
    h.in.now=100;assert(h.p.update(h.in).state==State::Fault); // future sample
    h.in.sample.generation-=2; // Replay, still not useful.
    assert(h.set(180,3200).state==State::Fault);
    assert(h.set(190,3200).state==State::Fault);
    assert(h.set(220,3200).state==State::CriticalPending);
}
static void wrap_and_latch_integrity() {
    Harness h; h.in.sample.generation=std::numeric_limits<std::uint32_t>::max()-1;
    assert(h.set(UINT32_MAX-55,3200).state==State::CriticalPending);
    assert(h.set(6,3200).state==State::CriticalPending);
    assert(h.set(46,3200).state==State::ProtectedSleep);
    auto rec=h.p.record();assert(valid(rec,lab));
    assert(Harness(lab,rec,rec).p.record().mode==Latch::Critical);
    Record forged=rec;forged.mode=Latch::None;
    assert(!valid(forged,lab));
    auto mismatch=make_record(lab,Latch::None);
    Harness conflicting(lab,rec,mismatch);
    assert(conflicting.set(250,3850).block_new_work);
    assert(Harness(lab,forged,rec,true).set(240,3700).block_new_work);
    assert(Harness(lab,{},rec,true).p.record().mode==Latch::Critical);
    assert(Harness(lab,{},{},true).set(200,3800).block_new_work);
}
static void sleep_request_requires_hold_and_ready_then_no_repeat() {
    Harness h;h.in.sleep_ready=false;
    assert(!h.critical().request_sleep);
    h.in.sleep_ready=true;h.in.hold_verified=false;
    assert(!h.set(170,3200).request_sleep);
    h.in.hold_verified=true;
    assert(h.set(180,3200).request_sleep);
    assert(!h.set(185,3200).request_sleep);
}
static void storage_and_cadence_remain_proposals() {
    Harness h;
    h.in.storage_requested=true;assert(h.set(20,3750).state==State::Normal);
    h.in.storage_qualified=true;h.in.work=SdWrite;assert(h.set(40,3750).state==State::CriticalDrain);
    h.in.work=0;assert(h.set(60,3750).state==State::Storage);
    for(auto count: {0u,3u,30u,180u,720u}){
        assert(wake_interval_us({count,false,false,300})==10000000ULL);
        assert(wake_interval_us({count,true,false,300})==10000000ULL);
        assert(wake_interval_us({count,false,true,300})==10000000ULL);
    }
    assert(wake_interval_us({3,true,true,300})==30000000ULL);
    assert(wake_interval_us({30,true,true,300})==60000000ULL);
    assert(wake_interval_us({180,true,true,300})==120000000ULL);
    assert(wake_interval_us({720,true,true,300})==300000000ULL);
    assert(wake_interval_us({720,true,true,80})==60000000ULL);
    assert(wake_interval_us({720,true,true,3})==10000000ULL);
}
static void reused_generation_cannot_relabel_source_or_voltage() {
    Harness h;
    assert(h.set(20,3200).state==State::CriticalPending);
    h.in.sample.mv=3700; // Corrupted/stale transport must not clear pending by relabeling value.
    h.in.now=30;
    assert(h.p.update(h.in).state==State::Fault);
    h.in.source=Source::Usb;h.in.usb_qualified=true;
    assert(!h.p.update(h.in).external_status_ready);
    h.in.source=Source::Battery;
    assert(h.set(40,3100).state==State::CriticalPending);
}
static void brownout_old_clear_and_profile_change_fail_closed() {
    auto clear=make_record(lab,Latch::None);
    Harness h(lab,{},clear,true);
    assert(h.set(200,3800).block_new_work);
    auto adjusted=lab;++adjusted.drain_ms;
    assert(!valid(make_record(lab,Latch::Critical),adjusted));
}
static void interrupted_recovery_needs_new_good_dwell() {
    Harness h; h.in.sleep_ready=false;
    assert(h.critical().block_new_work);
    h.in.recovery_qualified=true;
    assert(!h.set(220,3800,true).release_pending);
    assert(!h.set(400,3800,true).release_pending);
    assert(h.set(520,3800,true).release_pending);
    assert(!h.p.confirm_persisted_clear(771,make_record(lab,Latch::None)));
    h.in.telemetry_ok=false;assert(!h.set(530,3800,true).release_pending);
    assert(!h.p.confirm_persisted_clear(530,make_record(lab,Latch::None)));
    h.in.telemetry_ok=true;
    assert(!h.set(535,3800,true).release_pending);
}
#define TEST(x) x(); std::printf("PASS %s\n",#x)
int main(){
    TEST(ordinary_unqualified_is_nonoperative); TEST(slow_decline_and_warning_hysteresis);
    TEST(short_load_sag_does_not_latch); TEST(critical_drain_and_sleep_are_separated);
    TEST(deadline_never_forces_sd_or_firmware_update); TEST(same_sample_and_gaps_are_not_continuous_evidence);
    TEST(reconnect_and_loaded_recovery_do_not_treat_rebound_as_charge);
    TEST(absent_or_untrusted_does_not_sleep_or_infer_cell);
    TEST(stale_fault_breaks_confirmation_and_usb_recovery); TEST(wrap_and_latch_integrity);
    TEST(sleep_request_requires_hold_and_ready_then_no_repeat); TEST(storage_and_cadence_remain_proposals);
    TEST(reused_generation_cannot_relabel_source_or_voltage); TEST(brownout_old_clear_and_profile_change_fail_closed);
    TEST(interrupted_recovery_needs_new_good_dwell);
}
