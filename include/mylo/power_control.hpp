#pragma once
#include "mylo/power.hpp"

namespace mylo {
class PowerRegisterBus {
public:
    virtual ~PowerRegisterBus()=default;
    // Host buses normally advance time only at the next tick.
    virtual std::uint32_t clock_ms(std::uint32_t tick) const {return tick;}
    virtual bool read(std::uint8_t reg,std::uint8_t& value)=0;
    virtual bool write(std::uint8_t reg,std::uint8_t value)=0;
};
struct ChargeTestEnd {
    bool present=false;
    ChargeTestResult result=ChargeTestResult::None;
    std::uint32_t elapsed_ms=0;
    PowerRegisters registers{};
    std::uint32_t sequence=0;
    std::uint32_t ended_ms=0,adc_generation=0,adc_age_ms=0;
    bool usb=false,verified_hold=false,adc_sampled=false;
    ChargeEndCause cause=ChargeEndCause::Unspecified;
};
// Unknown battery profile: inhibit charging before starting any ADC writes.
// This is a volatile software hold, not protection when the MCU is unpowered.
class PowerControl {
public:
    enum class Mode { Normal, InhibitedDiagnostic };
    explicit PowerControl(PowerRegisterBus& bus,Mode mode=Mode::Normal):bus_(bus),mode_(mode) {}
    void begin(std::uint32_t now);
    void tick(std::uint32_t now);
    PowerStatus status(std::uint32_t now) const;
    PowerRegisters registers(std::uint32_t now) const;
    bool hold_verified() const {return hold_verified_;}
    bool inhibit_only() const {return mode_==Mode::InhibitedDiagnostic;}
    std::uint32_t adc_generation() const {return adc_generation_;}
    std::uint32_t adc_sample_ms() const {return last_sample_;}
    static constexpr std::uint32_t charge_test_duration_ms=1800000;
    static constexpr std::uint16_t charge_test_current_ma=128,charge_test_target_mv=4096;
    static constexpr std::uint32_t usb_charge_duration_ms=12u*60u*60u*1000u;
    bool start_usb_charge(std::uint32_t now);
    struct EnableCheck {
        virtual bool permit_enable(std::uint32_t now) const=0;
    protected:
        ~EnableCheck()=default;
    };
    bool start_usb_charge(std::uint32_t now,std::uint32_t remaining_ms,const EnableCheck* check=nullptr);
    bool charging_active() const {return trial_active_;}
    bool usb_charge_active() const {return trial_active_&&usb_session_;}
    bool start_charge_test(std::uint32_t now);
    bool stop_charge_test(std::uint32_t now);
    // Verified inhibit and abandon the old ADC generation before blocking work.
    bool prepare_work_hold(std::uint32_t now);
    bool charge_test_active() const {return trial_active_&&!usb_session_;}
    const ChargeTestEnd& charge_test_end() const {return trial_end_;}
    // The archive may survive a rejected start. Only publish the latest attempt.
    ChargeTestEnd saved_charge_end() const {
        return end_current_ && !trial_active_ && trial_end_.result==trial_result_
            ? trial_end_ : ChargeTestEnd{};
    }
    bool verified_control() const {return trial_active_?trial_verified_:hold_verified_;}
    const char* error() const {return error_;}
private:
    PowerRegisterBus& bus_;
    const Mode mode_;
    bool inhibited_limits(bool& changed);
    PowerRegisters raw_{};
    bool hold_verified_=false,pending_=false,sampled_=false,attempted_=false;
    std::uint32_t last_poll_=0,started_=0,last_sample_=0,last_attempt_=0;
    const char* error_="not_started";
    bool usb_session_=false;
    std::uint32_t session_duration_ms_=charge_test_duration_ms;
    bool start_session(std::uint32_t now,bool usb,std::uint32_t duration,const EnableCheck* check=nullptr);
    bool trial_active_=false,trial_verified_=false;
    ChargeTestResult trial_result_=ChargeTestResult::None;
    std::uint32_t trial_started_=0;
    std::array<std::uint8_t,0x15> trial_profile_{};
    ChargeTestEnd trial_end_{};
    std::uint32_t trial_end_sequence_=0;
    std::uint32_t adc_generation_=0;
    bool end_current_=false;
    void poll(std::uint32_t now);
    bool finish_trial(ChargeTestResult reason,std::uint32_t now,ChargeEndCause cause=ChargeEndCause::Unspecified);
    ChargeTestResult verify_trial();
    bool read(std::uint8_t reg,std::uint8_t& value);
    bool update(std::uint8_t reg,std::uint8_t value);
    bool hold();
    void fail(const char* reason);
};
}
