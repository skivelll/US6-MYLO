#if defined(MYLO_USB_CDC_TX_NOTIFY_BYPASS) && MYLO_USB_CDC_TX_NOTIFY_BYPASS
#include "usb_tx_notify.h"
#include <atomic>
namespace {
std::atomic<std::uint32_t> entered{0}, returned{0};
}
namespace mylo::board {
UsbTxNotifyCounts usb_tx_notify_counts() {
    return {entered.load(std::memory_order_relaxed), returned.load(std::memory_order_relaxed)};
}
}
extern "C" void __real_tud_cdc_tx_complete_cb(std::uint8_t);
extern "C" void __wrap_tud_cdc_tx_complete_cb(std::uint8_t itf) {
    if (itf != 0) {
        __real_tud_cdc_tx_complete_cb(itf);
        return;
    }
    entered.fetch_add(1, std::memory_order_relaxed);
    // Arduino 2.0.14 posts the unused CDC0 TX event with portMAX_DELAY.
    // TinyUSB itself still owns every IN completion, flush and ZLP.
    returned.fetch_add(1, std::memory_order_relaxed);
}
#endif
