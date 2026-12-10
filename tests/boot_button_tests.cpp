#include "mylo/boot_button.hpp"
#include "test.hpp"
using namespace mylo;
using Event=BootButtonEvent;
int main() {
    test("boot_short_press_is_only_a_debounced_press_and_release",[]{
        BootButton button;button.begin(0,false);
        CHECK(button.tick(10,true,true)==Event::None);
        CHECK(button.tick(44,true,true)==Event::None);
        CHECK(button.tick(45,true,true)==Event::Pressed);CHECK(button.down());
        CHECK(button.tick(100,false,true)==Event::None);
        CHECK(button.tick(134,false,true)==Event::None);
        CHECK(button.tick(135,false,true)==Event::Released);CHECK(!button.down());
        CHECK(button.tick(10000,false,true)==Event::None);
    });
    test("boot_two_second_hold_waits_for_stable_release_before_sleep",[]{
        BootButton button;button.begin(0,false);button.tick(10,true,true);
        CHECK(button.tick(45,true,true)==Event::Pressed);
        CHECK(button.tick(2044,true,true)==Event::None);CHECK(!button.hold_ready());
        CHECK(button.tick(2045,true,true)==Event::HoldReady);CHECK(button.hold_ready());
        CHECK(button.tick(8000,true,true)==Event::None);
        CHECK(button.tick(8010,false,true)==Event::None);CHECK(button.down());
        CHECK(button.tick(8044,false,true)==Event::None);
        CHECK(button.tick(8045,false,true)==Event::SleepRequested);
        CHECK(!button.down());CHECK(!button.hold_ready());CHECK(button.tick(9000,false,true)==Event::None);
    });
    test("boot_busy_at_start_consumes_hold_even_if_it_later_becomes_allowed",[]{
        BootButton button;button.begin(0,false);button.tick(10,true,false);
        CHECK(button.tick(45,true,false)==Event::Pressed);
        CHECK(button.tick(1000,true,true)==Event::None);
        CHECK(button.tick(2045,true,true)==Event::Rejected);CHECK(!button.hold_ready());
        CHECK(button.tick(5000,true,true)==Event::None);
        button.tick(5010,false,true);CHECK(button.tick(5045,false,true)==Event::Released);
        button.tick(6000,true,true);CHECK(button.tick(6035,true,true)==Event::Pressed);
        CHECK(button.tick(8035,true,true)==Event::HoldReady);
        button.tick(8040,false,true);CHECK(button.tick(8075,false,true)==Event::SleepRequested);
    });
    test("boot_unsafe_flip_after_ready_rejects_once_without_delayed_sleep",[]{
        BootButton button;button.begin(0,false);button.tick(10,true,true);button.tick(45,true,true);
        CHECK(button.tick(2045,true,true)==Event::HoldReady);
        CHECK(button.tick(2050,true,false)==Event::Rejected);CHECK(!button.hold_ready());
        CHECK(button.tick(2060,true,true)==Event::None);
        button.tick(2100,false,true);CHECK(button.tick(2135,false,true)==Event::Released);
    });
    test("boot_checks_safety_again_on_release",[]{
        BootButton button;button.begin(0,false);button.tick(10,true,true);button.tick(45,true,true);
        CHECK(button.tick(2045,true,true)==Event::HoldReady);
        CHECK(button.tick(2050,false,true)==Event::None);
        CHECK(button.tick(2085,false,false)==Event::Rejected);CHECK(!button.down());
        CHECK(button.tick(2090,false,true)==Event::None);
    });
    test("boot_release_debounce_does_not_extend_a_short_hold_to_two_seconds",[]{
        BootButton button;button.begin(0,false);button.tick(10,true,true);button.tick(45,true,true);
        CHECK(button.tick(2044,false,true)==Event::None);
        CHECK(button.tick(2045,false,true)==Event::None);
        CHECK(button.tick(2079,false,true)==Event::Released);
        button.tick(3000,true,true);button.tick(3035,true,true);
        CHECK(button.tick(5035,false,true)==Event::HoldReady);
        CHECK(button.tick(5070,false,true)==Event::SleepRequested);
    });
    test("boot_chatter_never_creates_an_extra_gesture",[]{
        BootButton button;button.begin(0,false);
        button.tick(10,true,true);button.tick(20,false,true);button.tick(30,true,true);
        CHECK(button.tick(64,true,true)==Event::None);CHECK(button.tick(65,true,true)==Event::Pressed);
        button.tick(100,false,true);button.tick(120,true,true);button.tick(130,false,true);
        CHECK(button.tick(164,false,true)==Event::None);CHECK(button.tick(165,false,true)==Event::Released);
        CHECK(button.tick(5000,false,true)==Event::None);
    });
    test("boot_startup_held_button_is_consumed_until_a_stable_release",[]{
        BootButton button;button.begin(0,true);CHECK(button.down());
        CHECK(button.tick(5000,true,true)==Event::None);CHECK(!button.hold_ready());
        button.tick(5010,false,true);button.tick(5020,true,true);button.tick(5030,false,true);
        CHECK(button.tick(5064,false,true)==Event::None);CHECK(button.tick(5065,false,true)==Event::None);
        CHECK(!button.down());button.tick(6000,true,true);
        CHECK(button.tick(6035,true,true)==Event::Pressed);CHECK(button.tick(8035,true,true)==Event::HoldReady);
    });
    test("boot_hold_and_release_timing_survives_millis_wrap",[]{
        BootButton button;button.begin(0xffffffe0u,false);button.tick(0xfffffff0u,true,true);
        CHECK(button.tick(0x13u,true,true)==Event::Pressed);
        CHECK(button.tick(0x7e2u,true,true)==Event::None);
        CHECK(button.tick(0x7e3u,true,true)==Event::HoldReady);
        CHECK(button.tick(0x800u,false,true)==Event::None);
        CHECK(button.tick(0x823u,false,true)==Event::SleepRequested);
    });
    test("boot_first_tick_without_begin_treats_existing_hold_as_startup",[]{
        BootButton button;CHECK(button.tick(100,true,true)==Event::None);
        CHECK(button.tick(10000,true,true)==Event::None);
        button.tick(10010,false,true);CHECK(button.tick(10045,false,true)==Event::None);
        button.tick(11000,true,true);CHECK(button.tick(11035,true,true)==Event::Pressed);
    });
}
