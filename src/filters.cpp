#include "mylo/filters.hpp"
#include <algorithm>
#include <limits>

namespace mylo {
namespace {
bool valid(FilterId id) {
    const int k=int(id);
    return k>=0 && (k<6 || (k<10 && recipe_bank().slots[k-6].name[0]));
}
int clamp(int value) { return std::clamp(value, 0, 255); }
std::uint16_t transform(FilterId id, std::uint16_t pixel) {
    if (id == FilterId::Clean) return pixel;
    int r = (pixel >> 11) * 255 / 31;
    int g = ((pixel >> 5) & 63) * 255 / 63;
    int b = (pixel & 31) * 255 / 31;
    const int y = (77 * r + 150 * g + 29 * b) / 256;
    if (id == FilterId::Mono) {
        r = g = b = clamp((y - 128) * 272 / 256 + 133);
    } else {
        int saturation = 256, contrast = 256, lift = 0;
        int red = 0, green = 0, blue = 0;
        switch (id) {
        case FilterId::WarmMemory:
            saturation = 224; contrast = 224; lift = 8;
            red = 14; green = 4; blue = -10; break;
        case FilterId::Summer2007:
            saturation = 304; contrast = 288;
            red = 18 * y / 255 - 4 * (255 - y) / 255;
            blue = 16 * (255 - y) / 255; break;
        case FilterId::ColdYard:
            saturation = 208;
            red = -10; blue = 20 * (255 - y) / 255;
            green = g > r && g > b ? -16 : -2; break;
        case FilterId::PinkNoise:
            saturation = 216; contrast = 224; lift = 8;
            red = 18; green = -10; blue = 12; break;
        default: break;
        }
        r = clamp(((y + (r - y) * saturation / 256 - 128) * contrast / 256) + 128 + lift + red);
        g = clamp(((y + (g - y) * saturation / 256 - 128) * contrast / 256) + 128 + lift + green);
        b = clamp(((y + (b - y) * saturation / 256 - 128) * contrast / 256) + 128 + lift + blue);
    }
    return static_cast<std::uint16_t>(((r * 31 + 127) / 255) << 11 |
                                      ((g * 63 + 127) / 255) << 5 |
                                      ((b * 31 + 127) / 255));
}
}
const char* filter_name(FilterId id) {
    const char* names[]{"ЧИСТО", "ТЁПЛАЯ ПАМЯТЬ", "ЛЕТО 2007", "ХОЛОДНЫЙ ДВОР", "РОЗОВЫЙ ШУМ", "Ч/Б ДЕЛА"};
    if(!valid(id))return nullptr;
    return int(id)<6?names[int(id)]:recipe_bank().slots[int(id)-6].name;
}
bool filter_rgb565(FilterId filter, const std::uint16_t* source,
                   std::uint16_t* destination, std::size_t count) {
    if (!valid(filter) || count > std::numeric_limits<std::size_t>::max() / sizeof(std::uint16_t)) return false;
    if (count && (!source || !destination)) return false;
    const auto from = reinterpret_cast<std::uintptr_t>(source);
    const auto to = reinterpret_cast<std::uintptr_t>(destination);
    const auto distance = from > to ? from - to : to - from;
    if (from != to && distance < count * sizeof(std::uint16_t)) return false;
    if(int(filter)<6){
        for(std::size_t i=0;i<count;++i)destination[i]=transform(filter,source[i]);
        return true;
    }
    const auto& recipe=recipe_bank().slots[int(filter)-6];
    const auto* p=recipe.p;
    for(std::size_t i=0;i<count;++i){
        const auto v=transform(static_cast<FilterId>(recipe.base),source[i]);
        const int r=((v>>11)*255+15)/31,g=(((v>>5)&63)*255+31)/63,b=((v&31)*255+15)/31;
        const int y=(77*r+150*g+29*b+128)>>8;
        auto adjust=[&](int c,int warmth){
            const int a=((y-128)*100+(c-y)*(100+p[2]))*(100+p[1]);
            return clamp((a+5000+10000*(128+p[0])+5500*warmth)/10000);
        };
        destination[i]=std::uint16_t(((adjust(r,p[3])*31+127)/255)<<11 |
                        ((adjust(g,0)*63+127)/255)<<5 | ((adjust(b,-p[3])*31+127)/255));
    }
    return true;
}
}
