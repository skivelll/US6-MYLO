#define main existing_tests
#include "recharge_hold_tests.cpp"
#undef main
struct LatchedBus final:PowerRegisterBus {
    Bus b;
    uint8_t pulse=0;
    bool read(uint8_t a,uint8_t& v) override{
        if(a==12 && pulse){v=pulse;pulse=0;return true;}
        return b.read(a,v);
    }
    bool write(uint8_t a,uint8_t v) override{return b.write(a,v);}
};
int main(){
    unsigned missed=0;
    for(unsigned bit:{8u,16u,32u,48u,128u})for(bool done_now:{false,true}){
        LatchedBus bus; PowerControl power(bus);Store s;s.value=RechargeRecord::ReadyFirstCycle;
        RechargeHold hold(s,TEST,{});Rig::Proof proof;proof.epoch=1;
        UsbCharging u(power,&hold,&proof);bus.b.usb(false);u.begin(0,true);u.awake_runtime_ready();
        unsigned now=0;
        auto step=[&]{now+=250;bus.b.r[2]&=0x7f;u.tick(now);};
        while(now<6500)step();
        bus.b.usb(true);
        while(now<36500)step();
        CHECK(power.usb_charge_active()&&bus.b.enables==1);
        bus.pulse=bit;if(done_now)bus.b.r[11]=0xbc;
        step();
        if(power.charging_active()||!power.hold_verified()||s.value!=RechargeRecord::FaultLock){
            ++missed;std::cout<<"MISSED pulse="<<bit<<" done="<<done_now<<" active="<<power.charging_active()<<" record="<<unsigned(s.value)<<std::endl;
            continue;
        }
        auto end=power.saved_charge_end();
        CHECK(end.result==ChargeTestResult::Fault&&end.verified_hold);
        CHECK(end.registers.fault_history==bit&&end.registers.fault_current==0);
        CHECK(!(bus.b.r[3]&16));
        for(unsigned j=0;j<120;++j)step();
        CHECK(bus.b.enables==1);
    }
    if(missed)return 1;
    std::cout<<"PASS 10 transient faults, including same-poll termination"<<std::endl;
}
