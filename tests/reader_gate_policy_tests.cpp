#include "mylo/capture_write.hpp"
#include "mylo/power_policy.hpp"
#include "test.hpp"

using namespace mylo;
using namespace mylo::idle;

static Inputs battery_input(){
    Inputs in; auto& p=in.power;
    p.source=PowerSource::Battery;
    p.available=p.adc_valid=p.charge_inhibited=true;
    p.voltage_is_battery=p.battery_voltage_valid=p.battery_percent_valid=true;
    p.battery_percent=60; in.sleepReady=true; return in;
}

int main(){
    test("an open unused ReaderGate does not keep idle policy busy",[]{
        shot::ReaderGate gate;
        CHECK(!gate.busy());
        CHECK(!gate.idle());
        Policy policy; auto in=battery_input(); policy.update(0,in);
        CHECK(policy.update(180000,in).action==Action::Sleep);
        RuntimeAdapter runtime; CHECK(runtime.apply(Action::Sleep,{}).output==Output::RequestDeepSleep);
    });
    test("lease and pending request are current read activity",[]{
        shot::ReaderGate gate; gate.pending=true;
        CHECK(gate.busy()&&!gate.idle()); gate.pending=false;
        { shot::ReaderGate::Lease lease(gate); CHECK(lease.ok&&gate.busy());
          auto in=battery_input(); in.work=gate.busy()?SdWrite:0;
          Policy policy; policy.update(0,in); CHECK(policy.update(180000,in).action==Action::None); }
        CHECK(!gate.busy()); gate.revoked=true; CHECK(gate.idle());
    });
    test("revoked gate refuses a new lease and drains safely",[]{
        shot::ReaderGate gate; gate.revoked=true; shot::ReaderGate::Lease lease(gate);
        CHECK(!lease.ok&&!gate.busy()&&gate.idle());
    });
}
