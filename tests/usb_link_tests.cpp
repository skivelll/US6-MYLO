#include "mylo/usb_link.hpp"
#include "test.hpp"
using namespace mylo;
int main() {
    test("late_bus_reset_gets_four_seconds_of_continuous_absence",[]{
        UsbLinkPolicy p;p.tick(0,true,true,true);
        CHECK(p.tick(90000,true,true,false)==UsbLinkAction::None);
        CHECK(p.tick(90100,true,true,true)==UsbLinkAction::None);
        CHECK(p.tick(96000,true,true,false)==UsbLinkAction::None);
        CHECK(p.tick(99999,true,true,false)==UsbLinkAction::None);
        CHECK(p.tick(100000,true,true,false)==UsbLinkAction::Detach);
    });
    test("usb_never_calls_driver_while_known_power_is_absent",[]{
        UsbLinkPolicy p;
        for(std::uint32_t t=0;t<=10000;t+=100)
            CHECK(p.tick(t,true,false,false)==UsbLinkAction::None);
        CHECK(p.attached());CHECK(p.attempts()==0);
        p.tick(11000,true,true,false);
        CHECK(p.tick(11200,true,true,false)==UsbLinkAction::Detach);
        CHECK(p.tick(11399,true,true,false)==UsbLinkAction::None);
        CHECK(p.tick(11400,true,true,false)==UsbLinkAction::Attach);
    });
    test("usb_mounted_link_is_not_sacrificed_on_contradictory_power_return",[]{
        UsbLinkPolicy p;p.tick(0,true,true,true);
        CHECK(p.tick(10,true,false,true)==UsbLinkAction::None);
        CHECK(p.tick(110,true,false,true)==UsbLinkAction::None);
        CHECK(p.tick(600,true,true,true)==UsbLinkAction::None);
        CHECK(p.tick(800,true,true,true)==UsbLinkAction::None);
        for(std::uint32_t t=1000;t<=30000;t+=1000)
            CHECK(p.tick(t,true,true,true)==UsbLinkAction::None);
        CHECK(p.attached()&&p.attempts()==0);
    });
    test("actual_unmount_recovery_waits_for_active_exchange_release",[]{
        UsbLinkPolicy p;p.tick(0,true,true,true);
        CHECK(p.tick(10,true,true,false,true)==UsbLinkAction::None);
        CHECK(p.tick(9000,true,true,false,true)==UsbLinkAction::None);
        CHECK(p.tick(10000,true,true,false)==UsbLinkAction::None);
        CHECK(p.tick(13999,true,true,false)==UsbLinkAction::None);
        CHECK(p.tick(14000,true,true,false)==UsbLinkAction::Detach);
        CHECK(p.reason()==UsbLinkReason::UnmountedTimeout);
        CHECK(p.tick(14200,true,true,false)==UsbLinkAction::Attach);
        CHECK(p.reason()==UsbLinkReason::AttachAfterDetach);
    });
    test("physical_return_already_mounted_needs_no_forced_recovery",[]{
        UsbLinkPolicy p;p.tick(0,true,true,true);
        p.tick(100,true,false,false);p.tick(200,true,false,false);
        CHECK(p.tick(300,true,true,true)==UsbLinkAction::None);
        CHECK(p.tick(500,true,true,true)==UsbLinkAction::None);
        CHECK(p.attached()&&p.attempts()==0);
    });
    test("usb_brief_power_dip_does_not_arm_physical_return",[]{
        UsbLinkPolicy p;p.tick(0,true,true,true);p.tick(10,true,false,true);
        CHECK(p.tick(50,true,true,true)==UsbLinkAction::None);
        CHECK(p.tick(10000,true,true,true)==UsbLinkAction::None);CHECK(p.attempts()==0);
    });
    test("usb_unknown_intervals_do_not_qualify_edges_or_reattachment",[]{
        UsbLinkPolicy p;p.tick(0,true,true,true);p.tick(10,true,false,false);
        p.tick(1000,false,false,false);p.tick(2000,true,false,false);
        p.tick(2100,true,false,false);p.tick(2200,true,true,false);
        CHECK(p.tick(2300,false,false,false)==UsbLinkAction::None);CHECK(p.attached());
        p.tick(2400,true,true,false);CHECK(p.tick(2599,true,true,false)==UsbLinkAction::None);
        CHECK(p.tick(2600,true,true,false)==UsbLinkAction::Detach);
        p.tick(2700,false,false,false);CHECK(!p.attached());
        p.tick(2800,true,true,false);CHECK(p.tick(2999,true,true,false)==UsbLinkAction::None);
        CHECK(p.tick(3000,true,true,false)==UsbLinkAction::Attach);
    });
    test("usb_healthy_first_connection_is_not_interrupted",[]{
        UsbLinkPolicy p;p.tick(0,true,true,true);
        for(std::uint32_t t=1000;t<=60000;t+=1000)
            CHECK(p.tick(t,true,true,true)==UsbLinkAction::None);
        CHECK(p.attached());CHECK(p.attempts()==0);
    });
    test("usb_unmounted_fallback_budget_is_two_cycles_per_observed_plug",[]{
        UsbLinkPolicy p;p.tick(0,true,true,false);
        CHECK(p.tick(3999,true,true,false)==UsbLinkAction::None);
        CHECK(p.tick(4000,true,true,false)==UsbLinkAction::Detach);
        CHECK(p.tick(4200,true,true,false)==UsbLinkAction::Attach);
        CHECK(p.tick(8200,true,true,false)==UsbLinkAction::Detach);
        CHECK(p.tick(8400,true,true,false)==UsbLinkAction::Attach);
        CHECK(p.tick(99999,true,true,false)==UsbLinkAction::None);CHECK(p.attempts()==2);
        CHECK(p.tick(100000,false,false,false)==UsbLinkAction::None);CHECK(p.attempts()==2);
        p.tick(100100,true,false,false);p.tick(100200,true,false,false);CHECK(p.attempts()==0);
        p.tick(100300,true,true,false);CHECK(p.tick(100500,true,true,false)==UsbLinkAction::Detach);
        CHECK(p.tick(100700,true,true,false)==UsbLinkAction::Attach);
        CHECK(p.tick(104700,true,true,false)==UsbLinkAction::Detach);CHECK(p.attempts()==1);
    });
    test("usb_power_loss_during_detach_wait_cancels_attach_until_new_high",[]{
        UsbLinkPolicy p;p.tick(0,true,true,false);p.tick(4000,true,true,false);
        CHECK(p.tick(4100,true,false,false)==UsbLinkAction::None);
        CHECK(p.tick(4200,true,false,false)==UsbLinkAction::None);CHECK(!p.attached());
        p.tick(5000,true,true,false);CHECK(p.tick(5199,true,true,false)==UsbLinkAction::None);
        CHECK(p.tick(5200,true,true,false)==UsbLinkAction::Attach);
        CHECK(p.tick(6000,true,true,true)==UsbLinkAction::None);
    });
    test("usb_return_and_attach_timers_survive_millis_wrap",[]{
        UsbLinkPolicy p;p.tick(0xffffff00u,true,false,false);
        p.tick(0xffffff64u,true,false,false);
        p.tick(0xfffffff0u,true,true,false);
        CHECK(p.tick(0xb7u,true,true,false)==UsbLinkAction::None);
        CHECK(p.tick(0xb8u,true,true,false)==UsbLinkAction::Detach);
        CHECK(p.tick(0x17fu,true,true,false)==UsbLinkAction::None);
        CHECK(p.tick(0x180u,true,true,false)==UsbLinkAction::Attach);
    });
}
