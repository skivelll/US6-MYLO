#include "board_diagnostics.h"
#include "mylo/diagnostic_buffer.hpp"
#include <tusb.h>
#include <USB.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>

namespace mylo::board {
namespace {
DiagnosticBuffer buffer;
// Event task writes only an epoch. The main/UI task owns all FIFO access.
std::atomic<std::uint32_t> cdc_epoch{0};
void line_state(void*,esp_event_base_t,int32_t,void* data) {
    if(data&&!static_cast<arduino_usb_cdc_event_data_t*>(data)->line_state.dtr)
        cdc_epoch.fetch_add(1,std::memory_order_relaxed);
}
void unmounted(void*,esp_event_base_t,int32_t,void*) {
    cdc_epoch.fetch_add(1,std::memory_order_relaxed);
}
portMUX_TYPE buffer_mux=portMUX_INITIALIZER_UNLOCKED;
// Only the main/UI task uses this wait state. Do not delay later console
// commands forever if the host cannot drain the old diagnostic queue.
constexpr std::uint32_t status_defer_ms=15000;
bool status_waiting=false;
std::uint32_t status_started=0,status_epoch=0;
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
        return tud_cdc_write(bytes,size);
    }
};
}
DiagnosticStream Diagnostics;
void DiagnosticStream::begin(unsigned long baud) {
    Serial.onEvent(ARDUINO_USB_CDC_LINE_STATE_EVENT,line_state);
    USB.onEvent(ARDUINO_USB_STOPPED_EVENT,unmounted);
    Serial.setRxBufferSize(2048);Serial.begin(baud);Serial.setTxTimeoutMs(0);
}
std::uint32_t DiagnosticStream::connection_epoch() const {return cdc_epoch.load(std::memory_order_relaxed);}
int DiagnosticStream::available() {if(!tud_cdc_connected())return 0;const int count=Serial.available();return count>0?count:0;}
bool DiagnosticStream::command_ready() {
    if(!available()){status_waiting=false;return false;}
    if(Serial.peek()!='i'){status_waiting=false;return true;}
    const auto epoch=connection_epoch();
    const auto now=std::uint32_t(millis());
    if(!status_waiting||status_epoch!=epoch){status_waiting=true;status_epoch=epoch;status_started=now;}
    portENTER_CRITICAL(&buffer_mux);
    const bool empty=buffer.size()==0;
    portEXIT_CRITICAL(&buffer_mux);
    if(empty){status_waiting=false;return true;}
    if(std::uint32_t(now-status_started)>=status_defer_ms){
        // Cancel only this read-only status request. Never hide real drops,
        // consume a following byte, or reinterpret PC-mode input.
        if(tud_cdc_connected()&&connection_epoch()==status_epoch&&Serial.peek()=='i') {
            Serial.read();
            static constexpr char note[]="DIAG_STATUS_DEFER_TIMEOUT\n";
            write(reinterpret_cast<const std::uint8_t*>(note),sizeof(note)-1);
        }
        status_waiting=false;
    }
    return false;
}
int DiagnosticStream::read() {return Serial.read();}
std::size_t DiagnosticStream::write(std::uint8_t byte) {return write(&byte,1);}
std::size_t DiagnosticStream::write(const std::uint8_t* bytes,std::size_t count) {
    portENTER_CRITICAL(&buffer_mux);
    const auto written=buffer.append(bytes,count);
    portEXIT_CRITICAL(&buffer_mux);
    return written;
}
void DiagnosticStream::tick() {
    if(!tud_cdc_connected())return;
    LockedQueue queue;
    ConsoleSink sink;
    (void)pump_diagnostics(queue,sink,256);
    // Retry scheduling even if a full FIFO accepted no new bytes this tick.
    if(tud_cdc_connected())tud_cdc_write_flush();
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
