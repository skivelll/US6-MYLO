#pragma once
#include "mylo/recharge_hold.hpp"
namespace mylo {
// Independent pack witness for the managed runtime. Zero means unqualified.
// Revoke on loss of evidence; a new nonzero epoch must be monotonic (including
// across disconnect/reconnect not seen by ADC). Never derive proof from BAT
// node voltage, UI percentage or a stored ReadyFirstCycle bit.
// Fact from independent provenance for this pack, not a voltage/percentage guess.
// HealthyAfterFull additionally proves meaningful discharge beyond the calibrated
// near-full region since the previous completed cycle; it is NOT maintenance charge.
enum class DischargeHistory { Unknown, Healthy, HealthyAfterFull, Critical };
struct RechargeEvidence {
    virtual ~RechargeEvidence()=default;
    virtual std::uint32_t qualified_epoch() const=0;
    virtual DischargeHistory discharge_history() const {return DischargeHistory::Unknown;}
};
#if defined(MYLO_POWER_R2_HOST_TEST) && !defined(ARDUINO)
using HostRechargeEvidence=RechargeEvidence; // frozen R2/R2a regression inputs only
#endif
// Connection-scoped policy; invalid/unknown readings never simulate unplugging.
class UsbCharging : private PowerControl::EnableCheck {
public:
    // Physical board supplies a durable gate. Null preserves existing host
    // models; it is not used by board_power.cpp.
    explicit UsbCharging(PowerControl& control,RechargeHold* recharge=nullptr,
        const RechargeEvidence* evidence=nullptr)
        :control_(control),recharge_(recharge),evidence_(evidence) {}
    void begin(std::uint32_t now,bool cold_power_on=false);
    // Only the live, fully started camera runtime calls this; not a permit.
    void awake_runtime_ready(){awake_ready_=true;}
    void tick(std::uint32_t now);
    bool pause(std::uint32_t now);
    bool resume(std::uint32_t now);
    bool begin_diagnostic(std::uint32_t now);
    bool finish_diagnostic(std::uint32_t now);
    bool begin_work(std::uint32_t now);
    void end_work(std::uint32_t now);
    PowerStatus status(std::uint32_t now) const;
private:
    bool permit_enable(std::uint32_t now) const override;
    PowerControl& control_;
    RechargeHold* const recharge_;
    const RechargeEvidence* const evidence_;
    ChargeBlockReason block_reason(const PowerStatus& s,std::uint32_t now) const;
    std::uint32_t proof_epoch_=0,proof_high_water_=0,proof_generation_=0;
    std::uint32_t qualified_epoch() const;
    void sync_evidence(std::uint32_t now);
    enum class Origin { Denied, WaitingBattery, BatteryReady, UsbPending, Attached };
    Origin origin_=Origin::Denied;
    bool awake_ready_=false;
    RechargeRecord origin_record_=RechargeRecord::StoreError;
    std::uint32_t origin_generation_=0,origin_sample_at_=0,origin_edge_at_=0;
    bool battery_sample_seen_=false;
    void observe_origin(std::uint32_t now,const PowerStatus& status);
    bool origin_history_ok() const;
    bool origin_ready() const {return origin_==Origin::Attached&&origin_history_ok();}
    bool recharge_initialized_=false;
    void read_recharge_record_if_held();
    RechargeSample held_sample(const PowerStatus& status,std::uint32_t now) const;
    UsbChargeState state_=UsbChargeState::Waiting;
    bool latched_=false,usb_candidate_=false,absence_candidate_=false,diagnostic_=false;
    std::uint32_t usb_since_=0,absence_since_=0;
    unsigned work_depth_=0;
    bool work_resume_=false;
    bool budget_running_=false;
    bool last_completion_automatic_=false,absence_confirmed_=false;
    std::uint32_t session_=0;
    std::uint32_t budget_started_=0;
};
}
