#include "board_diagnostics.h"
#include "mylo/diagnostic_buffer.hpp"
#include <tusb.h>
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
// USBCDC::write loops until all bytes fit. Let the next tick retry instead.
struct ConsoleSink {
    size_t availableForWrite() const {return tud_cdc_connected()?tud_cdc_write_available():0;}
    size_t write(const uint8_t* bytes,size_t size) {
        const auto n=tud_cdc_write(bytes,size);
        if(n)tud_cdc_write_flush();
        return n;
    }
};
}
DiagnosticStream Diagnostics;
void DiagnosticStream::begin(unsigned long baud) {Serial.setRxBufferSize(2048);Serial.begin(baud);Serial.setTxTimeoutMs(0);}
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
    LockedQueue queue;
    ConsoleSink sink;
    (void)pump_diagnostics(queue,sink,256);
}
std::uint32_t DiagnosticStream::dropped() const {
    portENTER_CRITICAL(&buffer_mux);const auto count=buffer.dropped();portEXIT_CRITICAL(&buffer_mux);
    return count;
}
std::size_t DiagnosticStream::availableForWrite() const {
    if(!tud_cdc_connected())return 0;
    portENTER_CRITICAL(&buffer_mux);
    const auto space=DiagnosticBuffer::capacity-buffer.size();
    portEXIT_CRITICAL(&buffer_mux);
    return space;
}
}
