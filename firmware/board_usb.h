#pragma once
#include "mylo/power.hpp"
namespace mylo::board {
void usb_link_tick(const PowerStatus& power);
bool usb_link_attached();
void usb_link_log_status();
}
