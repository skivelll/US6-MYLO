#pragma once
#include <cstddef>
#include <cstdint>

namespace mylo {
// The SDK frame's width/height are copied from the current requested
// sensor mode, not from the queued JPEG. Check the actual baseline header.
// This gates frame identity, not a replacement for a full JPEG decoder.
struct JpegDimensions {
    unsigned width=0,height=0;
    constexpr bool valid() const {return width&&height;}
    constexpr bool matches(unsigned w,unsigned h) const {
        return valid()&&width==w&&height==h;
    }
};
inline JpegDimensions jpeg_dimensions(const std::uint8_t* data,std::size_t size) {
    if(!data||size<4||data[0]!=0xff||data[1]!=0xd8||
       data[size-2]!=0xff||data[size-1]!=0xd9)return {};
    std::size_t p=2;
    JpegDimensions found{};
    while(p<size-2) {
        if(data[p++]!=0xff)return {};
        while(p<size-2&&data[p]==0xff)++p;
        if(p>=size-2)return {};
        const auto marker=data[p++];
        if(marker==0||marker==0xd8||marker==0xd9||marker==1||
           (marker>=0xd0&&marker<=0xd7))return {};
        if(size-2-p<2)return {};
        const unsigned length=(unsigned(data[p])<<8)|data[p+1];
        if(length<2||length>size-2-p)return {};
        if(marker==0xc0) {
            if(found.valid()||length<11||data[p+2]!=8)return {};
            const unsigned count=data[p+7];
            if((count!=1&&count!=3)||length!=8+3*count)return {};
            found.height=(unsigned(data[p+3])<<8)|data[p+4];
            found.width=(unsigned(data[p+5])<<8)|data[p+6];
            if(!found.valid())return {};
        }else if((marker>=0xc1&&marker<=0xcf)&&marker!=0xc4&&marker!=0xc8&&marker!=0xcc) {
            return {}; // OV5640 sensor emits baseline JPEG, do not accept other SOFs.
        }else if(marker==0xda) {
            if(!found.valid()||length<8)return {};
            const unsigned components=data[p+2];
            if((components!=1&&components!=3)||length!=6+2*components||
               p+length>=size-2)return {};
            return found;
        }
        p+=length;
    }
    return {};
}
enum class FrameAction {Discard,Take,Fail};
class QsxgaSettle {
public:
    static constexpr unsigned max_attempts=6;
    FrameAction observe(bool valid) {
        if(terminal_)return FrameAction::Fail;
        ++attempts_;
        consecutive_=valid?consecutive_+1:0;
        if(consecutive_==3){terminal_=true;return FrameAction::Take;}
        if(attempts_>=max_attempts){terminal_=true;return FrameAction::Fail;}
        return FrameAction::Discard;
    }
    unsigned accepted() const{return consecutive_;}
private:
    unsigned attempts_=0,consecutive_=0;
    bool terminal_=false;
};
}