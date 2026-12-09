#pragma once

namespace mylo::board {
// Scan only from WIFI_OFF. Never associates with a router or uses saved credentials.
// Call wifi_scan_tick() from loop() until wifi_scan_active() is false.
bool wifi_begin_scan();
void wifi_scan_tick();
bool wifi_scan_active();

// Creates the existing US6-MYLO network without depending on an SD card.
// Caller owns the password/QR payload and HTTP server. Password is not logged here.
bool wifi_start_access_point(const char* password);
void wifi_stop_access_point();
void wifi_log_status();
} // namespace mylo::board
