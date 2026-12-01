#pragma once
#include <cstddef>
#include <cstdint>

namespace mylo {
enum class FilterId { Clean, WarmMemory, Summer2007, ColdYard, PinkNoise, Mono };
const char* filter_name(FilterId filter);
// No allocation. Exact in-place allowed; partial overlap/unknown IDs return false
// without modifying output. RGB565 is numeric RRRRRGGGGGGBBBBB (not byte order).
bool filter_rgb565(FilterId filter, const std::uint16_t* source,
                   std::uint16_t* destination, std::size_t count);
}
