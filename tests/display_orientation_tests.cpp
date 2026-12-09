#include "../firmware/display_orientation.h"
#include "test.hpp"
using namespace mylo::board;

int main() {
    test("touch_targets_follow_clockwise_display_at_all_corners", [] {
        DisplayPoint point{};
        CHECK(touch_to_display(239, 0, point)); // logical top-left
        CHECK(point.x == 0 && point.y == 0);
        CHECK(touch_to_display(239, 239, point)); // logical top-right
        CHECK(point.x == 239 && point.y == 0);
        CHECK(touch_to_display(0, 0, point)); // logical bottom-left
        CHECK(point.x == 0 && point.y == 239);
        CHECK(touch_to_display(0, 239, point)); // logical bottom-right
        CHECK(point.x == 239 && point.y == 239);
    });
    test("asymmetric_touch_is_neither_mirrored_nor_rotated_twice", [] {
        DisplayPoint point{};
        CHECK(touch_to_display(55, 120, point));
        CHECK(point.x == 120 && point.y == 184);
    });
    test("invalid_touch_is_rejected_without_changing_output", [] {
        DisplayPoint point{17, 29};
        CHECK(!touch_to_display(-1, 0, point));
        CHECK(!touch_to_display(0, -1, point));
        CHECK(!touch_to_display(240, 0, point));
        CHECK(!touch_to_display(0, 240, point));
        CHECK(!touch_to_display(4095, 4095, point));
        CHECK(point.x == 17 && point.y == 29);
    });
}
