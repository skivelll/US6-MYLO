#pragma once
#include "mylo/power_snapshot.hpp"
#include <cstdint>

namespace mylo::sleep_power {
enum class Result { ReadError, Unexpected, Battery, Usb };

// Read only. Never consume the PMU fault latch here. The awake controller
// owns both fault reads, all corrections and any charge authorization.
template<class Read> Result inspect(Read read,powertrace::Snapshot* snapshot=nullptr,bool usb_only=false) {
    const auto sample=[&](std::uint8_t reg,std::uint8_t& value){
        const bool ok=read(reg,value);
        if(snapshot){if(ok)snapshot->set(reg,value);else snapshot->error(reg);}
        return ok;
    };
    std::uint8_t id, bus, status, cfg, current, preterm, voltage, timer, end, finalBus;
    if(!sample(0x14,id)) return Result::ReadError;
    if((id&0x38)!=8) return Result::Unexpected;
    if(!sample(0x11,bus)||!sample(0x0b,status)||!sample(3,cfg)||
       !sample(4,current)||!sample(5,preterm)||!sample(6,voltage)||
       !sample(7,timer)) return Result::ReadError;
    // R6 inhibited profile preserves the two non-voltage bits of REG06.
    const bool held=!(cfg&0xb0)&&!(timer&0x30)&&current==2&&preterm==0&&(voltage&0xfc)==0x40;
    const unsigned source=status>>5;
    const bool usb=(bus&0x80)&&(status&4)&&source>=1&&source<=6;
    if(snapshot&&held&&(!usb_only||usb)){
        std::uint8_t compensation=0;
        // An optional diagnostic read, only after observing inhibit; keep
        // the original final checks after it. No extra absent-timer reads.
        (void)sample(8,compensation);
    }
    if(!read(3,end)){if(snapshot)snapshot->error(3);return Result::ReadError;}
    if(!read(0x11,finalBus)){if(snapshot)snapshot->error(0x11);return Result::ReadError;}
    if(((bus^finalBus)&0x80)||cfg!=end||!held)return Result::Unexpected;
    if(usb)return Result::Usb;
    if(!(bus&0x80)&&!(status&4)&&!source&&!(status&0x18)) return Result::Battery;
    return Result::Unexpected;
}
}
