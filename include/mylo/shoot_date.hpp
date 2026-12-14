#pragma once
#include "mylo/images.hpp"
#include <cstdio>
#include <string>

namespace mylo {
inline std::string shoot_date_text(std::optional<CivilDate> d) {
    if (!d || !valid_date(*d)) return {};
    char value[16];
    std::snprintf(value,sizeof value,"%04d-%02d-%02d",d->year,d->month,d->day);
    return value;
}
inline std::optional<CivilDate> parse_shoot_date(const std::string& text) {
    CivilDate date;
    if (text.size()!=10 || std::sscanf(text.c_str(),"%4d-%2d-%2d",&date.year,&date.month,&date.day)!=3 ||
        shoot_date_text(date)!=text) return {};
    return date;
}
}
