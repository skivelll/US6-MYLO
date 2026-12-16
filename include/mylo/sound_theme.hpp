#pragma once
#include "mylo/shutter.hpp"
#include "mylo/sound_bank.hpp"
#include <cstddef>

namespace mylo {
// MYA1, theme ID, volume %, CRC16-CCITT-FALSE (little endian) over the first six bytes.
struct ShutterTheme { unsigned id=0, volume=50; };
inline bool read_theme(const char* bytes, std::size_t length, ShutterTheme& out){
    if(!bytes || length!=8 || bytes[0]!='M'||bytes[1]!='Y'||bytes[2]!='A'||bytes[3]!='1')return false;
    auto b=reinterpret_cast<const unsigned char*>(bytes);
    if(b[4]>7 || b[5]>100)return false;
    std::uint16_t crc=0xffff;
    for(unsigned i=0;i<6;i++){
        crc^=b[i]<<8;
        for(int j=0;j<8;j++)crc=(crc<<1)^((crc&0x8000)?0x1021:0);
    }
    if(crc!=(b[6]|(b[7]<<8)))return false;
    out={b[4],b[5]};
    return true;
}
struct ShutterClip {
    const std::int8_t* pcm;
    unsigned frames;
    // Designed for an existing queued audio worker, streamed one sample per channel.
    std::int16_t sample(unsigned n,int peak) const {
        if(n>=frames||peak<=0)return 0;
        if(peak>4096)peak=4096;
        return pcm ? static_cast<std::int16_t>(int(pcm[n])*peak/128) : shutter_sample(n,peak);
    }
};
inline ShutterClip shutter_clip(unsigned id){
    using namespace sfx;
    static constexpr ShutterClip clips[]={
        {nullptr,shutter_frames},{Classic,sizeof Classic},{Digital,sizeof Digital},
        {Film,sizeof Film},{Soft,sizeof Soft},{Pixel,sizeof Pixel},{Meow,sizeof Meow},{nullptr,0}
    };
    return clips[id<8?id:0];
}
}
