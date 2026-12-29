#pragma once
#include "mylo/ui_backend.hpp"
#include "mylo/ui_screen.hpp"
#include <lvgl.h>
#include <array>
#include <memory>
#include <cstdint>
#include <string>
#include <vector>
namespace mylo {
class DeviceUi {
public:
    explicit DeviceUi(UiBackend& backend) : backend_(backend) {}
    ~DeviceUi();
    void create();
    void show(UiScreen screen);
    void show_transfer();
    void shutter();
    void cancel_timer();
    void show_shutdown_refusal();
    void refresh();
    void gallery_tick(bool allowed=true);
    UiScreen screen() const { return screen_; }
    // Stable semantic IDs for deterministic input tests; LVGL pointer used only by tests.
    lv_obj_t* control(const char* id) const;
private:
    UiBackend& backend_;
    Settings settings_{};
    UiScreen screen_ = UiScreen::Viewfinder;
    lv_obj_t* root_ = nullptr;
    lv_obj_t* status_ = nullptr;
    lv_obj_t* image_ = nullptr;
    bool capture_visible_ = false;
    lv_obj_t* power_header_ = nullptr;
    lv_obj_t* power_usb_badge_ = nullptr;
    lv_obj_t* power_source_ = nullptr;
    lv_obj_t* power_bat_ = nullptr;
    lv_obj_t* power_usb_ = nullptr;
    lv_obj_t* power_charge_ = nullptr;
    lv_obj_t* power_note_ = nullptr;
    lv_obj_t* charge_source_ = nullptr;
    lv_obj_t* charge_title_ = nullptr;
    lv_obj_t* charge_bat_ = nullptr;
    lv_obj_t* charge_current_ = nullptr;
    lv_obj_t* charge_phase_ = nullptr;
    lv_obj_t* charge_time_ = nullptr;
    lv_obj_t* charge_note_ = nullptr;
    bool charge_action_declined_ = false;
    ChargeTestResult charge_declined_result_ = ChargeTestResult::None;
    lv_point_t shutdown_press_origin_{};
    bool shutdown_press_armed_=false;
    std::uint32_t shutdown_notice_tick_=0;
    bool charge_press_valid_ = false, charge_press_stop_ = false;
    bool charge_press_auto_ = false, charge_declined_auto_ = false;
    UsbChargeState charge_press_state_ = UsbChargeState::Off, charge_declined_state_ = UsbChargeState::Off;
    lv_img_dsc_t image_descriptor_{};
    UiFrame frame_;
    std::vector<UiPhoto> photos_;
    std::uint32_t selected_ = 0, before_ = 1000000;
    static constexpr std::size_t page_size=6;
    std::array<std::unique_ptr<std::uint16_t[]>,page_size> tiles_{};
    std::uint64_t grid_revision_=0;
    std::uint32_t quiet_=0;
    std::array<lv_img_dsc_t,page_size> descriptors_{};
    std::vector<std::uint32_t> newer_pages_;
    bool has_older_=false, fullscreen_=false;
    std::size_t tile_cursor_=0;
    lv_point_t touch_start_{};
    void read_page();
    void build_grid();
    bool load_tile(std::size_t,bool);
    void swipe(bool older);
    void build_photo(UiFrame rendered);
    void show(UiScreen screen,UiFrame rendered);
    static void photo_pointer(lv_event_t*);
    unsigned delay_seconds_=0;
    std::uint32_t countdown_start_=0;
    std::uint32_t static_repaint_tick_=0;
    bool static_repaint_pending_=false;
    bool counting_=false, viewing_edit_=false;
    bool last_focus_failed_ = false;
    bool qr_network_ = false;
    bool wifi_qr_heading_ = false;
    std::uint32_t last_live_tick_ = 0;
    bool panel_open_ = false;
    std::uint32_t panel_tick_ = 0, notice_tick_ = 0;
    std::string last_notice_;
    void set_panel(bool open);
    void build_viewfinder();
    std::vector<std::pair<std::string, lv_obj_t*>> controls_;
    lv_obj_t* button(const char* id, const char* text, int x, int y, int width, lv_event_cb_t callback);
    void text(const char* value, int x, int y, int width);
    void frame(UiFrame image, int y, int height);
    void save_settings();
    void refresh_power();
    void refresh_storage();
    void refresh_charge();
    static void event(lv_event_t* event);
    static void charge_pointer_event(lv_event_t* event);
    static void shutdown_pointer_event(lv_event_t* event);
    void build_firmware_version();
    void action(const std::string& id);
};
}
