#pragma once
#include <cstdint>

namespace mylo::board {
inline constexpr std::int16_t display_edge = 240;
// Arduino_ST7789 rotation 1 turns the baseline image 90 degrees clockwise.
inline constexpr std::uint8_t display_rotation = 1;

struct DisplayPoint {
    std::int16_t x;
    std::int16_t y;
};

constexpr bool touch_to_display(int raw_x, int raw_y, DisplayPoint& point) {
    if (raw_x < 0 || raw_y < 0 || raw_x >= display_edge || raw_y >= display_edge)
        return false;
    // Inverse of physical clockwise rotation: (x,y) -> (239-y,x).
    point = {static_cast<std::int16_t>(raw_y),
             static_cast<std::int16_t>(display_edge - 1 - raw_x)};
    return true;
}
} // namespace mylo::board
