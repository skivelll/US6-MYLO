#include "mylo/power_policy.hpp"
#include "mylo/battery_monitor.hpp"
#include "mylo/sleep_diagnostics.hpp"
#include "test.hpp"
static bool test_display_dark=false;
static unsigned test_wakes=0;
static void test_wake(const char*){test_display_dark=false;++test_wakes;}
using namespace mylo;
using namespace mylo::idle;
static Inputs battery(){
    Inputs i;auto& p=i.power;
    p.source=PowerSource::Battery;p.available=p.adc_valid=p.charge_inhibited=true;
    p.battery_voltage_valid=p.voltage_is_battery=p.battery_percent_valid=true;
    p.bat_mv=3880;p.battery_percent=60;i.sleepReady=true;
    return i;
}
static Inputs usb(){
    auto i=battery();i.power.source=PowerSource::Usb;
    i.power.voltage_is_battery=false;i.power.usb_voltage_valid=true;
    i.power.charging_active=true;i.power.charge_inhibited=false;
    return i;
}
int main(){
    test("battery timeout and monotonic wrap",[]{
        for(std::uint32_t start:{0u,0xfffffff0u}){
            Policy policy;auto i=battery();policy.update(start,i);
            CHECK(policy.update(start+44999,i).action==Action::None);
            CHECK(policy.update(start+45000,i).action==Action::Blank);
            i.dark=true;CHECK(policy.update(start+179999,i).action==Action::None);
            CHECK(policy.update(start+180000,i).action==Action::Sleep);
        }
    });
    test("first touch only wakes and resets idle time",[]{
        Policy policy;auto i=battery();policy.update(0,i);
        i.user=i.dark=true;auto d=policy.update(180000,i);
        CHECK(d.consumeInput&&d.action==Action::Wake);
        i.dark=i.user=false;CHECK(policy.update(180001,i).action==Action::None);
        i.bootHold=true;CHECK(policy.update(180002,i).action==Action::Sleep);
    });
    test("USB display only and unplug starts a fresh window",[]{
        Policy policy;auto i=usb();policy.update(0,i);
        CHECK(policy.update(180000,i).action==Action::Blank);
        i.dark=true;CHECK(policy.update(600000,i).action==Action::None);
        i=battery();i.dark=true;CHECK(policy.update(601000,i).action==Action::None);
        i.sleepReady=false;CHECK(policy.update(781000,i).action==Action::Wake);
    });
    test("each busy owner blocks manual and automatic sleep",[]{
        for(unsigned bit=1;bit<=Recovery;bit*=2){
            Policy policy;auto i=battery();policy.update(0,i);
            i.work=bit;CHECK(policy.update(200000,i).action==Action::None);
            i.bootHold=true;CHECK(policy.update(200001,i).action==Action::None);
            i.bootHold=false;i.work=0;CHECK(policy.update(200002,i).action==Action::None);
        }
    });
    test("firmware update blocks new work and sleep",[]{
        Policy policy;auto i=battery();i.updateActive=true;
        policy.update(0,i);i.dark=true;
        auto d=policy.update(300000,i);
        CHECK(d.blockNewWork&&d.action==Action::None);
        i.updateActive=false;
        CHECK(policy.update(300001,i).action==Action::None);
        CHECK(policy.update(480001,i).action==Action::Sleep);
    });
    test("runtime sequence USB blank unplug battery sleep requests once",[]{
        Policy policy;RuntimeAdapter runtime;auto i=usb();policy.update(0,i);
        auto d=policy.update(45000,i);CHECK(d.action==Action::Blank);
        auto output=runtime.apply(d.action,RuntimeState{});
        CHECK(output.output==Output::BlankDisplay&&output.displayDark);
        i=battery();i.dark=true;
        CHECK(policy.update(45001,i).action==Action::None);
        d=policy.update(225001,i);CHECK(d.action==Action::Sleep);
        RuntimeState dark;dark.displayDark=true;
        output=runtime.apply(d.action,dark);
        CHECK(output.output==Output::RequestDeepSleep);
        CHECK(runtime.apply(d.action,dark).output==Output::None);
        runtime.sleep_rejected();CHECK(!runtime.sleep_pending());
        CHECK(runtime.apply(d.action,dark).output==Output::RequestDeepSleep);
    });
    test("returned sleep refusal clears pending, wakes UI, and retries only after fresh interval",[]{
        Policy policy;RuntimeAdapter runtime;auto i=battery();
        CHECK(policy.update(0,i).action==Action::None);
        i.dark=false;auto d=policy.update(45000,i);CHECK(d.action==Action::Blank);
        RuntimeState dark;dark.displayDark=true;dark.sleepReady=true;
        i.dark=true;d=policy.update(180000,i);CHECK(d.action==Action::Sleep);
        CHECK(runtime.apply(d.action,dark).output==Output::RequestDeepSleep);
        test_display_dark=true;test_wakes=0;
        // Mirrors the real R4 firmware branch: even with a dark display and
        // empty blockers, a returned request is sent through this handler.
        handle_sleep_return(policy,runtime,180000,test_display_dark,test_wake,"idle_sleep_rejected");
        CHECK(!runtime.sleep_pending()&&!test_display_dark&&test_wakes==1);
        i.dark=false;CHECK(policy.update(180001,i).action==Action::None);
        CHECK(policy.update(180002,i).action==Action::None);
        CHECK(policy.update(224999,i).action==Action::None);
        CHECK(policy.update(225000,i).action==Action::Blank);
        i.dark=true;CHECK(policy.update(360000,i).action==Action::Sleep);
        CHECK(runtime.apply(Action::Sleep,dark).output==Output::RequestDeepSleep);
    });
    test("one loop iteration cannot request sleep twice through policy and BOOT",[]{
        SleepAttemptGate gate;
        CHECK(gate.claim()); // policy emitted RequestDeepSleep this iteration
        CHECK(!gate.claim()); // simultaneous BOOT event is coalesced
        SleepAttemptGate bootOnly;
        CHECK(bootOnly.claim()); // manual BOOT still has its own single attempt
        CHECK(!bootOnly.claim());
    });
    test("sleep readiness refusal respects owner, updater and fresh timed interval",[]{
        for(unsigned bit:{unsigned(Capture),unsigned(SdWrite),unsigned(Usb),unsigned(Audio)}){
            Policy policy;auto i=battery();policy.update(0,i);
            i.dark=true;i.work=bit;
            CHECK(policy.update(300000,i).action==Action::None);
            i.work=0;CHECK(policy.update(300001,i).action==Action::None);
            CHECK(policy.update(480001,i).action==Action::Sleep);
        }
        Policy updating;auto i=battery();i.updateActive=true;updating.update(0,i);
        i.updateActive=false;CHECK(updating.update(1,i).action==Action::None);
        CHECK(updating.update(180001,i).action==Action::Sleep);
        Policy blocked; i=battery();blocked.update(0,i);i.dark=true;i.sleepReady=false;
        CHECK(blocked.update(180000,i).action==Action::Wake);
        i.dark=false;i.sleepReady=true;CHECK(blocked.update(180001,i).action==Action::None);
        CHECK(blocked.update(360001,i).action==Action::Sleep);
    });
    test("runtime blank never requests sleep and charge dark remains separate",[]{
        RuntimeAdapter runtime;ChargeDarkState chargeDark;chargeDark.begin();
        RuntimeState charging;charging.chargeDark=chargeDark.active();
        CHECK(runtime.apply(Action::Blank,charging).output==Output::None);
        chargeDark.clear();
        RuntimeState lit;
        auto out=runtime.apply(Action::Blank,lit);
        CHECK(out.output==Output::BlankDisplay&&out.displayDark&&!chargeDark.active());
        // A later legacy charge tick sees no USB-loss marker for idle blank.
        CHECK(!chargeDark.active());
        chargeDark.begin();
        CHECK(chargeDark.active());
        chargeDark.clear(); // wake_charge_display()
        CHECK(!chargeDark.active());
    });
    test("runtime wake after sleep rejection restores display without action",[]{
        RuntimeAdapter runtime;RuntimeState dark;dark.displayDark=true;dark.sleepRejected=true;
        CHECK(runtime.apply(Action::Sleep,dark).output==Output::None);
        CHECK(runtime.apply(Action::Wake,dark).output==Output::WakeDisplay);
        CHECK(!runtime.apply(Action::Wake,dark).displayDark);
    });
    test("runtime update and busy owners suppress board sleep request",[]{
        Policy policy;RuntimeAdapter runtime;auto i=battery();i.work=Capture;
        CHECK(policy.update(200000,i).action==Action::None);
        CHECK(runtime.apply(Action::None,RuntimeState{}).output==Output::None);
        i.work=0;i.updateActive=true;
        CHECK(policy.update(500000,i).action==Action::None);
        CHECK(runtime.apply(Action::None,RuntimeState{}).output==Output::None);
        i.updateActive=false;CHECK(policy.update(500001,i).action==Action::None);
    });
    test("update transitions reset inactivity and never blank or sleep while active",[]{
        Policy policy;auto i=battery();policy.update(0,i);
        i.updateActive=true;
        CHECK(policy.update(200000,i).action==Action::None);
        CHECK(policy.update(500000,i).action==Action::None);
        i.updateActive=false;
        CHECK(policy.update(500001,i).action==Action::None);
        CHECK(policy.update(545001,i).action==Action::Blank);
        i.dark=true;CHECK(policy.update(590001,i).action==Action::None);
        CHECK(policy.update(770001,i).action==Action::Sleep);
    });
    test("advisories have hysteresis and do not cut power",[]{
        Policy policy;auto i=battery();auto& v=i.power.battery_percent;
        for(auto threshold:{20,10,5}){
            v=threshold;auto d=policy.update(1,i);CHECK(d.warning==unsigned(threshold));
            CHECK(!d.blockNewWork&&!d.latched&&d.action==Action::None);
            v+=5;policy.update(2,i);v-=5;CHECK(!policy.update(3,i).warning);
        }
        v=30;policy.update(4,i);v=20;CHECK(policy.update(5,i).warning==20);
        i.power.battery_percent_valid=false;v=5;CHECK(!policy.update(6,i).warning);
    });
    test("a blocking write defers advisory and restarts idle time on release",[]{
        Policy policy;auto i=battery();i.work=SdWrite;i.power.battery_percent=10;
        CHECK(policy.update(0,i).warning==0);
        i.work=0;i.dark=true;
        const auto d=policy.update(300000,i);
        CHECK(d.warning==10&&d.action==Action::Wake);
        i.dark=false;CHECK(policy.update(300500,i).action==Action::None);
        i.work=Gallery;policy.update(300700,i);i.work=0;
        CHECK(policy.update(600000,i).action==Action::None);
        CHECK(policy.update(780000,i).action==Action::Sleep);
    });
    test("critical event drains work, restart cannot clear latch",[]{
        Policy policy;auto i=battery();i.work=SdWrite;i.critical=true;
        auto d=policy.update(0,i);CHECK(d.latched&&d.blockNewWork&&d.action==Action::None);
        i.work=0;i.critical=false;CHECK(policy.update(1,i).action==Action::WaitForPower);
        Policy restarted(d.latched);i.bootHold=true;
        CHECK(restarted.update(2,i).action==Action::WaitForPower);
        i=usb();CHECK(restarted.update(3,i).latched);
        i.stableRecovery=true;CHECK(!restarted.update(4,i).latched);
    });
    test("invalid readings and charge faults prevent sleep",[]{
        for(int k=0;k<5;++k){
            Policy policy;auto i=battery();policy.update(0,i);i.dark=true;
            if(k==0)i.power.adc_valid=false;
            if(k==1)i.power.control_error=true;
            if(k==2)i.power.source=PowerSource::Unknown;
            if(k==3)i.power.usb_charge_state=UsbChargeState::Fault;
            if(k==4)i.power.charge_inhibited=false;
            auto d=policy.update(200000,i);CHECK(d.blockNewWork&&d.action==Action::Wake);
        }
    });
    test("reuse existing smoothing and suppress uncalibrated time",[]{
        BatteryMonitor monitor;auto i=battery();auto& p=i.power;
        monitor.update(p,0);const auto initial=monitor.estimated_percent();
        p.bat_mv=3500;
        for(unsigned t=1000;t<=10000;t+=1000)monitor.update(p,t);
        CHECK(monitor.estimated_percent()==initial);
        monitor.update(p,11000);CHECK(monitor.estimated_percent()<initial);
        CHECK(estimatedMinutes(p,0)==0);CHECK(estimatedMinutes(usb().power,120)==0);
        CHECK(estimatedMinutes(battery().power,120)==72);
    });
    test("RTC diagnostic record validates, versions, and repairs checksum",[]{
        using namespace mylo::sleepdiag;
        Record empty{};CHECK(!valid(empty));
        Counters cold(empty);CHECK(!cold.recovered());
        cold.probe(Exit::PmuReadFailed);
        auto record=cold.record();CHECK(valid(record));
        CHECK(record.probes==1&&record.errors==1&&record.usb==0);
        record.revision++;
        Counters old(record);CHECK(!old.recovered());
        record=cold.record();record.checksum^=1;
        Counters damaged(record);CHECK(!damaged.recovered());
    });
    test("RTC counters saturate and classify periodic probe outcomes",[]{
        using namespace mylo::sleepdiag;
        auto r=seal(Record{});
        r.probes=UINT32_MAX;r.usb=UINT32_MAX;r.errors=UINT32_MAX;r=seal(r);
        Counters c(r);CHECK(c.recovered());c.probe(Exit::UsbConfirmed);
        CHECK(c.record().probes==UINT32_MAX&&c.record().usb==UINT32_MAX&&
              c.record().errors==UINT32_MAX&&valid(c.record()));
        Counters mixed(seal(Record{}));mixed.probe(Exit::PmuUnexpected);
        mixed.probe(Exit::Button);
        CHECK(mixed.record().probes==2&&mixed.record().errors==1&&mixed.record().last_exit==1);
    });

    test("adapter gates rejection then recovers dark display exactly once",[]{
        RuntimeAdapter adapter;RuntimeState dark;dark.displayDark=true;dark.sleepReady=false;
        CHECK(adapter.apply(Action::Sleep,dark).output==Output::None);
        dark.sleepReady=true;
        auto out=adapter.apply(Action::Sleep,dark);CHECK(out.output==Output::RequestDeepSleep);
        CHECK(adapter.apply(Action::Sleep,dark).output==Output::None);
        dark.sleepRejected=true;
        CHECK(adapter.apply(Action::None,dark).output==Output::None);
        adapter.sleep_rejected();CHECK(!adapter.sleep_pending());
        CHECK(adapter.apply(Action::Wake,dark).output==Output::WakeDisplay);
    });
    test("manual BOOT hold sleeps only when policy marks sleep ready",[]{
        Policy policy;RuntimeAdapter adapter;auto i=battery();i.bootHold=true;
        i.sleepReady=false;CHECK(policy.update(10,i).action==Action::None);
        i.sleepReady=true;CHECK(policy.update(11,i).action==Action::Sleep);
        RuntimeState rs;rs.sleepReady=false;
        CHECK(adapter.apply(Action::Sleep,rs).output==Output::None);
        rs.sleepReady=true;CHECK(adapter.apply(Action::Sleep,rs).output==Output::RequestDeepSleep);
    });
    test("USB loss resets elapsed time while dark from USB",[]{
        Policy policy;RuntimeAdapter adapter;auto i=usb();policy.update(0,i);
        auto d=policy.update(45000,i);CHECK(d.action==Action::Blank);
        RuntimeState rs;auto out=adapter.apply(d.action,rs);CHECK(out.output==Output::BlankDisplay);
        i=battery();i.dark=true;
        CHECK(policy.update(45001,i).action==Action::None);
        CHECK(policy.update(224999,i).action==Action::None);
        CHECK(policy.update(225001,i).action==Action::Sleep);
    });
}
