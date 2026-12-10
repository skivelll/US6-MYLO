#include "board_diagnostics.h"
#include "mylo/diagnostic_buffer.hpp"
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>

namespace mylo::board {
namespace {
DiagnosticBuffer buffer;
portMUX_TYPE buffer_mux=portMUX_INITIALIZER_UNLOCKED;
class LockedQueue {
public:
    std::size_t peek(std::uint8_t* bytes,std::size_t maximum) {
        portENTER_CRITICAL(&buffer_mux);
        const auto count=buffer.peek(bytes,maximum);
        portEXIT_CRITICAL(&buffer_mux);
        return count;
    }
    void consume(std::size_t count) {
        portENTER_CRITICAL(&buffer_mux);buffer.consume(count);portEXIT_CRITICAL(&buffer_mux);
    }
};
}
DiagnosticStream Diagnostics;
void DiagnosticStream::begin(unsigned long baud) {Serial.begin(baud);Serial.setTxTimeoutMs(0);}
int DiagnosticStream::available() {const int count=Serial.available();return count>0?count:0;}
int DiagnosticStream::read() {return Serial.read();}
std::size_t DiagnosticStream::write(std::uint8_t byte) {return write(&byte,1);}
std::size_t DiagnosticStream::write(const std::uint8_t* bytes,std::size_t count) {
    portENTER_CRITICAL(&buffer_mux);
    const auto written=buffer.append(bytes,count);
    portEXIT_CRITICAL(&buffer_mux);
    return written;
}
void DiagnosticStream::tick() {
    // Sole CDC TX owner. Do not replace availableForWrite with if(Serial): the
    // pinned core's bool flag requires RTS, unlike TinyUSB's DTR-only TX gate.
    LockedQueue queue;
    (void)pump_diagnostics(queue,Serial,256);
}
std::uint32_t DiagnosticStream::dropped() const {
    portENTER_CRITICAL(&buffer_mux);const auto count=buffer.dropped();portEXIT_CRITICAL(&buffer_mux);
    return count;
}
}
