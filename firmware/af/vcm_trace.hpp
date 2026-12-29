#pragma once
#if MYLO_DIAGNOSTICS
namespace mylo {
// SCCB_Read16 can return 0xff on address failure or a zero/partial byte
// on data-phase failure. This is API plausibility, not bus proof.
struct AfVcmTrace {
    bool attempted=false;
    int low=-1,high=-1;
    bool valid() const {return attempted&&low>=0&&low<0xff&&high>=0&&high<0xff;}
    const char* reason() const {
        if(!attempted)return "sensor_unavailable";
        if(low<0||low>255||high<0||high>255)return "api_error";
        if(low==0xff||high==0xff)return "ambiguous_ff";
        return "api_bytes_only";
    }
    // 3603[5:0]=D[9:4], 3602[7:4]=D[3:0]. Not measured lens position.
    int commanded_dac() const {return valid()?((high&0x3f)<<4)|(low>>4):-1;}
};
template<class Sensor> AfVcmTrace read_af_vcm(Sensor* sensor) {
    if(!sensor||!sensor->get_reg)return {};
    AfVcmTrace result;
    result.attempted=true;
    result.low=sensor->get_reg(sensor,0x3602,0xff);
    result.high=sensor->get_reg(sensor,0x3603,0xff);
    return result;
}
}
#endif
