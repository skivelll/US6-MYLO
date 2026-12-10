#pragma once
#include "mylo/power.hpp"

namespace mylo {
class PowerRegisterBus {
public:
    virtual ~PowerRegisterBus()=default;
    virtual bool read(std::uint8_t reg,std::uint8_t& value)=0;
    virtual bool write(std::uint8_t reg,std::uint8_t value)=0;
};
// Unknown battery profile: inhibit charging before starting any ADC writes.
// This is a volatile software hold, not protection when the MCU is unpowered.
class PowerControl {
public:
    explicit PowerControl(PowerRegisterBus& bus):bus_(bus) {}
    void begin(std::uint32_t now);
    void tick(std::uint32_t now);
    PowerStatus status(std::uint32_t now) const;
    PowerRegisters registers(std::uint32_t now) const;
    bool hold_verified() const {return hold_verified_;}
    const char* error() const {return error_;}
private:
    PowerRegisterBus& bus_;
    PowerRegisters raw_{};
    bool hold_verified_=false,pending_=false,sampled_=false,attempted_=false;
    std::uint32_t last_poll_=0,started_=0,last_sample_=0,last_attempt_=0;
    const char* error_="not_started";
    bool read(std::uint8_t reg,std::uint8_t& value);
    bool update(std::uint8_t reg,std::uint8_t value);
    bool hold();
    void fail(const char* reason);
};
}
