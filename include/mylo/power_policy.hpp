#pragma once
#include "mylo/power.hpp"
#include <cstdint>

namespace mylo::idle {
// Decision model only. The board must repeat its sleep interlocks under
// exclusive ownership before executing a request. No PMU writes here.
enum class Action { None, Blank, Wake, Sleep, WaitForPower };
enum Work : unsigned {
    Capture=1, SdWrite=2, Gallery=4, Timer=8, Wifi=16, Usb=32,
    Update=64, Audio=128, Settings=256, Focus=512, Recovery=1024
};
struct Inputs {
    PowerStatus power{};
    unsigned work=0;
    bool user=false,bootHold=false,dark=false;
    bool updateActive=false;
    bool critical=false; // independent validated signal, never derived from percent
    bool stableRecovery=false; // independent authorization to leave low-power latch
    bool sleepReady=false;
};
struct Decision {
    Action action=Action::None;
    unsigned warning=0; // advisory, 0 = no new banner
    bool blockNewWork=false,consumeInput=false,latched=false;
};
enum class Output { None, BlankDisplay, WakeDisplay, RequestDeepSleep };
struct RuntimeState {
    bool displayDark=false;
    bool sleepRejected=false;
    bool chargeDark=false;
    bool sleepRequested=false;
    bool sleepReady=true;
};
struct RuntimeDecision { Output output=Output::None; bool displayDark=false; };
// Marks only the legacy USB/charge dark-screen flow. Ordinary idle blanking
// must not make charge_display_tick() interpret every dark screen as unplug.
class ChargeDarkState {
    bool active_=false;
public:
    void begin(){active_=true;}
    void clear(){active_=false;}
    bool active() const{return active_;}
};
// Stateful adapter semantics shared by board integration and host regressions.
// Blank always means display-only. A single Sleep edge emits one board request.
class RuntimeAdapter {
    bool sleepPending_=false;
public:
    RuntimeDecision apply(Action action,const RuntimeState& state) {
        RuntimeDecision out;out.displayDark=state.displayDark;
        if(action==Action::Wake) {
            sleepPending_=false;out.displayDark=false;out.output=Output::WakeDisplay;
        } else if(action==Action::Blank) {
            // Ordinary inactivity blank never runs the charge-loss state machine
            // and can never call the legacy sleep helper.
            if(!state.displayDark&&!state.chargeDark){out.displayDark=true;out.output=Output::BlankDisplay;}
        } else if(action==Action::Sleep) {
            if(!sleepPending_&&!state.sleepRejected&&state.sleepReady){sleepPending_=true;out.output=Output::RequestDeepSleep;}
        } else if(action==Action::None&&!state.sleepRejected) {
            sleepPending_=false;
        }
        return out;
    }
    void sleep_rejected(){sleepPending_=false;}
    bool sleep_pending() const{return sleepPending_;}
};
class SleepAttemptGate {
    bool attempted_=false;
public:
    bool claim(){if(attempted_)return false;attempted_=true;return true;}
};

inline bool valid_idle_power(const PowerStatus& p) {
    return p.available && p.adc_valid && !p.control_error &&
        !(p.faults_valid && p.fault_current) && p.charge!=ChargeState::Fault &&
        p.usb_charge_state!=UsbChargeState::Fault && p.usb_charge_state!=UsbChargeState::TimedOut;
}
inline bool can_deep_sleep(const PowerStatus& p) {
    return valid_idle_power(p) && p.source==PowerSource::Battery && p.voltage_is_battery &&
        p.battery_voltage_valid && p.charge_inhibited && !p.charging_active;
}

class Policy {
    std::uint32_t last_=0;
    bool started_=false,latched_=false,wasBusy_=false,wasUpdating_=false;
    PowerSource source_=PowerSource::Unknown;
    unsigned previous_=0;
public:
    static constexpr std::uint32_t blankMs=45000,sleepMs=180000;
    explicit Policy(bool retainedLatch=false):latched_(retainedLatch){}
    void restart_inactivity(std::uint32_t now){last_=now;started_=true;}
    std::uint32_t inactivity_ms(std::uint32_t now) const { return started_?std::uint32_t(now-last_):0; }
    Decision update(std::uint32_t now,const Inputs& in) {
        const auto& p=in.power;
        const bool battery=can_deep_sleep(p);
        const bool usb=valid_idle_power(p) && p.source==PowerSource::Usb && p.usb_voltage_valid;
        const auto current=battery?PowerSource::Battery:usb?PowerSource::Usb:PowerSource::Unknown;
        if(!started_ || current!=source_ || in.user || in.bootHold || in.work || wasBusy_ || in.updateActive || wasUpdating_){
            started_=true;last_=now;source_=current;
        }
        wasBusy_=in.work!=0;
        wasUpdating_=in.updateActive;
        if(battery && in.critical)latched_=true;
        else if((battery||usb) && in.stableRecovery && !in.critical)latched_=false;
        Decision d;
        d.latched=latched_;d.blockNewWork=latched_||(!battery&&!usb)||in.updateActive;
        d.consumeInput=in.dark&&(in.user||in.bootHold);
        if(!in.work && !latched_ && battery && p.battery_percent_valid && p.battery_percent<=100){
            const unsigned v=p.battery_percent;
            const unsigned level=v<=5?5:v<=10?10:v<=20?20:0;
            if(level && (!previous_ || level<previous_)){
                d.warning=level;previous_=level;last_=now;
            }
            if(v>=30)previous_=0;
        }
        if(usb && in.stableRecovery)previous_=0;
        if(!battery&&!usb){
            last_=now;
            if(in.dark)d.action=Action::Wake;
            return d;
        }
        // Never interrupt active tasks. The owner drains them separately.
        if(in.work){
            if(in.dark && in.user)d.action=Action::Wake;
            return d;
        }
        if(latched_){
            d.action=Action::WaitForPower;
            return d;
        }
        if(d.consumeInput){d.action=Action::Wake;return d;}
        if(d.warning && in.dark && !in.bootHold){d.action=Action::Wake;return d;}
        if(in.user&&!in.bootHold)return d;
        const auto elapsed=std::uint32_t(now-last_);
        if(battery && !in.updateActive && (in.bootHold||elapsed>=sleepMs)){
            if(in.sleepReady)d.action=Action::Sleep;
            else {last_=now;if(in.dark)d.action=Action::Wake;}
        }else if(!in.dark && (in.bootHold||elapsed>=blankMs)){
            d.action=Action::Blank;
        }
        return d;
    }
};
// Shared return path for a sleep attempt that came back to the main loop.
// Successful deep sleep never returns; any return is an explicit rejection.
inline void handle_sleep_return(Policy& policy, RuntimeAdapter& runtime,
                                std::uint32_t now, bool displayDark,
                                void (*wakeDisplay)(const char*),
                                const char* reason) {
    runtime.sleep_rejected();
    policy.restart_inactivity(now);
    if (displayDark && wakeDisplay) wakeDisplay(reason);
}
// Optional measured minutes for a complete discharge in the SAME workload.
// No calibrated profile is shipped. Zero is never shown as an estimate.
inline unsigned estimatedMinutes(const PowerStatus& p,unsigned measuredMinutes){
    if(!measuredMinutes||!p.available||!p.adc_valid||p.control_error||
       p.source!=PowerSource::Battery||!p.voltage_is_battery||!p.battery_voltage_valid||
       !p.battery_percent_valid||p.battery_percent>100||p.charge==ChargeState::Fault||
       (p.faults_valid&&p.fault_current))return 0;
    return unsigned(std::uint64_t(measuredMinutes)*p.battery_percent/100);
}
}
