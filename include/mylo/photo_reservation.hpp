#pragma once
#include <cstdint>
#include <string_view>

namespace mylo {
inline unsigned reserved_number(std::string_view name) {
    if(name.size()<12 || (name[11]!='.' && name[11]!='_'))return 0;
    constexpr char prefix[]="MYLO";
    for(unsigned i=0;i<4;++i)
        if(name[i]!=prefix[i] && name[i]!=prefix[i]+32)return 0;
    if(name[4]!='_')return 0;
    unsigned n=0;
    for(unsigned i=5;i<11;++i){
        if(name[i]<'0'||name[i]>'9')return 0;
        n=n*10+unsigned(name[i]-'0');
    }
    return n;
}
}
