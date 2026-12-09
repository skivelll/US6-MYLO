#pragma once
#include "mylo/ui_backend.hpp"
#include <lvgl.h>
#include <cstdint>
#include <string>
#include <vector>
namespace mylo {
enum class UiScreen { Viewfinder, Gallery, Photo, Filters, Settings, Transfer, DeleteConfirm, Clock };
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
    Settings settings_{};
    UiScreen screen_ = UiScreen::Viewfinder;
    lv_obj_t* root_ = nullptr;
    lv_obj_t* status_ = nullptr;
    lv_obj_t* image_ = nullptr;
    lv_obj_t* small_loader_ = nullptr;
    lv_img_dsc_t image_descriptor_{};
    UiFrame frame_;
    std::vector<UiPhoto> photos_;
    std::uint32_t selected_ = 0, before_ = 1000000;
    int year_ = 2026, month_ = 1, day_ = 1;
    bool last_focus_failed_ = false;
    bool qr_network_ = false;
    std::uint32_t last_live_tick_ = 0;
    std::vector<std::pair<std::string, lv_obj_t*>> controls_;
    lv_obj_t* button(const char* id, const char* text, int x, int y, int width, lv_event_cb_t callback);
    void text(const char* value, int x, int y, int width);
    void frame(UiFrame image, int y, int height);
    void save_settings();
    static void event(lv_event_t* event);
    void action(const std::string& id);
};
}
