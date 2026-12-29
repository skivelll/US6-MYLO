#pragma once
#include <cstdint>
#include <algorithm>

namespace mylo::board {
inline constexpr std::int16_t display_edge = 240;
// Keep the verified ST7789 address window. Rotate each LVGL tile by 180
// in that window, avoiding any dependency on the panel's opposite RAM offset.
inline constexpr std::uint8_t panel_rotation = 1;
inline constexpr std::uint8_t display_rotation = (panel_rotation + 2) % 4;
constexpr int opposite(int n) { return display_edge - 1 - n; }

struct DisplayPoint {
    std::int16_t x;
    std::int16_t y;
};

template<class Pixel>
DisplayPoint turn_tile(int right,int bottom,Pixel* pixels,int count) {
    std::reverse(pixels,pixels+count);
    return {static_cast<std::int16_t>(opposite(right)),static_cast<std::int16_t>(opposite(bottom))};
}

constexpr bool touch_to_display(int raw_x, int raw_y, DisplayPoint& point) {
    if (raw_x < 0 || raw_y < 0 || raw_x >= display_edge || raw_y >= display_edge)
        return false;
    // Undo both the panel rotation and the case half-turn.
    point = {static_cast<std::int16_t>(opposite(raw_y)),
             static_cast<std::int16_t>(raw_x)};
    return true;
}
} // namespace mylo::board
