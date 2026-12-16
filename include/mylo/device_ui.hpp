#pragma once
#include "mylo/ui_backend.hpp"
#include <lvgl.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>
namespace mylo {
enum class UiScreen { Viewfinder, Gallery, Photo, Filters, Settings, Transfer, DirectCard, DeleteConfirm, Clock, Power, Charge, UndatedCopy };
class DeviceUi {
public:
    explicit DeviceUi(UiBackend& backend) : backend_(backend) {}
    ~DeviceUi();
    void create();
    void show(UiScreen screen);
    void show_transfer();
    void shutter();
    void refresh();
    UiScreen screen() const { return screen_; }
    // Stable semantic IDs for deterministic input tests; LVGL pointer used only by tests.
    lv_obj_t* control(const char* id) const;
private:
    UiBackend& backend_;
    Settings settings_{}, gallery_edit_{};
    FilterId previous_filter_=FilterId::Clean;
    UiScreen screen_ = UiScreen::Viewfinder;
    lv_obj_t* root_ = nullptr;
    lv_obj_t* status_ = nullptr;
    lv_obj_t* image_ = nullptr;
    bool capture_visible_ = false;
    lv_obj_t* power_header_ = nullptr;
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
    bool charge_press_valid_ = false, charge_press_stop_ = false;
    bool charge_press_auto_ = false, charge_declined_auto_ = false;
    UsbChargeState charge_press_state_ = UsbChargeState::Off, charge_declined_state_ = UsbChargeState::Off;
    lv_img_dsc_t image_descriptor_{};
    UiFrame frame_;
    std::vector<UiPhoto> photos_;
    std::uint32_t selected_ = 0, before_ = 1000000;
    static constexpr std::size_t page_size=6;
    std::array<UiFrame,page_size> tiles_{};
    std::array<lv_img_dsc_t,page_size> descriptors_{};
    std::vector<std::uint32_t> newer_pages_;
    bool has_older_=false, fullscreen_=false;
    unsigned turns_=0;
    std::size_t tile_cursor_=0;
    lv_point_t touch_start_{};
    void read_page();
    void build_grid();
    void load_tile();
    void swipe(bool older);
    void build_photo();
    static void photo_pointer(lv_event_t*);
    int year_ = 2026, month_ = 1, day_ = 1;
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
    void action(const std::string& id);
};
}
