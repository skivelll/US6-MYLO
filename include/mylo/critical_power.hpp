#pragma once
#include <cstdint>

namespace mylo::critical {
// Host model only. No board, PMU, storage, threshold defaults or charge actions.
enum class State { Unconfigured, Normal, LowBattery, CriticalPending, CriticalDrain,
                   ProtectedSleep, Storage, RecoveryPending, Fault };
enum class Source { Uncertain, Battery, Usb };
enum class Latch : std::uint32_t { None, Critical, Storage, Uncertain };
enum Work : unsigned { Capture=1, SdWrite=2, Transfer=4, Update=8, Peripheral=16 };
struct Profile {
    std::uint32_t id=0; // evidence identity; update whenever profile/pack changes
    std::uint16_t critical_mv=0, low_mv=0, recover_mv=0;
    std::uint32_t confirm_ms=0, drain_ms=0, max_sample_age_ms=0,
                  usb_stable_ms=0, recover_ms=0, max_sample_gap_ms=0;
};
struct Record {
    std::uint32_t version=0, profile_tag=0;
    Latch mode=Latch::None;
    std::uint32_t check=0;
};
Record make_record(const Profile&, Latch);
bool valid(const Record&, const Profile&);
struct Sample {
    std::uint32_t at=0, generation=0; // generation scoped to this boot, wrap permitted
    std::uint16_t mv=0;
    bool terminal=false, present=false, under_load=false;
};
struct Input {
    std::uint32_t now=0;
    Source source=Source::Uncertain;
    Sample sample{};
    unsigned work=0;
    bool telemetry_ok=false, hold_verified=false, sleep_ready=false;
    bool usb_qualified=false, recovery_qualified=false;
    bool storage_requested=false, storage_qualified=false;
    bool io_failed=false, sleep_returned=false;
};
struct Decision {
    State state=State::Unconfigured;
    bool block_new_work=false, stop_peripherals=false, request_sleep=false,
         cancel_transfer=false, deadline_overrun=false, sleep_failed=false,
         external_status_ready=false, release_pending=false, latch_changed=false;
};
class Policy {
public:
    Policy(Profile, Record rtc={}, Record durable={}, bool interrupted=false);
    Decision update(const Input&);
    Record record() const { return make_record(profile_,latch_); }
    // Call only after a serialized, authoritative write and reread of the
    // exact clear while the qualified loaded-recovery proof remains current.
    bool confirm_persisted_clear(std::uint32_t now,const Record&);
private:
    struct Dwell {
        bool started=false;
        std::uint32_t since=0,last_at=0;
        void reset(){started=false;}
        bool qualify(bool fresh,std::uint32_t at,std::uint32_t span,std::uint32_t gap);
    };
    void set_latch(Latch);
    Profile profile_;
    Latch latch_=Latch::None;
    bool low_=false, seen_=false, started_drain_=false, cancel_sent_=false,
         sleep_sent_=false, sleep_failed_=false, release_pending_=false;
    std::uint32_t generation_=0,sample_at_=0,drain_at_=0;
    std::uint16_t observed_mv_=0;
    bool observed_terminal_=false,observed_present_=false,observed_load_=false;
    Source previous_=Source::Uncertain,observed_source_=Source::Uncertain;
    Dwell critical_,usb_,recovery_;
};

// Persistence boundary for a qualified port. A missing acknowledgement
// forbids sleep even after all work owners have released their leases.
class Supervisor {
    Policy policy_;
    bool verified_=false,write_failed_=false;
public:
    Supervisor(Profile p,Record rtc,Record durable,bool interrupted)
        :policy_(p,rtc,durable,interrupted),
         verified_(valid(durable,p)&&durable.mode==policy_.record().mode) {}
    template<class Store> Decision step(Input in,Store& store) {
        in.sleep_ready=in.sleep_ready&&verified_;
        auto d=policy_.update(in);
        if(write_failed_){d.state=State::Fault;d.block_new_work=true;d.request_sleep=false;return d;}
        const auto desired=policy_.record();
        if(d.latch_changed)verified_=false;
        if(!verified_&&(desired.mode==Latch::Critical||desired.mode==Latch::Storage)) {
            d.request_sleep=false;
            if(!in.work&&!in.io_failed&&in.hold_verified&&in.telemetry_ok&&
               in.source==Source::Battery&&d.state!=State::Fault) {
                Record copy{};
                verified_=store.save(desired)&&store.read(copy)&&copy.version==desired.version&&
                    copy.profile_tag==desired.profile_tag&&copy.mode==desired.mode&&copy.check==desired.check;
                if(!verified_){write_failed_=true;d.state=State::Fault;}
            }
        }
        return d;
    }
};

struct WakePolicy {
    unsigned consecutive_verified_absence_cycles=0;
    bool qualified_wake_contract=false, autonomous_charge_safe=false;
    unsigned allowed_usb_delay_s=0; // subtract wake-to-recognition overhead first
};
std::uint64_t wake_interval_us(const WakePolicy&);
}
