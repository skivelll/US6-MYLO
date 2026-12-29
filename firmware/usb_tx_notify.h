#pragma once
#include <cstdint>
namespace mylo::board {
struct UsbTxNotifyCounts {
    std::uint32_t entered, returned;
};
UsbTxNotifyCounts usb_tx_notify_counts();
}
