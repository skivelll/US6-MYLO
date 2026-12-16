#pragma once
#include "mylo/settings.hpp"
#include "mylo/power.hpp"
#include <cstdint>
#include <string>
#include <vector>
namespace mylo {
struct UiPhoto { std::uint32_t id; std::string title; };
enum class StorageState { Unknown, Ready, Missing, Busy };
struct StorageInfo {
    StorageState state=StorageState::Unknown;
    std::uint64_t free_bytes=0,total_bytes=0;
};
struct UiFrame { std::vector<std::uint16_t> pixels; int width = 0; int height = 0; };
class UiBackend {
public:
    virtual ~UiBackend() = default;
    virtual Settings settings() = 0;
    virtual bool save_settings(const Settings&) = 0;
    virtual void capture() = 0;
    virtual bool focus_failed() { return false; }
    // Explicit capture state; UI never infers work from translated status text.
    virtual bool capture_busy() const { return false; }
    virtual void capture_unfocused() {}
    virtual StorageInfo storage_info() { return {}; }
    virtual bool has_shoot_date(std::uint32_t) { return false; }
    // Bounded page only. before=1000000 means newest; return IDs descending.
    virtual std::vector<UiPhoto> photos(std::uint32_t before = 1000000, std::size_t limit = 3) = 0;
    virtual UiFrame preview(std::uint32_t id, const Settings&) = 0;
    virtual UiFrame thumbnail(std::uint32_t id) { return preview(id, Settings{}); }
    virtual UiFrame preview_rotated(std::uint32_t id, const Settings& s, unsigned turns) {
        return turns ? UiFrame{} : preview(id,s);
    }
    virtual bool save_copy_rotated(std::uint32_t id, const Settings& s, unsigned turns) {
        return !turns && save_copy(id,s);
    }
    virtual bool save_copy(std::uint32_t id, const Settings&) = 0;
    virtual bool remove_photo(std::uint32_t id) = 0;
    virtual bool start_transfer(bool usb) = 0;
    virtual bool start_pc() {return false;}
    virtual void stop_transfer() = 0;
    virtual bool transfer_active() const { return false; }
    virtual std::string transfer_url() const { return {}; }
    virtual std::string wifi_qr_payload() const { return {}; }
    virtual bool wifi_join_qr_pending() { return settings().wifi_join_qr_pending; }
    virtual bool acknowledge_wifi_join_qr() { auto value=settings();value.wifi_join_qr_pending=false;return save_settings(value); }
    virtual bool change_wifi_password() { return false; }
    virtual std::string status() = 0;
    virtual bool set_datetime(const std::string&) = 0;
    virtual bool date_time_valid() = 0;
    virtual UiFrame live_frame() { return {}; }
    virtual PowerStatus power_status() { return {}; }
    virtual bool start_charge_test() { return false; }
    virtual bool stop_charge_test() { return false; }
    virtual bool pause_usb_charge() { return false; }
    virtual bool resume_usb_charge() { return false; }
};
}
