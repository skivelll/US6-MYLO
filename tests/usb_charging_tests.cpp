#include "mylo/usb_charging.hpp"
#include "mylo/charge_sound.hpp"
#include "test.hpp"
using namespace mylo;
struct UsbBus:PowerRegisterBus {
    std::array<std::uint8_t,0x15> r{};
    bool nack=false;unsigned enables=0;
    UsbBus() {r[0]=0x48;r[2]=0x1d;r[3]=0x1a;r[4]=0x20;r[5]=0x13;r[6]=0x5e;r[7]=0x9d;r[8]=3;r[0xb]=0xb4;r[0xe]=75;r[0xf]=85;r[0x11]=0x98;r[0x13]=8;r[0x14]=0xc;}
    bool read(std::uint8_t a,std::uint8_t& v)override {if(nack)return false;v=r[a];return true;}
    bool write(std::uint8_t a,std::uint8_t v)override {if(nack)return false;r[a]=v;if(a==3&&(v&0x10))++enables;return true;}
    void usb(bool on) {r[0x11]=on?0x98:0;r[0xb]=on?0xb4:0;}
};
struct Rig {
    UsbBus bus;PowerControl control{bus};UsbCharging policy{control};std::uint32_t now;
    explicit Rig(std::uint32_t t=0):now(t){policy.begin(now);}
    void step(){now+=250;bus.r[2]&=0x7f;policy.tick(now);}
    void run(unsigned ms){for(unsigned i=0;i<ms;i+=250)step();}
    PowerStatus status(){return policy.status(now);}
};
int main(){
    test("USB starts at 3704 mV and reports measured current",[]{
        Rig r;r.bus.r[0xe]=70;r.bus.r[0x12]=2;r.run(3000);
        auto s=r.status();CHECK(s.charging_active);CHECK(s.bat_mv==3704);
        CHECK(s.charge_limit_ma==128);CHECK(s.target_mv==4096);
        CHECK(s.charge_current_valid);CHECK(s.charge_ma==100);
    });
    test("diagnostic_completion_does_not_play_charge_sound",[]{
        Rig r;ChargeSound cue;r.run(2000);CHECK(!cue.update(r.status()));
        CHECK(r.policy.pause(r.now));CHECK(r.policy.begin_diagnostic(r.now));
        r.bus.r[0xb]=0xbc;r.step();
        CHECK(r.status().usb_charge_state==UsbChargeState::Complete);
        CHECK(!r.status().usb_charge_automatic);CHECK(r.status().automatic_charge_enabled);
        CHECK(r.status().charge_test_result==ChargeTestResult::Completed);
        CHECK(!cue.update(r.status()));
        r.bus.usb(false);r.run(6000);r.bus.usb(true);r.run(2000);
        CHECK(r.status().usb_charge_state==UsbChargeState::Charging);
        r.bus.r[0xb]=0xbc;r.step();CHECK(r.status().usb_charge_automatic);CHECK(cue.update(r.status()));
    });
    test("completion_sound_requires_automatic_session_and_confirmed_hold",[]{
        ChargeSound cue;PowerStatus s;
        s.available=true;s.source=PowerSource::Usb;s.automatic_charge_enabled=true;s.usb_charge_automatic=true;
        s.usb_charge_state=UsbChargeState::Charging;CHECK(!cue.update(s));
        s.usb_charge_state=UsbChargeState::Complete;s.charge_test_result=ChargeTestResult::Completed;
        s.faults_valid=true;CHECK(!cue.update(s));
        s.charge_inhibited=true;s.control_error=true;CHECK(!cue.update(s));
        s.control_error=false;s.fault_current=1;CHECK(!cue.update(s));
        s.fault_current=0;CHECK(cue.update(s));CHECK(cue.update(s));cue.acknowledge();CHECK(!cue.update(s));
        s.usb_charge_state=UsbChargeState::Preparing;CHECK(!cue.update(s));
        s.usb_charge_state=UsbChargeState::Charging;s.charge_test_result=ChargeTestResult::Running;
        CHECK(!cue.update(s));s.charge_test_result=ChargeTestResult::Completed;s.usb_charge_state=UsbChargeState::Complete;
        CHECK(!cue.update(s));
        s.usb_charge_state=UsbChargeState::Fault;CHECK(!cue.update(s));
        s.usb_charge_state=UsbChargeState::Complete;CHECK(!cue.update(s));
        s.usb_charge_state=UsbChargeState::Waiting;CHECK(!cue.update(s));++s.usb_charge_session;
        s.automatic_charge_enabled=false;s.usb_charge_automatic=false;s.usb_charge_state=UsbChargeState::Charging;CHECK(!cue.update(s));
        s.usb_charge_state=UsbChargeState::Complete;CHECK(!cue.update(s));
        s.automatic_charge_enabled=true;s.usb_charge_automatic=true;
        s.usb_charge_state=UsbChargeState::Charging;s.charge_test_result=ChargeTestResult::Running;CHECK(!cue.update(s));
        s.charge_test_result=ChargeTestResult::Completed;s.usb_charge_state=UsbChargeState::Complete;CHECK(cue.update(s));
    });
    test("automatic_work_resume_preserves_absolute12hour_budget",[]{
        for(const auto initial:{0u,0xfffff000u}) {
            Rig r(initial);r.run(1250);const auto start=r.now;CHECK(r.control.usb_charge_active());
            r.now=start+PowerControl::usb_charge_duration_ms-45000;
            CHECK(r.policy.begin_work(r.now));r.now+=5000;r.bus.r[2]&=0x7f;
            r.policy.end_work(r.now);r.run(6000);CHECK(r.control.usb_charge_active());
            CHECK(r.status().charge_test_remaining_ms<=34000);
            r.now=start+PowerControl::usb_charge_duration_ms;r.policy.tick(r.now);
            CHECK(!r.control.charging_active());CHECK(r.status().usb_charge_state==UsbChargeState::TimedOut);
        }
        Rig expired;expired.run(1250);const auto start=expired.now;
        expired.now=start+PowerControl::usb_charge_duration_ms-1000;
        CHECK(expired.policy.begin_work(expired.now));expired.now+=2000;expired.bus.r[2]&=0x7f;
        expired.policy.end_work(expired.now);expired.run(6000);
        CHECK(expired.bus.enables==1);CHECK(expired.status().usb_charge_state==UsbChargeState::TimedOut);
    });
    test("work_end_requires_post_work_adc_generation_and_preserves_terminal_latches",[]{
        Rig r;r.run(2000);CHECK(r.policy.begin_work(r.now));r.run(500);
        r.now+=10000;r.bus.r[2]&=0x7f;r.policy.end_work(r.now);
        CHECK(!r.status().adc_valid);CHECK(!r.control.charging_active());
        r.run(6000);CHECK(r.bus.enables==2);
        Rig complete;complete.run(2000);complete.bus.r[0xb]=0xbc;complete.step();
        CHECK(complete.policy.begin_work(complete.now));complete.now+=10000;complete.bus.r[2]&=0x7f;
        complete.policy.end_work(complete.now);complete.run(6000);
        CHECK(complete.bus.enables==1);CHECK(complete.status().usb_charge_state==UsbChargeState::Complete);
    });
    test("slow_nested_media_work_stops_first_and_resumes_only_after_outer_end",[]{
        Rig r;r.run(2000);CHECK(r.policy.begin_work(r.now));CHECK(!r.control.charging_active());CHECK(r.control.hold_verified());
        CHECK(r.policy.begin_work(r.now));CHECK(!r.policy.resume(r.now));
        r.now+=10000;r.bus.r[2]&=0x7f;r.policy.end_work(r.now);
        r.run(6000);CHECK(r.bus.enables==1);CHECK(!r.control.charging_active());
        r.policy.end_work(r.now);CHECK(!r.control.charging_active());
        r.run(6000);CHECK(r.bus.enables==2);CHECK(r.control.charging_active());
        CHECK(r.status().usb_charge_state==UsbChargeState::Charging);
    });
    test("manual_pause_during_media_work_cancels_resume_and_prior_pause_is_preserved",[]{
        for(bool during:{false,true}) {
            Rig r;r.run(2000);if(!during)CHECK(r.policy.pause(r.now));
            CHECK(r.policy.begin_work(r.now));if(during)CHECK(r.policy.pause(r.now));
            r.now+=10000;r.bus.r[2]&=0x7f;r.policy.end_work(r.now);r.run(6000);
            CHECK(r.bus.enables==1);CHECK(!r.control.charging_active());CHECK(r.status().usb_charge_state==UsbChargeState::Paused);
        }
    });
    test("media_work_holds_across_usb_changes_and_rejects_diagnostic_or_bad_stop",[]{
        Rig r;r.run(2000);CHECK(r.policy.begin_work(r.now));r.bus.usb(false);r.run(6000);
        r.bus.usb(true);r.run(6000);CHECK(r.bus.enables==1);CHECK(!r.control.charging_active());
        r.policy.end_work(r.now);CHECK(!r.control.charging_active());r.run(6000);CHECK(r.bus.enables==2);
        Rig d;d.run(250);CHECK(d.policy.begin_diagnostic(d.now));CHECK(!d.policy.begin_work(d.now));
        Rig fail;fail.run(2000);fail.bus.nack=true;CHECK(!fail.policy.begin_work(fail.now));
        fail.bus.nack=false;fail.run(6000);CHECK(fail.bus.enables==1);CHECK(!fail.control.charging_active());
    });
    test("usb_charge_waits_for_fresh_stable_usb_and_enables_once",[]{
        Rig r;CHECK(r.bus.enables==0);r.run(1000);CHECK(r.bus.enables==0);
        r.step();CHECK(r.bus.enables==1);CHECK(r.status().charging_active);
        CHECK(!r.status().charge_test_active);CHECK(r.control.usb_charge_active());
        CHECK(r.status().automatic_charge_enabled);CHECK(r.status().usb_charge_state==UsbChargeState::Charging);
        CHECK(r.bus.r[4]==2);CHECK((r.bus.r[6]&0xfc)==0x40);r.run(10000);CHECK(r.bus.enables==1);
    });
    test("completion_is_latched_and_unknown_data_does_not_rearm",[]{
        Rig r;ChargeSound cue;r.run(2000);CHECK(!cue.update(r.status()));r.bus.r[0xb]=0xbc;r.step();
        CHECK(!r.control.charging_active());CHECK(r.status().usb_charge_state==UsbChargeState::Complete);
        CHECK(!(r.bus.r[3]&0x10));CHECK(r.control.hold_verified());
        CHECK(cue.update(r.status()));cue.acknowledge();CHECK(!cue.update(r.status()));
        r.bus.usb(false);r.run(6000);r.bus.usb(true);r.run(2000);
        CHECK(r.status().usb_charge_state==UsbChargeState::Charging);CHECK(!cue.update(r.status()));
        r.bus.r[0xb]=0xbc;r.step();CHECK(cue.update(r.status()));
        r.run(10000);CHECK(r.bus.enables==2);
        r.bus.nack=true;r.run(1000);r.bus.nack=false;r.bus.r[0xb]=0xb4;r.run(6000);
        CHECK(r.bus.enables==2);CHECK(!r.control.charging_active());
        CHECK(r.status().usb_charge_state==UsbChargeState::Fault);
        r.bus.usb(false);r.run(6000);CHECK(r.status().usb_charge_state==UsbChargeState::Waiting);
        r.bus.usb(true);r.run(6000);CHECK(r.bus.enables==3);
    });
    test("pause_resume_and_stable_physical_reconnect_are_explicit",[]{
        Rig r;r.run(2000);CHECK(r.policy.pause(r.now));r.run(10000);
        CHECK(!r.control.charging_active());CHECK(r.status().usb_charge_state==UsbChargeState::Paused);
        CHECK(r.policy.resume(r.now));r.run(1500);CHECK(r.bus.enables==2);
        CHECK(r.policy.pause(r.now));r.bus.usb(false);r.step();r.bus.usb(true);r.run(6000);
        CHECK(r.bus.enables==2); //250ms disconnect is not a confirmed attachment boundary.
        r.bus.usb(false);r.run(6000);r.bus.usb(true);r.run(6000);CHECK(r.bus.enables==3);
    });
    test("resume_does_not_repeat_the_cue_until_a_new_usb_session",[]{
        Rig r;ChargeSound cue;r.run(2000);CHECK(!cue.update(r.status()));r.bus.r[0xb]=0xbc;r.step();
        CHECK(r.status().usb_charge_state==UsbChargeState::Complete);
        CHECK(cue.update(r.status()));cue.acknowledge();
        r.run(2000); // Refresh ADC data invalidated by the verified stop.
        CHECK(r.policy.resume(r.now));r.run(2000);CHECK(r.bus.enables==2);
        CHECK(!cue.update(r.status()));r.bus.r[0xb]=0xbc;r.step();CHECK(!cue.update(r.status()));
        r.bus.usb(false);r.run(6000);r.bus.usb(true);r.run(2000);CHECK(r.bus.enables==3);
        CHECK(!cue.update(r.status()));r.bus.r[0xb]=0xbc;r.step();CHECK(cue.update(r.status()));
    });
    test("fault_and_stale_sample_stop_and_do_not_retry",[]{
        for(bool stale:{false,true}) {
            Rig r;r.run(2000);
            if(stale){r.now+=6000;r.policy.tick(r.now);}else{r.bus.r[0xc]=0x10;r.step();r.bus.r[0xc]=0;}
            CHECK(!r.control.charging_active());CHECK(r.control.hold_verified());
            r.run(10000);CHECK(r.bus.enables==1);CHECK(r.status().usb_charge_state==UsbChargeState::Fault);
        }
    });
    test("automatic_charge_crosses_trial_deadline_then_times_out_at12hours",[]{
        for(const auto initial:{0u,0xfffff000u}) {
            Rig r(initial);r.run(1250);CHECK(r.control.charging_active());const auto start=r.now;
            r.run(1800000);CHECK(r.control.charging_active());CHECK(!r.status().charge_test_active);
            r.now=start+PowerControl::usb_charge_duration_ms;r.policy.tick(r.now);
            CHECK(!r.control.charging_active());CHECK(r.control.hold_verified());
            CHECK(r.status().usb_charge_state==UsbChargeState::TimedOut);
            r.run(6000);CHECK(r.bus.enables==1);
        }
    });
    test("diagnostic_keeps30minute_limit_and_cannot_be_taken_over_by_auto",[]{
        Rig r;r.run(250);CHECK(r.policy.begin_diagnostic(r.now));CHECK(r.status().charge_test_active);
        r.run(1800000);CHECK(!r.control.charging_active());CHECK(r.status().usb_charge_state==UsbChargeState::TimedOut);
        r.run(10000);CHECK(r.bus.enables==1);
    });
    test("usb_removal_aborts_auto_and_needs_new_fresh_conversion",[]{
        Rig r;r.run(2000);r.bus.usb(false);r.step();CHECK(!r.control.charging_active());
        CHECK(r.control.hold_verified());r.run(6000);r.bus.usb(true);r.step();
        CHECK(!r.control.charging_active());CHECK(!r.status().adc_valid);r.run(6000);CHECK(r.bus.enables==2);
    });
}
