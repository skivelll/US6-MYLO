#pragma once
#include <cstdint>

namespace mylo {
// Two short mechanical transients, mono at 16 kHz. Shared by SDL and I2S.
constexpr unsigned shutter_ms=68, shutter_frames=16*shutter_ms;
constexpr int shutter_peak(unsigned volume,bool muted) {
    return muted ? 0 : 4096*int(volume>100?100:volume)/100;
}
inline std::int16_t shutter_sample(unsigned n,int peak) {
    if(n>=shutter_frames)return 0;
    const bool second=n>=640;
    const int t=int(second?n-640:n);
    if(t>=448)return 0;
    const int ramp=t<12?t*36:447-t;
    // Short resonant impulse with deterministic noise and a quieter return.
    const unsigned phase=(t*(second?7:10))%128;
    const int ring=phase<64?int(phase)*4-128:380-int(phase)*4;
    const int noise=int(((n*2654435761u)^(n*n*747796405u))>>24)-128;
    return static_cast<std::int16_t>((ring+noise)*peak*ramp/(256*448*(second?2:1)));
}
}
