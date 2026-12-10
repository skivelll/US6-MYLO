#include "mylo/power_control.hpp"
#include "test.hpp"
#include <utility>
#include <vector>
using namespace mylo;
namespace {
struct Bus final:PowerRegisterBus {
    std::array<std::uint8_t,0x15> r{};
    std::vector<std::pair<std::uint8_t,std::uint8_t>> writes;
    bool read_failure=false;
    int write_failure=-1,ignore_write=-1;
    Bus() {
        r[0]=0x48;r[2]=0x1d;r[3]=0x1a;r[4]=0x20;r[6]=0x5e;r[7]=0x9d;
        r[8]=3;r[9]=0x44;r[0x0a]=0x73;r[0x0b]=0xbf;r[0x0e]=80;r[0x0f]=90;
        r[0x11]=0x98;r[0x12]=8;r[0x13]=8;r[0x14]=0x0c;
    }
    bool read(std::uint8_t reg,std::uint8_t& value) override {
        if(read_failure) return false;
        value=r.at(reg);return true;
    }
    bool write(std::uint8_t reg,std::uint8_t value) override {
        writes.push_back({reg,value});
        if(write_failure==reg) return false;
        if(ignore_write!=reg) r.at(reg)=value;
        return true;
    }
    void complete() {r[2]&=0x7f;}
};
}
int main() {
    test("power_hold_precedes_adc_and_preserves_charge_limits_and_safety_timer",[]{
        Bus bus;PowerControl control(bus);control.begin(0);
        CHECK(control.hold_verified());CHECK(bus.writes.size()==3);
        CHECK(bus.writes[0]==std::make_pair(std::uint8_t{3},std::uint8_t{0x0a}));
        CHECK(bus.writes[1]==std::make_pair(std::uint8_t{7},std::uint8_t{0x8d}));
        CHECK(bus.writes[2]==std::make_pair(std::uint8_t{2},std::uint8_t{0x9d}));
        CHECK(bus.r[4]==0x20);CHECK(bus.r[6]==0x5e);CHECK(bus.r[8]==3);CHECK(bus.r[9]==0x44);CHECK(bus.r[0x0a]==0x73);
        CHECK((bus.r[7]&0x0f)==0x0d);CHECK(!control.status(0).adc_valid);
        bus.complete();control.tick(250);const auto s=control.status(250);
        CHECK(s.available);CHECK(s.charge_inhibited);CHECK(s.charge==ChargeState::Held);
        CHECK(s.adc_valid);CHECK(s.bat_mv==3904);CHECK(!s.voltage_is_battery);
        CHECK(!s.charge_current_valid);CHECK(s.charge_ma==0);
    });
    test("wrong_identity_and_read_failure_never_write_configuration",[]{
        for(int scenario=0;scenario<2;++scenario) {
            Bus bus;if(scenario==0) bus.r[0x14]=0;else bus.read_failure=true;
            PowerControl control(bus);control.begin(0);
            CHECK(bus.writes.empty());CHECK(!control.hold_verified());CHECK(!control.status(0).available);
        }
    });
    test("failed_inhibit_or_watchdog_write_cannot_start_adc_or_claim_hold",[]{
        for(const auto reg:{3,7}) for(bool ignore:{false,true}) {
            Bus bus;if(ignore)bus.ignore_write=reg;else bus.write_failure=reg;
            PowerControl control(bus);control.begin(0);
            CHECK(!control.hold_verified());CHECK(!control.status(0).available);
            for(const auto& write:bus.writes)CHECK(write.first!=2);
            if(reg==3)CHECK(bus.r[7]==0x9d);
        }
    });
    test("adc_timeout_and_stale_heartbeat_never_reuse_old_voltage",[]{
        Bus bus;PowerControl control(bus);control.begin(0);control.tick(2750);
        CHECK(control.hold_verified());CHECK(!control.status(2750).adc_valid);
        CHECK(control.status(2750).bat_mv==0);CHECK(!control.status(6000).available);
        bus.complete();control.tick(6250);CHECK(!control.status(6250).adc_valid);
    });
    test("usb_transition_requires_a_new_conversion_before_cell_voltage",[]{
        Bus bus;PowerControl control(bus);control.begin(0);bus.complete();control.tick(250);
        CHECK(control.status(250).adc_valid);
        bus.r[0x11]&=0x7f;bus.r[0x0b]=0;control.tick(500);
        CHECK(!control.status(500).adc_valid);CHECK(!control.status(500).voltage_is_battery);
        CHECK(control.status(500).bat_mv==0);
        bus.r[0x0e]=75;bus.r[0x0f]=75;bus.complete();control.tick(750);
        const auto s=control.status(750);CHECK(s.source==PowerSource::Battery);CHECK(s.voltage_is_battery);
        CHECK(s.bat_mv==3804);CHECK(s.charge==ChargeState::Idle);
    });
    test("pre_transition_busy_conversion_cannot_be_relabelled_as_battery_sample",[]{
        Bus bus;PowerControl control(bus);control.begin(0);bus.complete();control.tick(250);
        control.tick(3000);const auto writes=bus.writes.size();CHECK((bus.r[2]&0x80)!=0);
        bus.r[0x11]&=0x7f;bus.r[0x0b]=0;control.tick(3250);
        CHECK(bus.writes.size()==writes);CHECK(!control.status(3250).adc_valid);
        bus.complete();control.tick(3500);CHECK(bus.writes.size()==writes+1);
        CHECK(!control.status(3500).adc_valid);CHECK(!control.status(3500).voltage_is_battery);
        bus.r[0x0e]=75;bus.r[0x0f]=75;bus.complete();control.tick(3750);
        CHECK(control.status(3750).voltage_is_battery);CHECK(control.status(3750).bat_mv==3804);
    });
    test("inherited_continuous_mode_is_explicitly_unavailable_not_fresh",[]{
        Bus bus;bus.r[2]|=0x40;PowerControl control(bus);control.begin(0);
        CHECK(control.hold_verified());CHECK(bus.writes.size()==2);
        control.tick(5000);CHECK(!control.status(5000).adc_valid);CHECK(bus.writes.size()==2);
    });
    test("unexpected_continuous_mode_immediately_clears_valid_cached_voltage",[]{
        Bus bus;PowerControl control(bus);control.begin(0);bus.complete();control.tick(250);
        CHECK(control.status(250).adc_valid);bus.r[2]|=0x40;control.tick(500);
        CHECK(!control.status(500).adc_valid);CHECK(control.status(500).bat_mv==0);
        CHECK(control.hold_verified());CHECK(bus.writes.size()==3);
    });
    test("controller_reset_reapplies_hold_and_discards_pre_reset_adc",[]{
        Bus bus;PowerControl control(bus);control.begin(0);bus.complete();control.tick(250);
        bus.r[3]=0x1a;bus.r[7]=0x9d;control.tick(500);
        CHECK(control.hold_verified());CHECK(bus.r[3]==0x0a);CHECK(bus.r[7]==0x8d);
        CHECK(!control.status(500).adc_valid);CHECK((bus.r[2]&0x80)!=0);
    });
    test("power_polling_handles_millis_wrap_and_does_not_touch_unsafe_registers",[]{
        Bus bus;PowerControl control(bus);control.begin(0xffffff00u);
        bus.complete();control.tick(0xfffffffau);CHECK(control.status(10).adc_valid);
        control.tick(0x200);CHECK(control.status(0x200).available);
        for(const auto& write:bus.writes) {
            CHECK(write.first==2||write.first==3||write.first==7);
            if(write.first==3)CHECK((write.second&0x50)==0);
            if(write.first==7)CHECK((write.second&0x30)==0);
        }
    });
    test("force_dpdm_pending_is_not_echoed_as_a_new_command",[]{
        Bus bus;bus.r[2]=0x1f;PowerControl control(bus);control.begin(0);
        CHECK(control.hold_verified());CHECK(!control.status(0).adc_valid);
        CHECK(bus.writes.size()==2);
        bus.r[2]=0x1d;control.tick(250);CHECK(bus.writes.size()==3);CHECK(bus.writes.back().first==2);
    });
}
