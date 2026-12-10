#include "mylo/battery_monitor.hpp"
#include "test.hpp"
using namespace mylo;
namespace {
PowerStatus battery(unsigned mv) {
    PowerStatus s;s.available=s.adc_valid=s.battery_voltage_valid=s.voltage_is_battery=true;
    s.source=PowerSource::Battery;s.bat_mv=static_cast<std::uint16_t>(mv);return s;
}
void feed(BatteryMonitor& monitor,const PowerStatus& s,std::uint32_t start,unsigned duration) {
    for(unsigned offset=0;offset<=duration;offset+=1000) monitor.update(s,start+offset);
}
}
int main() {
    test("battery_warning_waits_for_sustained_low_voltage",[]{
        BatteryMonitor monitor;CHECK(monitor.warning()==BatteryWarning::Unknown);
        feed(monitor,battery(3500),100,9000);CHECK(monitor.warning()==BatteryWarning::None);
        monitor.update(battery(3500),10100);CHECK(monitor.warning()==BatteryWarning::Low);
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
    test("battery_invalid_or_usb_data_clear_warning_and_timing",[]{
        for(unsigned invalid=0;invalid<9;++invalid) {
            BatteryMonitor monitor;feed(monitor,battery(3300),0,10000);
            auto s=battery(3300);
            switch(invalid) {
                case 0:s.available=false;break;
                case 1:s.adc_valid=false;break;
                case 2:s.battery_voltage_valid=false;break;
                case 3:s.voltage_is_battery=false;break;
                case 4:s.source=PowerSource::Usb;break;
                case 5:s.source=PowerSource::Unknown;break;
                case 6:s.control_error=true;break;
                case 7:s.charge=ChargeState::Fault;break;
                case 8:s.faults_valid=true;s.fault_current=0x10;break;
            }
            monitor.update(s,11000);CHECK(monitor.warning()==BatteryWarning::Unknown);
            feed(monitor,battery(3300),12000,9000);CHECK(monitor.warning()==BatteryWarning::None);
        }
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
