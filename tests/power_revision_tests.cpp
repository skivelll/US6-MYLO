#define main old_tests
#include "recharge_hold_tests.cpp"
#undef main
#include "early_inhibit.hpp"
#include "mylo/battery_monitor.hpp"
#include "mylo/critical_power.hpp"
#include <cassert>
struct Pulse:PowerRegisterBus {
    Bus b;
    bool armed=false;
    bool read(uint8_t a,uint8_t& v) override {
        if(a==12&&armed){armed=false;v=8;return true;}
        return b.read(a,v);
    }
    bool write(uint8_t a,uint8_t v) override {
        if(a==8)armed=true;
        return b.write(a,v);
    }
};
int main(){
    BatteryMonitor monitor;PowerStatus low{};
    low.source=PowerSource::Battery;low.available=low.adc_valid=low.voltage_is_battery=low.battery_voltage_valid=true;
    low.bat_mv=3484;
    for(unsigned t:{0u,3250u,6500u,9750u,13000u})monitor.update(low,t,5000);
    assert(monitor.warning()==BatteryWarning::Low);
    monitor.update(low,18001,5000);assert(monitor.warning()==BatteryWarning::None);
    Bus earlyBus;
    assert(early::inhibit(earlyBus)==early::inhibited);
    assert(early::inhibit(earlyBus)==early::already_off);
    earlyBus.r[20]=0;assert(early::inhibit(earlyBus)==early::id_error);
    Pulse bus;PowerControl p(bus);Store store;store.value=RechargeRecord::ReadyFirstCycle;
    RechargeHold h(store,TEST,{});Rig::Proof proof;proof.epoch=1;
    UsbCharging usb(p,&h,&proof);bus.b.usb(false);usb.begin(0,true);usb.awake_runtime_ready();
    for(unsigned t=250;t<=6500;t+=250){bus.b.r[2]&=127;usb.tick(t);}
    bus.b.usb(true);
    for(unsigned t=6750;t<=36500;t+=250){bus.b.r[2]&=127;usb.tick(t);}
    bool veto=!bus.b.enables&&store.value==RechargeRecord::FaultLock;
    Bus inhibited;PowerControl off(inhibited,PowerControl::Mode::InhibitedDiagnostic);
    Store s;s.value=RechargeRecord::ReadyFirstCycle;RechargeHold hold(s,TEST,{});
    UsbCharging test(off,&hold,&proof);inhibited.usb(false);test.begin(0,true);test.awake_runtime_ready();
    for(unsigned t=250;t<=6500;t+=250){inhibited.r[2]&=127;test.tick(t);}
    inhibited.usb(true);
    for(unsigned t=6750;t<=36500;t+=250){inhibited.r[2]&=127;test.tick(t);}
    bool disabled=!test.status(36500).automatic_charge_enabled&&!inhibited.enables&&s.value==RechargeRecord::ReadyFirstCycle;
    using namespace mylo::critical;
    Profile profile{17,3300,3500,3590,100,300,250,200,300,250};
    struct Memory {
        Record saved{};unsigned writes=0,fail=0;
        bool save(Record r){++writes;saved=r;return fail!=1;}
        bool read(Record& out){out=saved;if(fail==3)out.check^=1;return fail!=2;}
    };
    for(unsigned fault=0;fault<=3;++fault){
        Memory m;m.fail=fault;Supervisor sup(profile,{},{},false);
        Input x;x.telemetry_ok=x.hold_verified=x.sleep_ready=true;x.source=Source::Battery;
        x.sample={0,1,3200,true,true,true};x.work=SdWrite|Capture;
        for(unsigned t:{0u,100u,200u,400u,500u,600u}){
            x.now=x.sample.at=t;++x.sample.generation;
            if(t>=400)x.work=0;
            auto out=sup.step(x,m);assert(out.block_new_work);
            assert(out.request_sleep==(!fault&&t==500));
            assert(m.writes==unsigned(t>=400));
        }
        Supervisor reboot(profile,{},m.saved,true);x.sample.mv=3900;
        assert(reboot.step(x,m).block_new_work);
    }
    Policy policy(profile);Input in;in.telemetry_ok=true;in.source=Source::Battery;
    in.sample={0,1,3200,true,true,false};in.hold_verified=true;
    policy.update(in);in.now=in.sample.at=100;++in.sample.generation;in.work=SdWrite;
    assert(policy.update(in).block_new_work);
    in.work=0;in.sleep_ready=true;in.now=101;
    bool waits=!policy.update(in).request_sleep;
    in.recovery_qualified=true;in.sample.under_load=true;
    in.sample.mv=3800;
    for(unsigned t:{150u,300u,450u}){in.now=in.sample.at=t;++in.sample.generation;policy.update(in);}
    in.sleep_returned=false;in.work=SdWrite;in.now=451;
    assert(!policy.update(in).release_pending);
    // A cached reading must not issue the first sleep request after drain.
    in.work=0;in.recovery_qualified=false;in.now=452;
    assert(policy.record().mode==Latch::Critical);
    waits=waits&&!policy.update(in).request_sleep;
    in.now=in.sample.at=460;++in.sample.generation;
    waits=waits&&policy.update(in).request_sleep;
    std::cout<<"pre-enable veto="<<veto<<" inhibited mode no reservation="<<disabled<<" sleep waits for fresh sample="<<waits<<std::endl;
    return !(veto&&disabled&&waits);
}
