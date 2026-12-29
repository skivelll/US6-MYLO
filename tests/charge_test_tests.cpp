#include "mylo/power_control.hpp"
#include "test.hpp"
#include <vector>
#include <utility>
using namespace mylo;
struct TrialBus:PowerRegisterBus {
    std::array<std::uint8_t,0x15> r{};
    std::vector<std::pair<unsigned,unsigned>> writes;
    bool fail_read=false,unsafe_profile_write=false,enable_verified=false;int fail_write=-1,ignore_write=-1,fail_read_reg=-1;
    unsigned profile_reads=0,fault_read_count=0,fail_fault_read=0;
    std::vector<std::uint8_t> fault_reads;
    TrialBus() {r[0]=0x48;r[2]=0x1d;r[3]=0x1a;r[4]=0x20;r[5]=0x13;r[6]=0x5e;r[7]=0x9d;r[8]=3;r[0xb]=0xb4;r[0xe]=75;r[0xf]=85;r[0x11]=0x98;r[0x13]=8;r[0x14]=0xc;}
    bool read(std::uint8_t reg,std::uint8_t& value) override {if(fail_read||fail_read_reg==reg)return false;value=r[reg];if(reg==0x0c){if(++fault_read_count==fail_fault_read)return false;if(!fault_reads.empty()){value=fault_reads.front();fault_reads.erase(fault_reads.begin());}}if(reg>=4&&reg<=8)profile_reads|=1u<<reg;return true;}
    bool write(std::uint8_t reg,std::uint8_t value) override {
        writes.push_back({reg,value});
        if(reg>=4&&reg<=8) {unsafe_profile_write|=(r[3]&0x10)!=0;profile_reads&=~(1u<<reg);}
        if(reg==3&&(value&0x10))enable_verified=(profile_reads&0x1f0)==0x1f0&&r[4]==2&&r[5]==0&&(r[6]&0xfc)==0x40&&(r[7]&0xb8)==0x88&&r[8]==0;
        if(fail_write==reg)return false;if(ignore_write!=reg)r[reg]=value;return true;
    }
    void complete() {r[2]&=0x7f;}
};
void ready(TrialBus& b,PowerControl& c,std::uint32_t now=0) {c.begin(now);b.complete();c.tick(now+250);CHECK(c.status(now+250).adc_valid);}
int main(){
    test("charge_end_retains_pre_stop_termination_evidence_without_reusing_it",[]{
        TrialBus b;PowerControl c(b);ready(b,c);CHECK(!c.charge_test_end().present);
        CHECK(c.start_charge_test(250));c.tick(500);b.complete();b.r[0xb]=0xbc;c.tick(750);
        const auto end=c.charge_test_end();CHECK(end.present);
        CHECK(end.result==ChargeTestResult::Completed);CHECK(end.elapsed_ms==500);
        CHECK(end.registers.valid);CHECK(end.registers.adc_fresh);
        CHECK(end.registers.values[3]&0x10);CHECK(((end.registers.values[0xb]>>3)&3)==3);
        CHECK(!(b.r[3]&0x10));CHECK(c.hold_verified());
        b.r[0xb]=0xa4;b.complete();c.tick(1000);b.complete();c.tick(1250);
        CHECK(c.charge_test_end().registers.values[0xb]==0xbc);
        b.r[0xe]=95;c.tick(4000);b.complete();c.tick(4250);
        CHECK(!c.start_charge_test(4250));
        CHECK(c.charge_test_end().present);CHECK(c.charge_test_end().result==ChargeTestResult::Completed);
        b.r[0xe]=75;c.tick(7250);b.complete();c.tick(7500);
        CHECK(c.start_charge_test(7500));CHECK(!c.charge_test_end().present);
        CHECK(c.stop_charge_test(7750));CHECK(c.charge_test_end().result==ChargeTestResult::UserStopped);
        CHECK(c.charge_test_end().elapsed_ms==250);CHECK(!c.charge_test_end().registers.adc_fresh);
        c.begin(2000);CHECK(!c.charge_test_end().present);
    });
    test("long_charge_can_resume_near_cv_but_rejects_above4104mV",[]{
        for(const auto code:{89,90,91}) {
            TrialBus b;b.r[0xe]=static_cast<std::uint8_t>(code);PowerControl c(b);ready(b,c);
            CHECK(c.start_charge_test(250)==(code<=90));
        }
    });
    test("long_charge_trial_has_thirty_minute_bound_and_survives_old_deadline",[]{
        CHECK(PowerControl::charge_test_duration_ms==1800000u);
        for(const auto start:{250u,0xffff0000u}) {
            TrialBus b;PowerControl c(b);ready(b,c,start-250);CHECK(c.start_charge_test(start));
            for(std::uint32_t elapsed=250;elapsed<1800000;elapsed+=250) {
                b.complete();c.tick(start+elapsed);CHECK(c.charge_test_active());
            }
            b.complete();c.tick(start+1799999);CHECK(c.charge_test_active());
            CHECK(c.status(start+1799999).charge_test_remaining_ms==1);
            c.tick(start+1800000);CHECK(!c.charge_test_active());CHECK(c.hold_verified());
            CHECK(c.status(start+1800000).charge_test_result==ChargeTestResult::Expired);
        }
    });
    test("charge_trial_requires_explicit_start_then_profile_before_enable",[]{
        TrialBus b;PowerControl c(b);ready(b,c);CHECK(!c.charge_test_active());
        CHECK(c.start_charge_test(250));CHECK(c.charge_test_active());CHECK(c.verified_control());CHECK(!c.hold_verified());
        CHECK(b.r[4]==2);CHECK(b.r[5]==0);CHECK((b.r[6]&0xfc)==0x40);CHECK(b.r[8]==0);CHECK((b.r[7]&0xb8)==0x88);
        CHECK(b.writes.back().first==3);CHECK((b.writes.back().second&0x10)!=0);
        CHECK(b.enable_verified);CHECK(!b.unsafe_profile_write);CHECK(!c.status(250).adc_valid);
        CHECK(!c.status(250).control_error);CHECK(c.status(250).charge_test_remaining_ms==1800000);
        CHECK(c.stop_charge_test(500));CHECK(!c.charge_test_active());CHECK(c.hold_verified());CHECK(!(b.r[3]&0x10));
        CHECK(c.status(500).charge_test_result==ChargeTestResult::UserStopped);
    });
    test("charge_trial_rejects_missing_usb_fault_voltage_and_stale_prerequisites",[]{
        for(int scenario=0;scenario<7;++scenario) {
            TrialBus b;PowerControl c(b);ready(b,c);
            if(scenario==0)b.r[0x11]&=0x7f;
            if(scenario==1)b.r[0xc]=0x10;
            if(scenario==2)b.r[0xe]=95;
            if(scenario==3)b.r[3]|=0x20;
            if(scenario==4)b.r[0xb]&=~4;
            if(scenario==5)b.r[0]=0x49;
            if(scenario==2) {c.tick(3000);b.complete();c.tick(3250);} else c.tick(500);
            const auto before=b.writes.size();CHECK(!c.start_charge_test(scenario==6?10000:3250));
            CHECK(b.writes.size()==before);CHECK(!c.charge_test_active());CHECK(!(b.r[3]&0x10));
        }
    });
    test("charge_trial_each_profile_write_nack_or_bad_readback_never_enables_charge",[]{
        for(const auto reg:{3,4,5,6,7,8})for(bool ignore:{false,true}) {
            TrialBus b;PowerControl c(b);ready(b,c);
            // REG07 target may already match. Change a preserved-safe bit so
            // ignored writes are distinguishable for this stage.
            if(reg==7&&ignore)b.r[7]&=~0x80;
            if(ignore)b.ignore_write=reg;else b.fail_write=reg;
            CHECK(!c.start_charge_test(250));CHECK(!c.charge_test_active());
            CHECK(!(b.r[3]&0x10));CHECK(!b.unsafe_profile_write);
        }
    });
    test("charge_trial_deadline_is_exact_and_wrap_safe_without_auto_resume",[]{
        for(const auto start:{250u,0xffffff00u}) {
            TrialBus b;PowerControl c(b);ready(b,c,start-250);CHECK(c.start_charge_test(start));
            // Deadline check precedes ADC freshness and poll throttle.
            c.tick(start+1800000u);CHECK(!c.charge_test_active());CHECK(c.hold_verified());
            CHECK(c.status(start+1800000u).charge_test_result==ChargeTestResult::Expired);
            c.tick(start+1800250u);b.complete();c.tick(start+1800500u);
            CHECK(!c.charge_test_active());CHECK(!(b.r[3]&0x10));
            CHECK(c.status(start+1800500u).charge_test_result==ChargeTestResult::Expired);
        }
    });
    test("charge_trial_stops_on_profile_reset_usb_loss_and_current_fault",[]{
        for(int scenario=0;scenario<5;++scenario) {
            TrialBus b;PowerControl c(b);ready(b,c);CHECK(c.start_charge_test(250));
            if(scenario==0)b.r[4]=0x20;
            if(scenario==1) {b.r[0x11]&=0x7f;b.r[0xb]=0;}
            if(scenario==2)b.r[0xc]=0x10;
            if(scenario==3)b.r[7]|=0x10;
            if(scenario==4)b.r[3]=0x0a;
            c.tick(500);CHECK(!c.charge_test_active());CHECK(c.hold_verified());CHECK(!(b.r[3]&0x10));
            const auto reason=c.status(500).charge_test_result;
            CHECK(reason==(scenario==1?ChargeTestResult::UsbLost:scenario==2?ChargeTestResult::Fault:ChargeTestResult::ConfigChanged));
            c.tick(750);CHECK(!c.charge_test_active());
        }
    });
    test("charge_trial_stop_attempt_survives_read_failure_without_false_verified_claim",[]{
        TrialBus b;PowerControl c(b);ready(b,c);CHECK(c.start_charge_test(250));
        b.fail_read=true;const auto writes=b.writes.size();c.tick(500);
        CHECK(!c.charge_test_active());CHECK(!c.verified_control());CHECK(c.status(500).control_error);
        CHECK(b.writes.size()>writes);CHECK(b.writes.back().first==3);CHECK(!(b.r[3]&0x10));
        b.fail_read=false;c.tick(750);CHECK(c.hold_verified());CHECK(!c.charge_test_active());
    });
    test("charge_trial_adc_timeout_and_stale_data_stop_not_retry_charge",[]{
        for(bool stale:{false,true}) {
            TrialBus b;PowerControl c(b);ready(b,c);CHECK(c.start_charge_test(250));
            c.tick(500);if(stale)c.tick(5501);else c.tick(3250);
            CHECK(!c.charge_test_active());CHECK(!(b.r[3]&0x10));
            CHECK(c.status(5501).charge_test_result==(stale?ChargeTestResult::Stale:ChargeTestResult::AdcTimeout));
        }
    });
    test("charge_trial_completion_manual_stop_and_reboot_return_to_hold",[]{
        TrialBus b;PowerControl c(b);ready(b,c);CHECK(c.start_charge_test(250));
        b.r[0xb]=0xbc;c.tick(500);CHECK(!c.charge_test_active());
        CHECK(c.status(500).charge_test_result==ChargeTestResult::Completed);
        CHECK(!(b.r[3]&0x10));CHECK(c.hold_verified());
        b.r[0xb]=0xb4;b.complete();c.tick(750);b.complete();c.tick(1000);CHECK(c.start_charge_test(1000));
        c.tick(1250);b.complete();b.r[0xb]=0xb4;c.tick(1500);CHECK(c.status(1500).adc_valid);
        CHECK(c.stop_charge_test(1500));CHECK(c.status(1500).adc_valid);CHECK(c.hold_verified());
        CHECK(!c.status(1500).charge_current_valid);
        c.begin(2000);CHECK(!c.charge_test_active());CHECK(!(b.r[3]&0x10));
        CHECK(c.status(2000).charge_test_result==ChargeTestResult::None);
    });
    test("charge_controller_completion_is_not_reported_when_stop_is_unverified",[]{
        TrialBus b;PowerControl c(b);ready(b,c);CHECK(c.start_charge_test(250));
        b.r[0xb]=0xbc;b.fail_write=3;c.tick(500);
        CHECK(!c.charge_test_active());CHECK(c.status(500).charge_test_result==ChargeTestResult::Completed);
        CHECK(!c.hold_verified());CHECK(c.status(500).control_error);CHECK(b.r[3]&0x10);
    });
    test("charge_trial_4144mV_early_guard_uses_only_a_post_enable_measurement",[]{
        for(const auto code:{91,92}) {
            TrialBus b;PowerControl c(b);ready(b,c);CHECK(c.start_charge_test(250));
            c.tick(500);b.r[0xe]=static_cast<std::uint8_t>(code);b.complete();c.tick(750);
            CHECK(c.charge_test_active()==(code==91));
            if(code==92) {CHECK(c.status(750).charge_test_result==ChargeTestResult::Fault);CHECK(!(b.r[3]&0x10));}
        }
    });
    test("charge_trial_read_failure_at_every_profile_stage_keeps_charge_off",[]{
        for(const auto reg:{4,5,6,7,8,0x14}) {
            TrialBus b;PowerControl c(b);ready(b,c);b.fail_read_reg=reg;
            CHECK(!c.start_charge_test(250));CHECK(!c.charge_test_active());CHECK(!(b.r[3]&0x10));
        }
    });
    test("charge_trial_input_voltage_and_thermal_fault_boundaries_are_not_guessed",[]{
        for(const auto code:{18,19,29,30}) {
            TrialBus b;b.r[0x11]=static_cast<std::uint8_t>(0x80|code);PowerControl c(b);ready(b,c);
            CHECK(c.start_charge_test(250)==(code==19||code==29));
        }
        TrialBus b;PowerControl c(b);ready(b,c);CHECK(c.start_charge_test(250));
        c.tick(500);b.r[0xe]|=0x80;b.complete();c.tick(750);
        CHECK(!c.charge_test_active());CHECK(c.status(750).charge_test_result==ChargeTestResult::Fault);
    });
    test("charge_trial_retains_history_without_treating_it_as_current_fault_and_sets_12h_timer",[]{
        TrialBus b;PowerControl c(b);ready(b,c);b.r[7]&=~0x06;b.fault_reads={8,0};
        CHECK(c.start_charge_test(250));CHECK((b.r[7]&0x0e)==0x0c);
        CHECK(c.registers(250).fault_history==8);CHECK(c.registers(250).fault_current==0);
    });
    test("charge_trial_preserves_latched_fault_when_final_current_read_fails",[]{
        for(bool have_history:{false,true}) {
            TrialBus b;PowerControl c(b);c.begin(0);b.complete();
            if(have_history)b.fault_reads={0x10,0};
            c.tick(250);CHECK(c.status(250).adc_valid);CHECK(c.registers(250).faults_valid);
            b.fault_reads={8};b.fail_fault_read=b.fault_read_count+2;
            CHECK(!c.start_charge_test(250));CHECK(!c.charge_test_active());
            CHECK(!(b.r[3]&0x10));CHECK(!b.enable_verified);
            CHECK(c.status(250).charge_test_result==ChargeTestResult::IoError);
            const auto snapshot=c.registers(250);
            CHECK(snapshot.fault_history==(have_history?0x18:8));
            CHECK(!snapshot.faults_valid);CHECK(!snapshot.valid);
            CHECK(!snapshot.adc_fresh);CHECK(c.hold_verified());
            for(const auto& write:b.writes)if(write.first==3)CHECK(!(write.second&0x10));
        }
    });
    test("charge_trial_waits_out_pre_enable_adc_without_reusing_its_measurements",[]{
        TrialBus b;PowerControl c(b);ready(b,c);c.tick(3000);CHECK(b.r[2]&0x80);
        CHECK(c.start_charge_test(3000));CHECK(!c.status(3000).adc_valid);
        c.tick(3250);CHECK(c.charge_test_active());CHECK(!c.status(3250).adc_valid);
        b.complete();c.tick(3500);CHECK(c.charge_test_active());CHECK(!c.status(3500).adc_valid);
        CHECK(b.r[2]&0x80);b.complete();c.tick(3750);
        CHECK(c.charge_test_active());CHECK(c.status(3750).adc_valid);CHECK(c.status(3750).charge_current_valid);
    });
    test("charge_trial_input_detection_wait_is_bounded_and_does_not_validate_old_current",[]{
        for(bool completes:{false,true}) {
            TrialBus b;PowerControl c(b);ready(b,c);CHECK(c.start_charge_test(250));
            b.r[2]|=2;c.tick(500);CHECK(c.charge_test_active());CHECK(!c.status(500).charge_current_valid);
            if(completes) {
                b.r[2]&=~2;c.tick(750);CHECK(!c.status(750).adc_valid);
                b.complete();c.tick(1000);CHECK(c.status(1000).adc_valid);CHECK(c.charge_test_active());
            } else {
                c.tick(5251);CHECK(!c.charge_test_active());
                CHECK(c.status(5251).charge_test_result==ChargeTestResult::Stale);CHECK(!(b.r[3]&0x10));
            }
        }
    });
    test("charge_trial_stops_when_completed_adc_is_invalid_or_bus_becomes_otg",[]{
        for(int scenario=0;scenario<5;++scenario) {
            TrialBus b;PowerControl c(b);ready(b,c);CHECK(c.start_charge_test(250));c.tick(500);
            if(scenario==0)b.r[0xe]=0;
            if(scenario==1)b.r[0xe]=127;
            if(scenario==2)b.r[0x11]=0x80;
            if(scenario==3)b.r[0x11]=0xff;
            if(scenario==4)b.r[0xb]=0xf4;
            b.complete();c.tick(750);CHECK(!c.charge_test_active());CHECK(c.hold_verified());CHECK(!(b.r[3]&0x10));
            const auto reason=c.status(750).charge_test_result;
            CHECK(reason==ChargeTestResult::Stale||reason==ChargeTestResult::Fault||reason==ChargeTestResult::UsbLost);
        }
    });
}
