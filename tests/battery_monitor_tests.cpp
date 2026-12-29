#include "mylo/battery_monitor.hpp"
#include "test.hpp"
using namespace mylo;
namespace {
PowerStatus battery(unsigned mv) {
    PowerStatus s;s.available=s.adc_valid=s.battery_voltage_valid=s.voltage_is_battery=true;
    s.source=PowerSource::Battery;s.bat_mv=static_cast<std::uint16_t>(mv);return s;
}
PowerStatus usb_bat(unsigned mv) {
    PowerStatus s;s.available=s.adc_valid=s.battery_voltage_valid=s.usb_voltage_valid=true;
    s.source=PowerSource::Usb;s.bat_mv=static_cast<std::uint16_t>(mv);return s;
}
void feed(BatteryMonitor& monitor,const PowerStatus& s,std::uint32_t start,unsigned duration) {
    for(unsigned offset=0;offset<=duration;offset+=1000) monitor.update(s,start+offset);
}
}
int main() {
    test("battery_percentage_uses_provisional_curve_and_five_percent_steps",[]{
        BatteryMonitor monitor;CHECK(!monitor.estimate_valid());
        monitor.update(battery(3840),0);
        CHECK(monitor.estimate_valid());CHECK(monitor.estimated_percent()==65);
    });
    test("battery_percentage_uses_fresh_usb_bat_node_samples",[]{
        BatteryMonitor monitor;monitor.update(usb_bat(3840),0);
        CHECK(monitor.estimate_valid());CHECK(monitor.estimated_percent()==55);
        feed(monitor,usb_bat(3884),1000,9000);
        CHECK(monitor.estimated_percent()==55);
        monitor.update(usb_bat(3884),11000);
        CHECK(monitor.estimated_percent()==60);
        CHECK(monitor.warning()==BatteryWarning::Unknown);
    });
    test("battery_percentage_rescales_battery_only_against_eighty_five_percent",[]{
        BatteryMonitor battery_monitor;BatteryMonitor usb_monitor;
        battery_monitor.update(battery(4008),0);usb_monitor.update(usb_bat(4008),0);
        CHECK(battery_monitor.estimated_percent()==95);
        CHECK(usb_monitor.estimated_percent()==80);
        BatteryMonitor anchor_monitor;anchor_monitor.update(battery(4047),0);
        CHECK(anchor_monitor.estimated_percent()==100);
        BatteryMonitor full_scale_monitor;full_scale_monitor.update(battery(4177),0);
        CHECK(full_scale_monitor.estimated_percent()==100);
    });
    test("battery_percentage_curve_is_bounded_monotonic_and_rounded",[]{
        unsigned prior=0;
        for(unsigned mv=2500;mv<=4608;++mv) {
            BatteryMonitor monitor;monitor.update(battery(mv),0);
            CHECK(monitor.estimate_valid());const auto value=monitor.estimated_percent();
            CHECK(value>=prior);CHECK(value<=100);CHECK(value%5==0);prior=value;
            if(mv<=3306) CHECK(value==0);
            if(mv>=4086) CHECK(value==100);
        }
        const unsigned millivolts[]{3306,3687,3741,3775,3793,3821,3884,3945,4008,4086,4177};
        const unsigned battery_percent[]{0,10,25,35,45,60,70,80,95,100,100};
        for(unsigned i=0;i<11;++i) {
            BatteryMonitor monitor;monitor.update(battery(millivolts[i]),0);
            CHECK(monitor.estimated_percent()==battery_percent[i]);
            BatteryMonitor usb_monitor;usb_monitor.update(usb_bat(millivolts[i]),0);
            CHECK(usb_monitor.estimated_percent()==i*10);
        }
    });
    test("battery_percentage_requires_stable_candidate_and_cancels_rebound",[]{
        BatteryMonitor monitor;monitor.update(battery(3840),0);
        feed(monitor,battery(3884),1000,9000);CHECK(monitor.estimated_percent()==65);
        monitor.update(battery(3840),11000);feed(monitor,battery(3884),12000,9000);
        CHECK(monitor.estimated_percent()==65);
        monitor.update(battery(3884),22000);CHECK(monitor.estimated_percent()==70);
        feed(monitor,battery(3821),23000,10000);CHECK(monitor.estimated_percent()==60);
    });
    test("battery_percentage_direction_window_ignores_refresh_count",[]{
        BatteryMonitor monitor;monitor.update(battery(3840),0);
        for(unsigned i=0;i<1000;++i) monitor.update(battery(3884),1000);
        CHECK(monitor.estimated_percent()==65);
        feed(monitor,battery(3884),2000,8000);CHECK(monitor.estimated_percent()==65);
        monitor.update(battery(3945),11000);CHECK(monitor.estimated_percent()==70);
        feed(monitor,battery(3945),12000,9000);CHECK(monitor.estimated_percent()==70);
        monitor.update(battery(3945),22000);CHECK(monitor.estimated_percent()==80);
        feed(monitor,battery(4008),23000,9000);
        // Crossing to the opposite side starts a new window.
        feed(monitor,battery(3884),33000,9000);CHECK(monitor.estimated_percent()==80);
        monitor.update(battery(3884),43000);CHECK(monitor.estimated_percent()==70);
    });
    test("battery_percentage_handles_wrap_and_gap_reinitialization",[]{
        BatteryMonitor monitor;const std::uint32_t start=0xfffff000u;
        monitor.update(battery(3840),start);
        feed(monitor,battery(3884),start+1000,10000);CHECK(monitor.estimated_percent()==70);
        monitor.update(battery(4177),start+14001);CHECK(monitor.estimated_percent()==100);
        monitor.update(PowerStatus{},start+15000);CHECK(!monitor.estimate_valid());
        CHECK(monitor.estimated_percent()==0);
        monitor.update(battery(3840),start+16000);CHECK(monitor.estimated_percent()==65);
    });
    test("battery_percentage_adjacent_bin_jitter_cannot_freeze_high_estimate",[]{
        BatteryMonitor monitor;monitor.update(battery(3844),0);
        for(unsigned time=3000;time<=18000;time+=3000)
            monitor.update(battery((time/3000)%2?3384:3424),time);
        CHECK(monitor.warning()==BatteryWarning::Low);
        CHECK(monitor.estimate_valid());CHECK(monitor.estimated_percent()<=5);
    });
    test("battery_warning_waits_for_sustained_low_voltage",[]{
        BatteryMonitor monitor;CHECK(monitor.warning()==BatteryWarning::Unknown);
        feed(monitor,battery(3500),100,9000);CHECK(monitor.warning()==BatteryWarning::None);
        monitor.update(battery(3500),10100);CHECK(monitor.warning()==BatteryWarning::Low);
    });
    test("owner observation voltage percent does not bypass low warning debounce",[]{
        BatteryMonitor monitor;
        // The generic voltage curve rounds this voltage to the 5% display step.
        monitor.update(battery(3504),0);
        CHECK(monitor.estimate_valid());CHECK(monitor.estimated_percent()==5);
        CHECK(monitor.warning()==BatteryWarning::None);
        // 3504 mV is above the warning threshold even though it rounds to 5%.
        feed(monitor,battery(3504),1000,12000);
        CHECK(monitor.warning()==BatteryWarning::None);
        // At/below the actual threshold, the warning is asserted after 10 s.
        feed(monitor,battery(3500),14000,9000);
        CHECK(monitor.warning()==BatteryWarning::None);
        monitor.update(battery(3500),24000);
        CHECK(monitor.warning()==BatteryWarning::Low);
    });
    test("battery_short_dip_and_middle_band_cancel_pending_warning",[]{
        BatteryMonitor monitor;feed(monitor,battery(3490),0,9000);
        monitor.update(battery(3501),10000);feed(monitor,battery(3490),11000,9000);
        CHECK(monitor.warning()==BatteryWarning::None);
        monitor.update(battery(3490),21000);CHECK(monitor.warning()==BatteryWarning::Low);
    });
    test("battery_recovery_requires_sustained_upper_threshold",[]{
        BatteryMonitor monitor;feed(monitor,battery(3400),0,10000);
        feed(monitor,battery(3650),11000,4000);CHECK(monitor.warning()==BatteryWarning::Low);
        monitor.update(battery(3649),16000);feed(monitor,battery(3650),17000,4000);
        CHECK(monitor.warning()==BatteryWarning::Low);
        monitor.update(battery(3650),22000);CHECK(monitor.warning()==BatteryWarning::None);
    });
    test("battery_hysteresis_band_preserves_active_warning",[]{
        BatteryMonitor monitor;feed(monitor,battery(3500),0,10000);
        feed(monitor,battery(3600),11000,20000);CHECK(monitor.warning()==BatteryWarning::Low);
    });
    test("battery_invalid_data_clears_warning_and_estimate",[]{
        for(unsigned invalid=0;invalid<8;++invalid) {
            BatteryMonitor monitor;feed(monitor,battery(3300),0,10000);
            auto s=battery(3300);
            switch(invalid) {
                case 0:s.available=false;break;
                case 1:s.adc_valid=false;break;
                case 2:s.battery_voltage_valid=false;break;
                case 3:s.voltage_is_battery=false;break;
                case 4:s.source=PowerSource::Unknown;break;
                case 5:s.control_error=true;break;
                case 6:s.charge=ChargeState::Fault;break;
                case 7:s.faults_valid=true;s.fault_current=0x10;break;
            }
            monitor.update(s,11000);CHECK(monitor.warning()==BatteryWarning::Unknown);
            CHECK(!monitor.estimate_valid());CHECK(monitor.estimated_percent()==0);
            feed(monitor,battery(3300),12000,9000);CHECK(monitor.warning()==BatteryWarning::None);
            CHECK(monitor.estimate_valid());CHECK(monitor.estimated_percent()==0);
        }
        BatteryMonitor usb_monitor;feed(usb_monitor,battery(3300),0,10000);
        usb_monitor.update(usb_bat(3300),11000);
        CHECK(usb_monitor.warning()==BatteryWarning::Unknown);
        CHECK(usb_monitor.estimate_valid());CHECK(usb_monitor.estimated_percent()==0);
    });
    test("battery_polling_gap_restarts_debounce_and_clears_old_warning",[]{
        BatteryMonitor monitor;feed(monitor,battery(3400),0,9000);
        monitor.update(battery(3400),12001);CHECK(monitor.warning()==BatteryWarning::None);
        feed(monitor,battery(3400),13001,9000);CHECK(monitor.warning()==BatteryWarning::Low);
        monitor.update(battery(3400),25002);CHECK(monitor.warning()==BatteryWarning::None);
    });
    test("battery_warning_timing_handles_millisecond_wrap",[]{
        BatteryMonitor monitor;const std::uint32_t start=0xfffff000u;
        feed(monitor,battery(3400),start,10000);CHECK(monitor.warning()==BatteryWarning::Low);
        feed(monitor,battery(3700),start+11000,5000);CHECK(monitor.warning()==BatteryWarning::None);
    });
    test("battery_warning_ignores_historical_fault_and_never_invents_capacity",[]{
        BatteryMonitor monitor;auto s=battery(3900);s.faults_valid=true;s.fault_history=0x10;
        feed(monitor,s,0,20000);CHECK(monitor.warning()==BatteryWarning::None);
        CHECK(s.bat_mv==3900);CHECK(s.charge==ChargeState::Unknown);
    });
}
