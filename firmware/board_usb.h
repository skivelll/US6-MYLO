#pragma once
#include "mylo/power.hpp"
namespace mylo::board {
// Counters mean accepted into CDC FIFO or payload therein, never host ACK.
struct UsbProgress {
    bool pc_mode=false,active=false;
    std::uint32_t queued_bytes=0,photo_bytes=0,photo_size=0,last_tx_ms=0;
};
void usb_link_tick(const PowerStatus& power,const UsbProgress& progress={});
bool usb_link_attached();
// nullptr only when the original PC work hold is still verified and a
// powered, mounted link is present. Unknown power may serve diagnostics,
// not start or continue a PC transaction.
const char* usb_pc_block_reason(const PowerStatus& power);
void usb_link_note_abort(const char* reason,const UsbProgress& progress);
void usb_link_log_status();
}
