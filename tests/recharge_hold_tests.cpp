#include "mylo/recharge_hold.hpp"
#include "mylo/usb_charging.hpp"
#include "test.hpp"
using namespace mylo;

struct Store final : RechargeStore {
    RechargeRecord value=RechargeRecord::Missing;
    unsigned reads=0,writes=0;
    bool write_ok=true, lose_commit=false;
    std::uint32_t* revoke_on_reserve=nullptr;
    RechargeRecord load() override {++reads;return value;}
    bool save(RechargeRecord next) override {
        ++writes;
        if(!write_ok)return false;
        if(next==RechargeRecord::UnconfirmedCycle&&revoke_on_reserve)*revoke_on_reserve=0;
        if(!lose_commit)value=next;
        return true;
    }
};
constexpr RechargeProfile TEST{true,3980,6000,6000,4000,4000}; // synthetic only
RechargeSample good(unsigned generation,unsigned at,std::uint16_t bat=3900){
    return {generation,at,bat,true,true,true,true,true,true};
}
bool get_ready(RechargeHold& hold){
    for(unsigned i=1;i<=4;++i)CHECK(!hold.observe(i*3000,good(i,i*3000)));
    return hold.observe(15000,good(5,15000));
}
ChargeTestEnd done(){
    ChargeTestEnd end{};
    end.present=end.usb=end.verified_hold=true;end.result=ChargeTestResult::Completed;
    end.adc_sampled=true;end.adc_generation=17;end.adc_age_ms=1000;
    auto& r=end.registers;r.valid=r.faults_valid=r.adc_fresh=true;
    r.values[3]=0x1a;r.values[0xb]=0xbc;r.values[0x0e]=89;r.values[0x11]=0x98;r.values[0x14]=0x0c;
    return end;
}
struct Bus final:PowerRegisterBus {
    std::array<std::uint8_t,0x15> r{};
    unsigned reads=0,writes=0,enables=0;
    std::uint32_t* revoke_on_config=nullptr;
    unsigned extra_delay=0;
    bool dpm_on_config=false,lose_source=false;
    std::uint32_t clock_ms(std::uint32_t t) const override {return t+extra_delay;}
    Bus(){r[0]=0x48;r[2]=0x1d;r[3]=0x1a;r[4]=0x20;r[5]=0x13;r[6]=0x5e;
        r[7]=0x9d;r[8]=3;r[0xb]=0xb4;r[0xe]=75;r[0xf]=85;r[0x11]=0x98;r[0x13]=8;r[0x14]=0xc;}
    bool read(std::uint8_t a,std::uint8_t& v) override {++reads;v=r[a];return true;}
    bool write(std::uint8_t a,std::uint8_t v) override {
        if(a==8&&revoke_on_config)*revoke_on_config=2;
        if(a==8&&lose_source)r[0xb]=4;
        if(a==8&&dpm_on_config)r[0x13]=0xc8;
        ++writes;r[a]=v;if(a==3&&(v&0x10))++enables;return true;
    }
    void usb(bool on){r[0x11]=on?0x98:0;r[0xb]=on?0xb4:0;}
};
struct Rig {
    Bus bus;
    PowerControl power{bus};
    Store& store;
    RechargeHold hold;
#if defined(MYLO_POWER_R2_HOST_TEST) && !defined(ARDUINO)
    struct Proof final : HostRechargeEvidence {
        std::uint32_t epoch=0;
        DischargeHistory history=DischargeHistory::Healthy; // fake independent witness only
        std::uint32_t qualified_epoch() const override {return epoch;}
        DischargeHistory discharge_history() const override {return history;}
    } proof;
    UsbCharging usb{power,&hold,&proof};
#else
    UsbCharging usb{power,&hold};
#endif
    std::uint32_t now=0;
    Rig(Store& s,RechargeProfile first,RechargeProfile restart,bool battery_boot=false,bool power_on=true,bool ready=true):store(s),hold(s,first,restart){start(battery_boot,power_on,ready);}
    Rig(Store& s,const RechargeProfile p={}):store(s),hold(s,p){start(false,true,true);}
    void start(bool battery_boot,bool power_on,bool ready){
        if(battery_boot)bus.usb(false);
        usb.begin(now,power_on);
        if(ready)usb.awake_runtime_ready();
        if(battery_boot&&ready)run(6500);
    }
#if defined(MYLO_POWER_R2_HOST_TEST) && !defined(ARDUINO)
    void attach(std::uint32_t epoch=1){bus.usb(true);proof.epoch=epoch;}
#endif
    void step(){now+=250;bus.r[2]&=0x7f;usb.tick(now);}
    void run(unsigned ms){for(unsigned n=0;n<ms;n+=250)step();}
};
void check_diagnostic_rejected_without_effects(Rig& r){
    const auto status=r.usb.status(r.now);
    const auto record=r.hold.record();
    const bool cycle=r.hold.same_cycle(),pending=r.hold.fault_pending();
    const auto persisted=r.store.value;
    const auto store_reads=r.store.reads,store_writes=r.store.writes;
    const auto regs=r.bus.r;
    const auto bus_reads=r.bus.reads,bus_writes=r.bus.writes,enables=r.bus.enables;
    const auto end=r.power.saved_charge_end();
    CHECK(!r.usb.begin_diagnostic(r.now));
    CHECK(r.store.reads==store_reads&&r.store.writes==store_writes&&r.store.value==persisted);
    CHECK(r.bus.reads==bus_reads&&r.bus.writes==bus_writes&&r.bus.enables==enables&&r.bus.r==regs);
    CHECK(r.hold.record()==record&&r.hold.same_cycle()==cycle&&r.hold.fault_pending()==pending);
    const auto after=r.usb.status(r.now);
    CHECK(after.usb_charge_state==status.usb_charge_state&&after.usb_charge_session==status.usb_charge_session);
    CHECK(after.charge_test_result==status.charge_test_result&&after.charge_test_active==status.charge_test_active);
    CHECK(after.charge_test_remaining_ms==status.charge_test_remaining_ms&&after.charging_active==status.charging_active);
    CHECK(after.automatic_charge_enabled==status.automatic_charge_enabled&&after.usb_charge_automatic==status.usb_charge_automatic);
    const auto after_end=r.power.saved_charge_end();
    CHECK(after_end.present==end.present&&after_end.sequence==end.sequence&&after_end.result==end.result);
}
int main(){
    test("independent_first_then_no_automatic_rearm",[]{
        Store store;store.value=RechargeRecord::ReadyFirstCycle;
        RechargeHold h(store,TEST,{});h.begin();
        CHECK(get_ready(h));CHECK(h.reserve_cycle(15000,good(5,15000)));
        CHECK(h.profile_valid());CHECK(h.normal_completed(done(),true));
        CHECK(!h.profile_valid());h.begin();CHECK(!get_ready(h));
        CHECK(store.value==RechargeRecord::FullHold);
    });
    test("restart_profile_never_substitutes_for_commissioning",[]{
        Store store;RechargeHold h(store,{},TEST);h.begin();CHECK(!get_ready(h));
        store.value=RechargeRecord::ReadyFirstCycle;h.begin();CHECK(!get_ready(h));
        store.value=RechargeRecord::FullHold;h.begin();CHECK(get_ready(h));
    });
    test("NVS_code_words_are_strict_and_corruption_is_not_missing",[]{
        for(auto record:{RechargeRecord::UnconfirmedCycle,RechargeRecord::FullHold,RechargeRecord::FaultLock}){
            const auto code=encode_recharge_record(record);CHECK(code!=0);
            CHECK(decode_recharge_record(code)==record);
            for(unsigned bit=0;bit<32;++bit)CHECK(decode_recharge_record(code^(std::uint32_t(1)<<bit))==RechargeRecord::StoreError);
        }
        CHECK(decode_recharge_record(0)==RechargeRecord::StoreError);
        CHECK(encode_recharge_record(RechargeRecord::Missing)==0);
        CHECK(encode_recharge_record(RechargeRecord::StoreError)==0);
    });
    test("missing_corrupt_unconfirmed_fault_and_unvalidated_full_never_arm",[]{
        for(auto record:{RechargeRecord::Missing,RechargeRecord::StoreError,RechargeRecord::UnconfirmedCycle,
                         RechargeRecord::FaultLock,RechargeRecord::FullHold}){
            Store s;s.value=record;RechargeHold hold(s);hold.begin();
            for(unsigned i=1;i<12;++i)CHECK(!hold.observe(i*3000,good(i,i*3000)));
            CHECK(!hold.reserve_cycle(33000,good(11,33000)));CHECK(s.writes==0);
        }
    });
    test("calibrated_synthetic_requires_settle_and_distinct_sustained_low_samples",[]{
        Store s;s.value=RechargeRecord::FullHold;RechargeHold hold(s,TEST);hold.begin();
        CHECK(!hold.observe(3000,good(1,3000)));
        CHECK(!hold.observe(6000,good(2,6000)));
        CHECK(!hold.observe(9000,good(3,9000)));
        CHECK(!hold.observe(12000,good(3,9000)));
        CHECK(!hold.observe(15000,good(4,15000))); // gap beyond maximum
        CHECK(!hold.observe(18000,good(5,18000)));
        CHECK(!hold.observe(21000,good(6,21000)));
        CHECK(!hold.observe(24000,good(7,24000,3980))); // equality breaks low run
        CHECK(!hold.observe(27000,good(8,27000)));
        CHECK(!hold.observe(30000,good(9,30000)));
        CHECK(hold.observe(33000,good(10,33000)));
        CHECK(!hold.observe(38000,good(10,33000))); // stale cached qualification
        CHECK(s.writes==0);
    });
    test("each_qualification_break_requires_new_held_low_window",[]{
        for(unsigned n=0;n<6;++n){
            Store s;s.value=RechargeRecord::FullHold;RechargeHold hold(s,TEST);hold.begin();
            CHECK(get_ready(hold));auto bad=good(6,18000);
            bool* fields[]{&bad.adc_valid,&bad.usb_valid,&bad.verified_hold,&bad.quiet,&bad.fault_free,&bad.pack_confirmed};
            *fields[n]=false;
            CHECK(!hold.observe(18000,bad));
            CHECK(!hold.observe(18001,good(6,18000))); // previously disqualified generation
            for(unsigned i=7;i<=10;++i)CHECK(!hold.observe(i*3000,good(i,i*3000)));
            CHECK(hold.observe(33000,good(11,33000)));
        }
    });
    test("durable_write_ahead_precedes_permit_and_reboot_interrupts_cycle",[]{
        Store s;s.value=RechargeRecord::FullHold;
        RechargeHold hold(s,TEST);hold.begin();CHECK(get_ready(hold));
        CHECK(hold.reserve_cycle(15000,good(5,15000)));
        CHECK(s.value==RechargeRecord::UnconfirmedCycle);CHECK(s.writes==1);CHECK(hold.same_cycle());
        RechargeHold reboot(s,TEST);reboot.begin();
        CHECK(!reboot.same_cycle());CHECK(!reboot.observe(15000,good(1,15000)));
        CHECK(!reboot.normal_completed(done(),true));CHECK(s.value==RechargeRecord::UnconfirmedCycle);
        hold.cancel_cycle();CHECK(!hold.normal_completed(done(),true));CHECK(s.writes==1);
    });
    test("write_failure_or_non_durable_commit_never_permits",[]{
        for(bool non_durable:{false,true}){
            Store s;s.value=RechargeRecord::FullHold;s.write_ok=non_durable;s.lose_commit=non_durable;
            RechargeHold hold(s,TEST);hold.begin();CHECK(get_ready(hold));
            CHECK(!hold.reserve_cycle(15000,good(5,15000)));CHECK(!hold.same_cycle());
            CHECK(hold.record()==RechargeRecord::StoreError);CHECK(s.writes==1);
            CHECK(!hold.observe(18000,good(6,18000)));CHECK(s.writes==1);
        }
    });
    test("normal_completed_requires_current_usb_end_and_exact_hold_evidence",[]{
        for(unsigned i=0;i<15;++i){
            Store s;s.value=RechargeRecord::FullHold;
            RechargeHold hold(s,TEST);hold.begin();CHECK(get_ready(hold));
            CHECK(hold.reserve_cycle(15000,good(5,15000)));
            auto end=done();
            if(i==0)end.present=false;
            if(i==1)end.usb=false;
            if(i==2)end.result=ChargeTestResult::UserStopped;
            if(i==3)end.verified_hold=false;
            if(i==4)end.registers.values[0xb]=0xb4;
            if(i==5)end.registers.fault_current=1;
            if(i==6)end.registers.values[3]=0x3a;
            if(i==8)end.adc_sampled=false;
            if(i==9)end.adc_age_ms=5001;
            if(i==10)end.adc_generation=0;
            if(i==11)end.registers.adc_fresh=false;
            if(i==12)end.registers.values[0x0e]|=0x80;
            if(i==13)end.registers.values[0x0e]=0;
            if(i==14)end.registers.values[0x11]=0;
            CHECK(hold.normal_completed(end,i!=7)==false);
            CHECK(!hold.same_cycle());CHECK(s.value==RechargeRecord::UnconfirmedCycle);
        }
        Store s;s.value=RechargeRecord::FullHold;RechargeHold hold(s,TEST);hold.begin();
        CHECK(get_ready(hold));CHECK(hold.reserve_cycle(15000,good(5,15000)));
        CHECK(hold.normal_completed(done(),true));CHECK(s.value==RechargeRecord::FullHold);
        CHECK(!hold.same_cycle());CHECK(!hold.observe(20000,good(17,20000))); // pre-hold generation
        RechargeHold reboot(s);reboot.begin();CHECK(reboot.record()==RechargeRecord::FullHold);
        CHECK(!reboot.observe(21000,good(18,21000)));CHECK(s.writes==2);
    });
    test("persistent_fault_is_separate_and_never_automatically_released",[]{
        Store s;s.value=RechargeRecord::FullHold;RechargeHold hold(s,TEST);hold.begin();
        CHECK(get_ready(hold));hold.fault(false);
        CHECK(hold.fault_pending());CHECK(s.writes==0);CHECK(s.value==RechargeRecord::FullHold);
        CHECK(!hold.observe(15000,good(5,15000)));
        hold.persist_fault_if_held(false);CHECK(s.writes==0);
        hold.persist_fault_if_held(true);CHECK(s.value==RechargeRecord::FaultLock);
        hold.fault(true);CHECK(!hold.fault_pending());CHECK(s.writes==1);CHECK(!hold.normal_completed(done(),true));
        RechargeHold reboot(s,TEST);reboot.begin();
        for(unsigned i=1;i<=10;++i)CHECK(!reboot.observe(i*3000,good(i,i*3000)));
        CHECK(!reboot.reserve_cycle(30000,good(10,30000)));CHECK(s.writes==1);
    });
    test("production_boot_usb_manual_resume_and_work_cannot_bypass_hold",[]{
        for(auto record:{RechargeRecord::Missing,RechargeRecord::StoreError,RechargeRecord::UnconfirmedCycle,
                         RechargeRecord::FaultLock,RechargeRecord::FullHold}){
            Store s;s.value=record;
            Rig r(s);CHECK(!(r.bus.r[3]&0x10));r.run(6000);
            CHECK(!r.usb.resume(r.now));CHECK(r.usb.begin_work(r.now));r.usb.end_work(r.now);r.run(6000);
            r.bus.usb(false);r.run(6000);r.bus.usb(true);r.run(9000);
            CHECK(r.bus.enables==0);CHECK(!(r.bus.r[3]&0x10));CHECK(s.writes==0);
            Rig reboot(s);reboot.run(6000);CHECK(reboot.bus.enables==0);CHECK(!reboot.usb.resume(reboot.now));
        }
    });
    test("usb_bat_node_is_not_confirmed_pack_even_in_synthetic_calibrated_policy",[]{
        Store s;s.value=RechargeRecord::FullHold;Rig r(s,TEST);
        r.run(30000);auto status=r.usb.status(r.now);
        CHECK(status.battery_voltage_valid);CHECK(status.source==PowerSource::Usb);
        CHECK(!status.voltage_is_battery);CHECK(r.bus.enables==0);
        CHECK(status.usb_charge_state==UsbChargeState::RechargeHold);CHECK(s.writes==0);
    });
    test("recharge_hold_rejects_diagnostic_before_bus_store_or_state_changes_for_every_record",[]{
        for(auto record:{RechargeRecord::Missing,RechargeRecord::StoreError,RechargeRecord::UnconfirmedCycle,
                         RechargeRecord::FullHold,RechargeRecord::FaultLock,RechargeRecord::ReadyFirstCycle}){
            Store s;s.value=record;Rig r(s);
            check_diagnostic_rejected_without_effects(r);
            r.run(10000);
            CHECK(r.bus.enables==0&&s.writes==0&&r.hold.record()==record);
            check_diagnostic_rejected_without_effects(r);
            r.run(6000);
            CHECK(r.bus.enables==0&&s.writes==0&&s.value==record);
        }
    });
#if defined(MYLO_POWER_R2_HOST_TEST) && !defined(ARDUINO)
    test("source type lost while active ends the synthetic session",[]{
        Store s;s.value=RechargeRecord::ReadyFirstCycle;Rig r(s,TEST,TEST,true);
        r.attach();r.run(25000);CHECK(r.power.usb_charge_active());
        r.bus.r[0xb]=4;r.step();CHECK(!r.power.usb_charge_active());
        CHECK(!(r.bus.r[3]&0x10));CHECK(r.power.hold_verified());
    });
    test("source type disappears after reservation with PG and BUS_GD still set",[]{
        Store s;s.value=RechargeRecord::ReadyFirstCycle;Rig r(s,TEST,TEST,true);
        r.attach();r.bus.lose_source=true;r.run(25000);
        CHECK(s.writes>0);CHECK(r.bus.enables==0);CHECK(r.power.hold_verified());
    });
    test("r5_no_enable_if_pack_revoked_during_persistence",[]{
        Store s;s.value=RechargeRecord::ReadyFirstCycle;Rig r(s,TEST,TEST,true);
        r.attach();s.revoke_on_reserve=&r.proof.epoch;r.run(25000);
        CHECK(s.writes>0);CHECK(r.bus.enables==0);CHECK(r.power.hold_verified());
    });
    test("r5_first_cycle_without_restart_profile_stays_held_after_done_replug_and_reboot",[]{
        Store s;s.value=RechargeRecord::ReadyFirstCycle;Rig r(s,TEST,{},true);r.attach();
        r.run(25000);CHECK(r.bus.enables==1);CHECK(r.power.usb_charge_active());
        CHECK(r.bus.r[4]==2&&r.bus.r[5]==0&&r.bus.r[6]==0x42);
        r.bus.r[0xe]=89;r.bus.r[0xb]=0xbc;r.step();
        CHECK(s.value==RechargeRecord::FullHold);CHECK(r.power.hold_verified());
        r.bus.r[0xe]=75;r.run(30000);CHECK(r.bus.enables==1);
        r.bus.usb(false);r.run(6000);r.bus.usb(true);r.run(30000);CHECK(r.bus.enables==1);
        Rig after(s,TEST,{});after.proof.epoch=2;after.run(30000);
        CHECK(after.bus.enables==0);CHECK(s.value==RechargeRecord::FullHold);
    });
    test("r5_fresh_measurement_required_after_reservation",[]{
        Store s;s.value=RechargeRecord::ReadyFirstCycle;Rig r(s,TEST,{},true);r.attach();
        for(int i=0;i<100&&!s.writes;++i)r.step();
        CHECK(s.writes==1&&r.bus.enables==0);const auto gen=r.power.adc_generation();
        r.bus.r[0xe]=89;r.run(10000);CHECK(r.power.adc_generation()!=gen);
        CHECK(r.bus.enables==0);CHECK(!r.hold.same_cycle());
        Rig after(s,TEST,{});after.proof.epoch=2;after.run(30000);CHECK(after.bus.enables==0);
    });
    test("r5_final_check_blocks_epoch_change_expired_adc_and_dpm_during_config",[]{
        for(int i=0;i<3;++i){
            Store s;s.value=RechargeRecord::ReadyFirstCycle;Rig r(s,TEST,{},true);r.attach();
            if(i==0)r.bus.revoke_on_config=&r.proof.epoch;
            if(i==1)r.bus.extra_delay=5001;
            if(i==2)r.bus.dpm_on_config=true;
            r.run(30000);CHECK(r.bus.r[8]==0);CHECK(r.bus.enables==0);
            CHECK(r.power.hold_verified());CHECK(s.value==RechargeRecord::FaultLock);
        }
    });
    test("denied_diagnostic_preserves_reserved_cycle_and_original_budget_across_work",[]{
        Store s;s.value=RechargeRecord::ReadyFirstCycle;Rig r(s,TEST,TEST,true);
        r.attach();
        for(unsigned i=0;i<120&&!r.power.usb_charge_active();++i)r.step();
        CHECK(r.power.usb_charge_active()&&r.hold.same_cycle());
        CHECK(r.bus.enables==1&&s.writes==1&&s.value==RechargeRecord::UnconfirmedCycle);
        const auto started=r.now;
        r.run(3000);
        check_diagnostic_rejected_without_effects(r);
        CHECK(r.usb.begin_work(r.now));
        CHECK(r.power.hold_verified()&&r.hold.same_cycle());
        check_diagnostic_rejected_without_effects(r);
        r.usb.end_work(r.now);
        CHECK(r.usb.status(r.now).usb_charge_state==UsbChargeState::Preparing);
        CHECK(r.hold.same_cycle()&&!r.power.charging_active());
        // Media work ended, but fresh ADC/debounce has not yet resumed the
        // reserved cycle. Diagnostic denial must not cancel it or its timer.
        check_diagnostic_rejected_without_effects(r);
        r.run(7000);
        CHECK(r.power.usb_charge_active()&&r.hold.same_cycle());
        CHECK(r.bus.enables==2&&s.writes==1&&s.value==RechargeRecord::UnconfirmedCycle);
        CHECK(r.usb.status(r.now).charge_test_remaining_ms==
              PowerControl::usb_charge_duration_ms-(r.now-started));
        r.now=started+PowerControl::usb_charge_duration_ms;
        r.usb.tick(r.now);
        CHECK(r.usb.status(r.now).usb_charge_state==UsbChargeState::TimedOut);
        CHECK(r.power.hold_verified()&&!r.hold.same_cycle()&&s.writes==1);
    });
#endif
    return 0;
}