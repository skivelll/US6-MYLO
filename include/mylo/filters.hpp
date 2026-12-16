#pragma once
#include <cstddef>
#include <cstdint>
#include "mylo/recipes.hpp"

namespace mylo {
enum class FilterId { Clean, WarmMemory, Summer2007, ColdYard, PinkNoise, Mono };
const char* filter_name(FilterId filter);
inline FilterId next_filter(FilterId current,int direction) {
    int i=int(current);
    if(i<0||i>9)i=0;
    do {i=(i+(direction<0?9:1))%10;} while(i>=6&&!recipe_bank().slots[i-6].name[0]);
    return static_cast<FilterId>(i);
}
// No allocation. Exact in-place allowed; partial overlap/unknown IDs return false
// without modifying output. RGB565 is numeric RRRRRGGGGGGBBBBB (not byte order).
bool filter_rgb565(FilterId filter, const std::uint16_t* source,
                   std::uint16_t* destination, std::size_t count);
}
