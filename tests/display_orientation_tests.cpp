#include "../firmware/display_orientation.h"
#include "test.hpp"
using namespace mylo::board;

int main() {
    test("asymmetric_tile_pixels_and_touch_follow_the_same_half_turn", [] {
        int tile[]={1,2,3,4,5,6};
        const auto origin=turn_tile(19,32,tile,6);
        CHECK(origin.x==220&&origin.y==207);
        for(int i=0;i<6;++i){
            CHECK(tile[i]==6-i);
            DisplayPoint logical{};
            CHECK(touch_to_display(opposite(origin.y+i/3),origin.x+i%3,logical));
            CHECK(logical.x==19-i%3&&logical.y==32-i/3);
        }
    });
    test("touch_targets_follow_case_half_turn_at_all_corners", [] {
        DisplayPoint point{};
        CHECK(display_rotation==3);
        CHECK(touch_to_display(0,239,point));
        CHECK(point.x==0&&point.y==0);
        CHECK(touch_to_display(0,0,point));
        CHECK(point.x==239&&point.y==0);
        CHECK(touch_to_display(239,239,point));
        CHECK(point.x==0&&point.y==239);
        CHECK(touch_to_display(239,0,point));
        CHECK(point.x==239&&point.y==239);
    });
    test("asymmetric_touch_is_neither_mirrored_nor_rotated_twice", [] {
        DisplayPoint point{};
        CHECK(touch_to_display(55, 120, point));
        CHECK(point.x == 119 && point.y == 55);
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
