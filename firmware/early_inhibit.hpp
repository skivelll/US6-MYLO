#pragma once
#include <cstdint>
namespace mylo::early {
enum Result : unsigned { skipped, bus_error, id_error, config_error, write_error, verify_error, already_off, inhibited };
template<class Bus> Result inhibit(Bus& bus) {
    std::uint8_t id=0, config=0, actual=0;
    if (!bus.read(0x14,id) || (id & 0x38)!=0x08) return id_error;
    if (!bus.read(3,config) || (config & 0xa0)) return config_error;
    if (!(config & 0x10)) return already_off;
    const auto off=static_cast<std::uint8_t>(config & ~0x50);
    if (!bus.write(3,off)) return write_error;
    if (!bus.read(3,actual) || actual!=off) return verify_error;
    return inhibited;
}
}
