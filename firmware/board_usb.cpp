#include "board_usb.h"
#include "board_diagnostics.h"
#include "mylo/usb_link.hpp"
#include <Arduino.h>
#include <tusb.h>

namespace mylo::board {
namespace {
UsbLinkPolicy policy;
std::uint32_t detach_requests=0,attach_requests=0;
}
void usb_link_tick(const PowerStatus& power) {
    const bool known=power.available && power.source!=PowerSource::Unknown;
    const auto action=policy.tick(millis(),known,power.source==PowerSource::Usb,tud_mounted());
    // No ESP.restart, USB teardown, or logging from USB callbacks. The main
    // loop and charger hold continue while only the USB pull-up is changed.
    if(action==UsbLinkAction::Detach) {tud_disconnect();++detach_requests;}
    else if(action==UsbLinkAction::Attach) {tud_connect();++attach_requests;}
}
bool usb_link_attached() {return policy.attached();}
void usb_link_log_status() {
    Diagnostics.printf("USB_LINK mounted=%d suspended=%d detach_requests=%lu attach_requests=%lu log_dropped_bytes=%lu\n",
        tud_mounted(),tud_suspended(),static_cast<unsigned long>(detach_requests),static_cast<unsigned long>(attach_requests),static_cast<unsigned long>(Diagnostics.dropped()));
}
}
