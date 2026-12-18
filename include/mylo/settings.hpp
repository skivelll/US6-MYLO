#pragma once
#include "mylo/filters.hpp"
#include <cstdint>
#include <string>
namespace mylo {
struct Settings {
    FilterId filter = FilterId::Clean;
    std::uint8_t brightness = 80;
    std::uint8_t volume = 50;
    bool muted = false;
    bool date_stamp = false;
    std::uint8_t shakal = 0; // 0 off, 1 light, 2 strong, 3 legendary
    std::string wifi_password;
    bool wifi_join_qr_pending = false;
    std::uint8_t shutter_sound = 0;
    std::uint8_t charge_sound = 2;
};
Settings normalize_settings(Settings value);
std::string encode_settings(const Settings& value);
Settings decode_settings(const std::string& encoded);
}
