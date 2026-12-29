#pragma once
#include <cstdint>
namespace mylo {
inline bool focus_firmware_busy(std::uint8_t status) {
    return status<=0x0fu || (status>=0x80u && status<=0x8fu);
}
// A previous FOCUSED status cannot acknowledge a new single-focus command.
class FocusGate {
public:
    void start(std::uint64_t operation, std::uint32_t now) {operation_=operation;started_=now;busy_=false;}
    void reset() {operation_=0;busy_=false;}
    bool result(std::uint64_t operation,std::uint32_t now,bool focusing,bool focused) {
        if(!operation_||operation!=operation_)return false;
        if(focusing)busy_=true;
        return busy_&&focused&&std::uint32_t(now-started_)>=50;
    }
private:
    std::uint64_t operation_=0;
    std::uint32_t started_=0;
    bool busy_=false;
};
}
