#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>

namespace mylo::splash {
constexpr std::size_t count = 240*240;
constexpr std::size_t size = 8+2*count+4;
inline std::uint32_t u32(const std::uint8_t* p) {
    return p[0]|(std::uint32_t(p[1])<<8)|(std::uint32_t(p[2])<<16)|(std::uint32_t(p[3])<<24);
}
inline std::uint32_t crc(const std::uint8_t* data,std::size_t length) {
    std::uint32_t c=~0u;
    while(length--){
        c^=*data++;
        for(int bit=0;bit<8;++bit)c=(c>>1)^((c&1u)?0xedb88320u:0u);
    }
    return ~c;
}
// Zero means use factory artwork. Never expose a partially verified frame.
inline unsigned decode(const std::uint8_t* bytes,std::size_t length,std::uint16_t* frame,std::size_t capacity) {
    if(!bytes||!frame||capacity<count||length!=size||std::memcmp(bytes,"MYS1",4))return 0;
    const auto duration=u32(bytes+4);
    if(duration<300||duration>3000||crc(bytes,size-4)!=u32(bytes+size-4))return 0;
    for(std::size_t i=0;i<count;++i)frame[i]=bytes[8+i*2]|(bytes[9+i*2]<<8);
    return duration;
}
}
