#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace mylo::wake_trace {
// Diagnostic only: this storage never participates in power/wake decisions.
// No dynamic initialization: RTC_NOINIT storage can survive sleep/reset.
enum Field : unsigned {
    Schema, Serial, Reset, Wake, RawWake, Ext1, Seq, RetainedState,
    RetainedTag, RetainedRevision, RetainedFlags, RetainedIr, RetainedCheck,
    BootPad, PhotoPad, PadHold, RtcPower, Samples, WireFlags, ReadCount,
    StartUs, WireUs, ProbeUs, PowerUs, EnterUs, EnterSeq, Display, DisplayUs,
    Touch, Arm, Exit, ReadBase, Check = ReadBase+11, Words
};
enum class Path : unsigned { NotTimer=1, BadRetained, Button, ReadFailed,
                             Unexpected, UsbDark, ArmFailed, Resleep, SleepReturned };
enum DisplayPath : unsigned {
    None, SetupVisible, SetupDark, Boot, Photo, TouchPolicy, IdleInput,
    PowerError, SourceUnverified, BatterySleepRejected, IdleSleepRejected,
    BatteryWarning, IdlePolicy, Other
};
using Event=std::array<std::uint32_t,Words>;
using Ring=std::array<Event,11>;
inline constexpr std::uint32_t schema=0x52395732u;
inline constexpr std::uint32_t no_time=0xffffffffu;
inline std::uint32_t checksum(const Event& e) {
    std::uint32_t value=2166136261u;
    for(unsigned i=0;i<Check;++i) value=(value^e[i])*16777619u;
    return value?value:1;
}
inline bool valid(const Event& e) {
    return e[Schema]==schema && e[Serial] && e[ReadCount]<=11 && e[Check]==checksum(e);
}
inline bool newer(std::uint32_t a,std::uint32_t b) {
    const auto distance=a-b;
    return distance && distance<0x80000000u;
}
inline std::size_t latest(const Ring& r) {
    std::size_t best=r.size();
    for(std::size_t i=0;i<r.size();++i)
        if(valid(r[i]) && (best==r.size()||newer(r[i][Serial],r[best][Serial])))best=i;
    return best;
}
inline std::size_t append_slot(const Ring& r,Event& e) {
    const auto previous=latest(r);
    const auto next=previous==r.size()?1u:r[previous][Serial]+1u;
    e[Schema]=schema;e[Serial]=next?next:1u;
    return previous==r.size()?0u:(previous+1)%r.size();
}
inline void store(Ring& r,std::size_t slot,const Event& e) {
    // Invalidate only the current slot, then seal last; an interrupted write
    // must not destroy previous entries or appear as valid evidence.
    auto* out=static_cast<volatile std::uint32_t*>(r[slot].data());
    out[Check]=0;
    for(unsigned i=0;i<Check;++i)out[i]=e[i];
    out[Check]=checksum(e);
}
inline void observe_read(Event& e,unsigned reg,unsigned tx,unsigned count,unsigned value) {
    if(e[ReadCount]<11) {
        e[ReadBase+e[ReadCount]]=reg|(tx<<8)|(count<<16)|(value<<24);
        ++e[ReadCount];
    }
}
}
