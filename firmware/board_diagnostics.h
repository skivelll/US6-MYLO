#pragma once
#include <Arduino.h>
#include <cstdint>

namespace mylo::board {
class DiagnosticStream final:public Print {
public:
    using Print::write;
    void begin(unsigned long baud);
    int available();
    int read();
    std::size_t write(std::uint8_t byte) override;
    std::size_t write(const std::uint8_t* bytes,std::size_t count) override;
    void tick();
    std::uint32_t dropped() const;
    std::size_t availableForWrite() const;
};
extern DiagnosticStream Diagnostics;
}
