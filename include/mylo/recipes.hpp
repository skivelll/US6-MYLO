#pragma once
#include <array>
#include <cstdint>
#include <cstring>

namespace mylo {
struct Recipe {
    char name[33]{};
    std::uint8_t base=0;
    std::int8_t p[4]{};
};
struct RecipeBank {
    std::uint32_t generation=0;
    Recipe slots[4]{};
};
using RecipeBytes=std::array<std::uint8_t,164>;
inline bool recipe_valid(const Recipe& r){
    if(r.base>5)return false;
    for(auto v:r.p)if(v < -100 || v>100)return false;
    if(!r.name[0]||r.name[0]==' ')return false;
    unsigned i=0,chars=0;
    while(i<33 && r.name[i]){
        if(++chars>16)return false;
        auto a=static_cast<unsigned char>(r.name[i++]);
        if((a>='A'&&a<='Z')||(a>='a'&&a<='z')||(a>='0'&&a<='9')||
           a==' '||a=='-'||a=='_'||a=='.')continue;
        if(i>=33)return false;
        auto b=static_cast<unsigned char>(r.name[i++]);
        if(!(a==0xd0 && ((b>=0x90&&b<=0xbf)||b==0x81)) &&
           !(a==0xd1 && ((b>=0x80&&b<=0x8f)||b==0x91)))return false;
    }
    if(i>=33||r.name[i-1]==' ')return false;
    for(;i<33;++i)if(r.name[i])return false;
    return true;
}
inline std::uint32_t recipe_crc(const RecipeBytes& bytes){
    std::uint32_t c=0xffffffffu;
    for(unsigned i=0;i<160;++i){
        c^=bytes[i];
        for(unsigned b=0;b<8;++b)c=(c>>1)^((c&1)?0xedb88320u:0);
    }
    return ~c;
}
inline RecipeBytes encode_bank(const RecipeBank& bank){
    RecipeBytes b{'M','Y','R','1'};
    for(unsigned i=0;i<4;++i)b[4+i]=std::uint8_t(bank.generation>>(8*i));
    for(unsigned i=0;i<4;++i){
        const Recipe& r=bank.slots[i];
        auto* dest=b.data()+8+38*i;
        std::memcpy(dest,r.name,33);dest[33]=r.base;
        std::memcpy(dest+34,r.p,4);
    }
    const auto crc=recipe_crc(b);
    for(unsigned i=0;i<4;++i)b[160+i]=std::uint8_t(crc>>(8*i));
    return b;
}
inline bool decode_bank(const RecipeBytes& b,RecipeBank& bank){
    if(std::memcmp(b.data(),"MYR1",4))return false;
    RecipeBank parsed{};
    const auto crc=recipe_crc(b);
    for(unsigned i=0;i<4;++i){
        if(b[160+i]!=std::uint8_t(crc>>(8*i)))return false;
        parsed.generation|=std::uint32_t(b[4+i])<<(8*i);
        Recipe& r=parsed.slots[i];
        const auto* src=b.data()+8+38*i;
        if(!*src){
            for(int k=1;k<38;++k)if(src[k])return false;
            continue;
        }
        std::memcpy(r.name,src,33);r.base=src[33];
        std::memcpy(r.p,src+34,4);
        if(!recipe_valid(r))return false;
    }
    bank=parsed;return true;
}
// A partial write cannot shadow an intact earlier slot, even on generation wrap.
inline int newest_bank(const RecipeBytes& a,const RecipeBytes& b,RecipeBank& result){
    RecipeBank other{};
    const bool first=decode_bank(a,result);
    if(decode_bank(b,other)&&(!first||std::int32_t(other.generation-result.generation)>0)){
        result=other;return 1;
    }
    if(!first)result={};
    return first?0:-1;
}
inline RecipeBank& recipe_bank(){static RecipeBank value;return value;}
inline std::uint32_t recipe_generation(){return recipe_bank().generation;}
}
