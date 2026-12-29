#include "mylo/device_ui.hpp"
#include "mylo/lcd_trace.hpp"
#include "mylo/power_control.hpp"
#include "mylo_loader.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#ifdef ESP_PLATFORM
#include <esp_ota_ops.h>
#endif

extern "C" { LV_FONT_DECLARE(mylo_font); }
namespace mylo {
namespace {
constexpr std::uint32_t paper = 0xF8EDF2;
constexpr std::uint32_t powder = 0xE8C2D3;
constexpr std::uint32_t ink = 0x251D26;
constexpr std::uint32_t berry = 0xA52C60;
const char* usb_charge_label(UsbChargeState state) {
    switch(state) {
        case UsbChargeState::Waiting:return "Ожидает USB";
        case UsbChargeState::Preparing:return "Проверка питания";
        case UsbChargeState::Charging:return "Заряжается";
        case UsbChargeState::Complete:return "Завершён до 4.096 В";
        case UsbChargeState::Paused:return "Заряд на паузе";
        case UsbChargeState::Fault:return "Ошибка зарядки";
        case UsbChargeState::TimedOut:return "Истекло время заряда";
        case UsbChargeState::RechargeHold:return "Заряд заблокирован";
        default:return "Заряд выключен";
    }
}
bool usb_charge_pause_action(UsbChargeState state) {
    return state==UsbChargeState::Charging||state==UsbChargeState::Preparing;
}
bool normal_charge_ui(const PowerStatus& power) {
    return power.automatic_charge_enabled&&!power.charge_test_active;
}
bool charge_ui_locked(const PowerStatus& p) {
    return p.diagnostic_observer||(p.managed_charge&&!p.automatic_charge_enabled);
}
// Low at the battery terminals is independent of whether USB is absent.
bool show_low_battery_warning(const PowerStatus& p) {
    using B=ChargeBlockReason;
    return p.available&&p.adc_valid&&p.voltage_is_battery&&p.battery_voltage_valid&&
        p.source==PowerSource::Battery&&p.battery_warning==BatteryWarning::Low&&
        !p.control_error&&p.charge!=ChargeState::Fault&&!(p.faults_valid&&p.fault_current)&&
        p.usb_charge_state!=UsbChargeState::Fault&&p.usb_charge_state!=UsbChargeState::TimedOut&&
        p.charge_block!=B::HoldUnverified&&p.charge_block!=B::ControllerFault&&
        p.charge_block!=B::FaultLock&&p.charge_block!=B::Timeout;
}
const char* charge_block_note(ChargeBlockReason reason) {
    using B=ChargeBlockReason;
    switch(reason) {
        case B::HoldUnverified:return "Остановка не подтверждена.\nОтключите USB.";
        case B::ControllerFault:case B::FaultLock:return "Аварийная блокировка.\nАвтоповтора нет.";
        case B::Storage:case B::UnconfirmedCycle:return "Состояние заряда не подтверждено.\nНовый цикл запрещён.";
        case B::MissingAdc:return "Нет свежих данных.\nЗаряд не разрешён.";
        case B::Thermal:return "Контроллер ограничил заряд\nпо температуре.";
        case B::NoUsb:return "USB не обнаружен.\nЗаряд не разрешён.";
        case B::Prerequisites:return "Условия питания не подтверждены.\nЗаряд не разрешён.";
        case B::ProfileUnverified:case B::PackUnverified:case B::CommissioningMissing:
            return "Автозаряд заблокирован.\nНужна проверка АКБ.";
        case B::FullHold:return "Заряд завершён.\nЖдём допустимого уровня.";
        case B::WorkPause:return "Пауза на время работы камеры.";
        case B::Paused:return "Заряд остановлен вручную.";
        case B::Timeout:return "Время заряда истекло.\nАвтоповтора нет.";
        default:return "Заряд не разрешён.";
    }
}

void guard_finder_press(lv_obj_t* obj) {
    lv_obj_add_flag(obj,LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(obj,[](lv_event_t* e){
        auto* input=lv_indev_get_act();
        if(!input)return;
        lv_point_t point{};
        lv_indev_get_point(input,&point);
        lv_area_t bounds{};
        lv_obj_get_coords(lv_event_get_target(e),&bounds);
        if(point.x<bounds.x1||point.x>bounds.x2||point.y<bounds.y1||point.y>bounds.y2)
            lv_indev_wait_release(input);
    },LV_EVENT_PRESSING,nullptr);
}

const char* sound_status(const Settings& s) {
    return s.muted||!s.volume?"Звук: выкл":"Звук: вкл";
}

bool primary_action(const char* id) {
    const char* actions[] = {"filter_done", "timer", "wifi", "transfer", "confirm_delete", "charge_toggle"};
    for(const auto* action : actions) if(std::strcmp(id, action) == 0) return true;
    return false;
}

// Synchronous operations get an immediate, truthful waiting state. The backend
// must yield to LVGL before an animation can advance; this helper adds no delay.
class BusyOverlay {
public:
    BusyOverlay(lv_obj_t* parent,const char* operation) {
        object_=lv_obj_create(parent); lv_obj_remove_style_all(object_);
        lv_obj_set_pos(object_,0,0); lv_obj_set_size(object_,240,240);
        lv_obj_clear_flag(object_,LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_color(object_,lv_color_hex(paper),0);
        lv_obj_set_style_bg_opa(object_,LV_OPA_COVER,0);
        lv_obj_set_style_text_color(object_,lv_color_hex(ink),0);
        auto* loader=create_loader(object_,true);
        lv_obj_align(loader,LV_ALIGN_CENTER,0,-16);
        auto* message=lv_label_create(object_); lv_label_set_text(message,operation);
        lv_label_set_long_mode(message,LV_LABEL_LONG_WRAP);
        lv_obj_set_size(message,230,40); lv_obj_set_pos(message,5,190);
        lv_obj_set_style_text_align(message,LV_TEXT_ALIGN_CENTER,0);
        lv_refr_now(nullptr);
    }
    ~BusyOverlay() { lv_obj_del(object_); }
    BusyOverlay(const BusyOverlay&)=delete;
    BusyOverlay& operator=(const BusyOverlay&)=delete;
private:
    lv_obj_t* object_=nullptr;
};

lv_obj_t* bounded_message(lv_obj_t* parent,const char* value,int y,int height) {
    auto* label=lv_label_create(parent); lv_label_set_long_mode(label,LV_LABEL_LONG_DOT); lv_obj_set_size(label,230,height); lv_obj_set_pos(label,5,y); lv_obj_update_layout(label); lv_label_set_text(label,value); lv_obj_set_style_bg_color(label,lv_obj_get_style_bg_color(parent,LV_PART_MAIN),0); lv_obj_set_style_bg_opa(label,LV_OPA_COVER,0); return label;
}
}
DeviceUi::~DeviceUi() { backend_.cancel_tile(); for(auto& d:descriptors_)lv_img_cache_invalidate_src(&d); lv_img_cache_invalidate_src(&image_descriptor_); if(root_) lv_obj_del(root_); }
void DeviceUi::create() { settings_=normalize_settings(backend_.settings()); root_=lv_obj_create(nullptr); lv_obj_set_size(root_,240,240); lv_obj_clear_flag(root_,LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scrollbar_mode(root_,LV_SCROLLBAR_MODE_OFF); lv_obj_set_style_pad_all(root_,0,0); lv_obj_set_style_border_width(root_,0,0); lv_obj_set_style_bg_color(root_,lv_color_hex(paper),0); lv_obj_set_style_text_color(root_,lv_color_hex(ink),0); lv_obj_set_style_text_font(root_,&mylo_font,0); lv_scr_load(root_); show(UiScreen::Viewfinder); }
void DeviceUi::text(const char* value,int x,int y,int width) { auto* label=lv_label_create(root_); lv_label_set_text(label,value); lv_obj_set_pos(label,x,y); lv_obj_set_width(label,width); }
lv_obj_t* DeviceUi::button(const char* id,const char* value,int x,int y,int width,lv_event_cb_t callback) {
    const bool primary=primary_action(id);
    auto* b=lv_btn_create(root_);
    if(screen_==UiScreen::Viewfinder || screen_==UiScreen::Filters || screen_==UiScreen::Gallery || screen_==UiScreen::Photo ||
       screen_==UiScreen::Transfer || screen_==UiScreen::Settings)guard_finder_press(b);
    // Explicit states keep the pink identity independent of LVGL's default theme.
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b,x,y); lv_obj_set_size(b,width,42);
    lv_obj_set_style_radius(b,7,0);
    lv_obj_set_style_pad_all(b,0,0);
    lv_obj_set_style_bg_opa(b,LV_OPA_COVER,0);
    lv_obj_set_style_bg_color(b,lv_color_hex(primary?berry:powder),0);
    lv_obj_set_style_text_color(b,lv_color_hex(primary?0xFFFFFF:ink),0);
    lv_obj_set_style_border_width(b,1,0);
    lv_obj_set_style_border_color(b,lv_color_hex(primary?berry:0xBF92A7),0);
    lv_obj_set_style_shadow_width(b,0,0);
    lv_obj_set_style_outline_width(b,0,0);
    lv_obj_set_style_bg_color(b,lv_color_hex(primary?0x7D1D46:0xD6A6BD),LV_STATE_PRESSED);
    lv_obj_set_style_border_color(b,lv_color_hex(berry),LV_STATE_PRESSED);
    lv_obj_set_style_outline_width(b,2,LV_STATE_FOCUS_KEY);
    lv_obj_set_style_outline_pad(b,1,LV_STATE_FOCUS_KEY);
    lv_obj_set_style_outline_color(b,lv_color_hex(screen_==UiScreen::Viewfinder?paper:berry),LV_STATE_FOCUS_KEY);
    lv_obj_set_style_bg_color(b,lv_color_hex(0xE7DDE2),LV_STATE_DISABLED);
    lv_obj_set_style_text_color(b,lv_color_hex(0x796572),LV_STATE_DISABLED);
    lv_obj_set_style_border_color(b,lv_color_hex(0xC7B8C0),LV_STATE_DISABLED);
    // Commit the pressed style before the next camera/SD operation can block.
    lv_obj_add_event_cb(b,[](lv_event_t*) {lv_refr_now(nullptr);},LV_EVENT_PRESSED,nullptr);
    if(callback)lv_obj_add_event_cb(b,callback,LV_EVENT_CLICKED,this);
    auto* l=lv_label_create(b); lv_label_set_text(l,value);
    lv_obj_set_width(l,width-6); lv_label_set_long_mode(l,LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_center(l); controls_.push_back({id,b}); return b;
}
lv_obj_t* DeviceUi::control(const char* id) const { for(const auto& item:controls_) if(item.first==id) return item.second; return nullptr; }
void DeviceUi::event(lv_event_t* event) {
    HW_LCD(lcdtrace::Click traceClick;)
    auto* self=static_cast<DeviceUi*>(lv_event_get_user_data(event));
    std::string id;
    for(const auto& item:self->controls_) if(item.second==lv_event_get_target(event)) id=item.first;
    if(!id.empty()) self->action(id);
}
void DeviceUi::shutdown_pointer_event(lv_event_t* event) {
    auto* self=static_cast<DeviceUi*>(lv_event_get_user_data(event));
    const auto code=lv_event_get_code(event);
    if(code==LV_EVENT_PRESS_LOST||code==LV_EVENT_LONG_PRESSED){
        self->shutdown_press_armed_=false;
        return;
    }
    if(code!=LV_EVENT_PRESSED&&code!=LV_EVENT_PRESSING&&code!=LV_EVENT_SHORT_CLICKED)return;
    auto* input=lv_indev_get_act();
    if(!input||lv_indev_get_type(input)!=LV_INDEV_TYPE_POINTER||self->screen_!=UiScreen::Settings){
        self->shutdown_press_armed_=false;
        return;
    }
    lv_point_t point{};
    lv_indev_get_point(input,&point);
    lv_area_t bounds{};
    lv_obj_get_coords(lv_event_get_target(event),&bounds);
    const bool inside=point.x>=bounds.x1&&point.x<=bounds.x2&&point.y>=bounds.y1&&point.y<=bounds.y2;
    if(code==LV_EVENT_PRESSED){
        self->shutdown_press_origin_=point;
        self->shutdown_press_armed_=inside;
        return;
    }
    const int dx=point.x-self->shutdown_press_origin_.x,dy=point.y-self->shutdown_press_origin_.y;
    if(!inside||dx*dx+dy*dy>12*12)self->shutdown_press_armed_=false;
    if(code==LV_EVENT_SHORT_CLICKED){
        if(self->shutdown_press_armed_)self->backend_.request_shutdown();
        self->shutdown_press_armed_=false;
    }
}
void DeviceUi::charge_pointer_event(lv_event_t* event) {
    auto* self=static_cast<DeviceUi*>(lv_event_get_user_data(event));
    if(lv_event_get_code(event)==LV_EVENT_PRESSED) {
        const auto power=self->backend_.power_status();
        self->charge_press_auto_=normal_charge_ui(power);
        self->charge_press_state_=power.usb_charge_state;
        self->charge_press_stop_=normal_charge_ui(power)?usb_charge_pause_action(power.usb_charge_state):power.charge_test_active;
        self->charge_press_valid_=true;
    } else self->charge_press_valid_=false;
}
void DeviceUi::save_settings() { if(!backend_.save_settings(settings_)) { settings_=normalize_settings(backend_.settings()); show(UiScreen::Settings); lv_label_set_text(lv_obj_get_child(root_,0),"Не удалось сохранить"); } }
void DeviceUi::frame(UiFrame image,int y,int height) { if(image.width<=0||image.height<=0||image.width>640||image.height>640||image.pixels.size()!=std::size_t(image.width*image.height)) { if(screen_!=UiScreen::Viewfinder) bounded_message(root_,backend_.status().c_str(),y,std::min(height,32)); return; } if(image_) { lv_obj_del(image_); image_=nullptr; } lv_img_cache_invalidate_src(&image_descriptor_); frame_=std::move(image); image_descriptor_={}; image_descriptor_.header.cf=LV_IMG_CF_TRUE_COLOR; image_descriptor_.header.w=frame_.width; image_descriptor_.header.h=frame_.height; image_descriptor_.data_size=frame_.pixels.size()*2; image_descriptor_.data=reinterpret_cast<const uint8_t*>(frame_.pixels.data()); image_=lv_img_create(root_); lv_img_set_src(image_,&image_descriptor_);
    const int available=screen_==UiScreen::Filters?112:(screen_==UiScreen::Viewfinder||fullscreen_?240:230);
    const int zoom=std::min(available*256/frame_.width,height*256/frame_.height);
    lv_img_set_zoom(image_,static_cast<uint16_t>(zoom));
    lv_img_set_pivot(image_,0,0);
    lv_obj_set_pos(image_,(240-frame_.width*zoom/256)/2,y+(height-frame_.height*zoom/256)/2);
}
void DeviceUi::set_panel(bool open) {
    panel_open_=open;
    panel_tick_=lv_tick_get();
    for(const auto* name:{"gallery","filters","settings","quick_sound","preset"}) {
        auto* obj=control(name);
        if(open)lv_obj_clear_flag(obj,LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(obj,LV_OBJ_FLAG_HIDDEN);
    }
}

void DeviceUi::build_viewfinder() {
    last_notice_.clear();
    last_focus_failed_=backend_.focus_failed();
    // Draw the waiting state before acquiring the first frame, never on live refresh.
    UiFrame initial;
    { BusyOverlay waiting(root_,"Открываем камеру"); initial=backend_.preview(0,settings_); }
    frame(std::move(initial),0,240);
    last_live_tick_=lv_tick_get();
    // Only a completed tap on the transparent background reveals the controls.
    auto* pad=lv_obj_create(root_);
    lv_obj_remove_style_all(pad);
    lv_obj_set_size(pad,240,240);
    lv_obj_clear_flag(pad,LV_OBJ_FLAG_SCROLLABLE);
    guard_finder_press(pad);
    lv_obj_add_event_cb(pad,event,LV_EVENT_CLICKED,this);
    controls_.push_back({"finder",pad});

    auto chip=[&](const char* id,const char* value,int x,int y,int width) {
        auto* label=lv_label_create(root_);
        lv_label_set_text(label,value);
        lv_obj_set_pos(label,x,y);
        lv_obj_set_width(label,width);
        lv_obj_set_style_bg_color(label,lv_color_hex(ink),0);
        lv_obj_set_style_bg_opa(label,LV_OPA_80,0);
        lv_obj_set_style_radius(label,6,0);
        lv_obj_set_style_pad_ver(label,5,0);
        lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);
        lv_label_set_long_mode(label,LV_LABEL_LONG_CLIP);
        controls_.push_back({id,label});
        return label;
    };
    power_header_=chip("power_header","--%",5,5,160);
    power_usb_badge_=chip("power_usb_badge","USB",170,5,42);
    lv_obj_add_flag(power_usb_badge_,LV_OBJ_FLAG_HIDDEN);
    auto* timer=chip("delay","",61,40,118);
    lv_obj_add_flag(timer,LV_OBJ_FLAG_HIDDEN);
    auto* no_sd=chip("no_sd","SD!",1,36,28);
    lv_obj_set_style_text_color(no_sd,lv_color_hex(0xFFB84D),0);
    chip("preset",filter_name(settings_.filter),4,155,122);
    button("quick_sound",sound_status(settings_),131,146,105,event);
    button("gallery","Фото",4,194,74,event);
    button("filters","Фильтр",83,194,74,event);
    button("settings","Меню",162,194,74,event);
    if(last_focus_failed_)button("unfocused","Без фокуса",4,146,122,event);
    status_=bounded_message(root_,"",110,32);
    lv_obj_set_style_text_align(status_,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_set_style_bg_opa(status_,LV_OPA_80,0);
    lv_obj_set_style_radius(status_,6,0);
    controls_.push_back({"status",status_});
    set_panel(false);
    refresh();
}
void DeviceUi::refresh_storage() {
    auto* label=control("sd_label");
    auto* bar=control("sd_free");
    if(!label||!bar)return;
    const auto info=screen_==UiScreen::Gallery?backend_.gallery_space():backend_.storage_info();
    char value[128];
    if(info.state!=StorageState::Ready||!info.total_bytes||info.free_bytes>info.total_bytes){
        lv_obj_add_flag(bar,LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(label,info.state==StorageState::Missing?"\u041d\u0435\u0442 \u043a\u0430\u0440\u0442\u044b SD":info.state==StorageState::Busy?"\u041a\u0430\u0440\u0442\u0430 SD \u0437\u0430\u043d\u044f\u0442\u0430":info.state==StorageState::Blocked?"SD \u0437\u0430\u0431\u043b\u043e\u043a\u0438\u0440\u043e\u0432\u0430\u043d\u0430":"SD: \u043d\u0435\u0442 \u0434\u0430\u043d\u043d\u044b\u0445");
        return;
    }
    lv_obj_clear_flag(bar,LV_OBJ_FLAG_HIDDEN);
    const auto bytes=info.free_bytes,used=info.total_bytes-bytes;
    auto amount=[](std::uint64_t n){
        if(n && n<1000000)return std::string("<1 МБ");
        if(n<1000000000)return std::to_string(n/1000000)+" МБ";
        return std::to_string(n/1000000000)+","+std::to_string(n/100000000%10)+" ГБ";
    };
    const int free_percent=int(100.0*bytes/info.total_bytes+0.5);
    auto percent=[&](std::uint64_t n,int rounded){
        if(n && rounded==0)return std::string("<1%");
        if(n<info.total_bytes && rounded==100)return std::string(">99%");
        return std::to_string(rounded)+"%";
    };
    std::snprintf(value,sizeof value,"Занято   %s  %s\nСвободно %s  %s",
        amount(used).c_str(),percent(used,100-free_percent).c_str(),
        amount(bytes).c_str(),percent(bytes,free_percent).c_str());
    lv_label_set_text(label,value);
    lv_bar_set_value(bar,int(1000.0*bytes/info.total_bytes),LV_ANIM_OFF);
}
void DeviceUi::read_page() {
    // The local camera gallery is a quick review of the newest twelve originals.
    // The second page has no older navigation or prefetch; Studio/web keep the full SD catalog.
    const bool may_page_older=newer_pages_.empty();
    photos_=backend_.photos(before_,page_size+(may_page_older?1:0));
    has_older_=may_page_older&&photos_.size()>page_size;
    if(photos_.size()>page_size)photos_.resize(page_size);
}
void DeviceUi::build_grid() {
    if(grid_revision_!=backend_.gallery_revision()){before_=1000000;newer_pages_.clear();}
    grid_revision_=backend_.gallery_revision();
    refresh_storage();
    read_page();
    quiet_=lv_tick_get();
    tile_cursor_=0;
    HW_LCD(lcdtrace::r.expected=photos_.size();)
    for(std::size_t i=0;i<photos_.size();++i){
        const auto title=std::string("Загрузка\n")+std::to_string(photos_[i].id);
        auto* tile=button(("photo:"+std::to_string(photos_[i].id)).c_str(),title.c_str(),
                          5+79*(i%3),55+69*(i/3),72,event);
        lv_obj_set_height(tile,63);
        lv_obj_clear_flag(tile,LV_OBJ_FLAG_CLICKABLE);
    }
    if(photos_.empty())text("Снимков пока нет",8,86,224);
    button("back","Назад",5,194,66,event);
    const bool newest=newer_pages_.empty();
    auto* middle=button(newest?"latest":"newer",newest?"Последнее":"Новее",81,194,83,event);
    if(newest)lv_obj_clear_flag(middle,LV_OBJ_FLAG_CLICKABLE);
    auto* older=button("older","Ещё",174,194,61,event);
    if(!has_older_)lv_obj_add_state(older,LV_STATE_DISABLED);
    for(std::size_t i=0;i<photos_.size();++i)load_tile(i,true);
}
void DeviceUi::gallery_tick(bool allowed) {
    if(screen_!=UiScreen::Gallery)return;
    if(backend_.capture_busy()||backend_.transfer_active()){
        backend_.cancel_tile();quiet_=lv_tick_get();return;
    }
    if(grid_revision_!=backend_.gallery_revision()){
        before_=1000000;newer_pages_.clear();show(UiScreen::Gallery);return;
    }
    if(!allowed){
        backend_.cancel_tile();quiet_=lv_tick_get();return;
    }
    auto* pointer=lv_indev_get_next(nullptr);
    if(pointer && pointer->proc.state==LV_INDEV_STATE_PRESSED){
        backend_.cancel_tile();
        HW_LCD(if(lcdtrace::r.kind=='G')++lcdtrace::r.held;)
        quiet_=lv_tick_get();
        return;
    }
    while(tile_cursor_<photos_.size()&&descriptors_[tile_cursor_].data)++tile_cursor_;
    if(tile_cursor_<photos_.size()){
        if(load_tile(tile_cursor_,false)){++tile_cursor_;quiet_=lv_tick_get();}
    }else if(!photos_.empty()&&lv_tick_elaps(quiet_)>=350){
        backend_.warm_page(has_older_?photos_.back().id:0,newer_pages_.empty()?0:newer_pages_.back());
    }
}
bool DeviceUi::load_tile(std::size_t i,bool lookup) {
    const auto id=photos_[i].id;
    auto* tile=control(("photo:"+std::to_string(id)).c_str());
    if(!tile)return true;
    auto* label=lv_obj_get_child(tile,0);
    auto& target=tiles_[i];
    const int w=66,h=57;
    if(!target)target.reset(new(std::nothrow) uint16_t[w*h]);
    if(!target&&lookup)return false;
    auto result=target?backend_.grid_tile(id,target.get(),lookup):TileResult::Error;
    if(result==TileResult::Miss||result==TileResult::Pending)return false;
    HW_LCD(lcdtrace::Thumbnail traceThumb;)
    HW_LCD(if(lcdtrace::current)lcdtrace::current->hit=lookup;)
    if(result==TileResult::Legacy){
        auto source=backend_.thumbnail(id);
        if(source.width<=0||source.height<=0||source.width>640||source.height>640||
           source.pixels.size()!=std::size_t(source.width*source.height))result=TileResult::Error;
        else {
            const auto cw=std::max(1,std::min(source.width,source.height*w/h));
            const auto ch=std::max(1,std::min(source.height,source.width*h/w));
            for(int y=0;y<h;++y)for(int x=0;x<w;++x){
                auto sx=(source.width-cw)/2+x*cw/w;
                auto sy=(source.height-ch)/2+y*ch/h;
                target[y*w+x]=source.pixels[sy*source.width+sx];
            }
        }
    }
    if(result==TileResult::Error){lv_label_set_text(label,"Ошибка");return true;}
    auto& d=descriptors_[i];d={};
    d.header.cf=LV_IMG_CF_TRUE_COLOR;d.header.w=w;d.header.h=h;
    d.data_size=w*h*2;
    d.data=reinterpret_cast<const uint8_t*>(target.get());
    auto* image=lv_img_create(tile);
    lv_img_set_src(image,&d);lv_obj_center(image);
    lv_obj_clear_flag(image,LV_OBJ_FLAG_CLICKABLE);
    // Input runs on the same task, after the synchronous full-frame flush.
    lv_obj_add_event_cb(image,[](lv_event_t* e){
        auto* parent=lv_obj_get_parent(lv_event_get_target(e));
        lv_obj_add_flag(parent,LV_OBJ_FLAG_CLICKABLE);
        if(auto* latest=static_cast<lv_obj_t*>(lv_event_get_user_data(e)))
            lv_obj_add_flag(latest,LV_OBJ_FLAG_CLICKABLE);
    },LV_EVENT_DRAW_POST,i?nullptr:control("latest"));
    lv_label_set_text(label,std::to_string(id).c_str());
    lv_obj_set_width(label,LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(label,lv_color_hex(ink),0);
    lv_obj_set_style_bg_opa(label,LV_OPA_70,0);
    lv_obj_set_style_text_color(label,lv_color_hex(paper),0);
    lv_obj_set_style_pad_hor(label,3,0);
    lv_obj_align(label,LV_ALIGN_BOTTOM_LEFT,2,-2);
    lv_obj_move_foreground(label);
    HW_LCD(if(lcdtrace::current)lcdtrace::current->ok=true;)
    return true;
}
void DeviceUi::swipe(bool older) {
    auto it=std::find_if(photos_.begin(),photos_.end(),[&](const UiPhoto& p){return p.id==selected_;});
    if(it==photos_.end())return;
    if(older && it+1!=photos_.end())selected_=(it+1)->id;
    else if(!older && it!=photos_.begin())selected_=(it-1)->id;
    else {
        if(older && has_older_){
            newer_pages_.push_back(before_);before_=photos_.back().id;
        }else if(!older && !newer_pages_.empty()){
            before_=newer_pages_.back();newer_pages_.pop_back();
        }else return;
        {
            BusyOverlay waiting(root_,"Читаем карту");
            read_page();
        }
        if(photos_.empty()){show(UiScreen::Gallery);return;}
        selected_=older?photos_.front().id:photos_.back().id;
    }
    viewing_edit_=false;
    show(UiScreen::Photo);
}
void DeviceUi::photo_pointer(lv_event_t* event) {
    auto* self=static_cast<DeviceUi*>(lv_event_get_user_data(event));
    auto* pointer=lv_indev_get_act();
    if(!pointer)return;
    lv_point_t p{};
    lv_indev_get_point(pointer,&p);
    if(lv_event_get_code(event)==LV_EVENT_PRESSED){self->touch_start_=p;return;}
    const int dx=p.x-self->touch_start_.x,dy=p.y-self->touch_start_.y;
    if(std::abs(dx)>=38 && std::abs(dx)>std::abs(dy))self->swipe(dx<0);
    else if(std::abs(dx)<12 && std::abs(dy)<12)self->action("fullscreen");
}
void DeviceUi::build_photo(UiFrame rendered) {
    if(rendered.pixels.empty()){
        BusyOverlay waiting(root_,"Открываем фото");
        if(!fullscreen_)refresh_storage();
        rendered=viewing_edit_?backend_.edit_frame(selected_):backend_.preview(selected_,Settings{});
    }else if(!fullscreen_)refresh_storage();
    if(viewing_edit_&&rendered.pixels.empty()){
        viewing_edit_=false;fullscreen_=false;
        show(UiScreen::Gallery);
        bounded_message(root_,"Копия недоступна",85,34);
        return;
    }
    frame(std::move(rendered),fullscreen_?0:52,fullscreen_?240:137);
    auto* area=lv_obj_create(root_);lv_obj_remove_style_all(area);
    lv_obj_set_pos(area,0,fullscreen_?0:52);
    lv_obj_set_size(area,240,fullscreen_?240:137);
    lv_obj_clear_flag(area,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(area,LV_OBJ_FLAG_CLICKABLE);lv_obj_add_flag(area,LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(area,photo_pointer,LV_EVENT_PRESSED,this);
    lv_obj_add_event_cb(area,photo_pointer,LV_EVENT_CLICKED,this);
    controls_.push_back({"photo_area",area});
    if(fullscreen_)return;
    text(std::to_string(selected_).c_str(),6,61,54);
    if(viewing_edit_)text("Копия",6,79,54);
    button("gallery","Назад",5,194,74,event);
    if(backend_.has_edit(selected_))
        button("variant",viewing_edit_?"Оригинал":"Копия",81,194,78,event);
    else button("fullscreen","Экран",83,194,74,event);
    if(backend_.can_remove_photo())button("delete","Удалить",161,194,74,event);
}
void DeviceUi::show(UiScreen screen) {show(screen,{});}
void DeviceUi::show(UiScreen screen,UiFrame rendered) {
    if(screen_==UiScreen::Gallery)backend_.cancel_tile();
    HW_LCD(lcdtrace::Show traceShow(screen==UiScreen::Settings?'S':screen==UiScreen::Gallery?'G':0);)
    if(!root_) return; static_repaint_pending_=false; screen_=screen; lv_obj_clean(root_); controls_.clear(); image_=nullptr; status_=nullptr; capture_visible_=false; lv_img_cache_invalidate_src(&image_descriptor_); frame_={};
    for(auto& d:descriptors_){lv_img_cache_invalidate_src(&d);d={};}
    for(auto& tile:tiles_)tile={};
    if(screen!=UiScreen::Viewfinder)counting_=false;
    if(screen!=UiScreen::Photo){fullscreen_=false;viewing_edit_=false;}
    if(screen==UiScreen::Viewfinder || screen==UiScreen::Gallery)selected_=0;
    power_header_=nullptr;power_usb_badge_=nullptr;power_source_=nullptr;power_bat_=nullptr;power_usb_=nullptr;power_charge_=nullptr;power_note_=nullptr;
    charge_title_=charge_source_=charge_bat_=charge_current_=charge_phase_=charge_time_=charge_note_=nullptr;
    charge_press_valid_=false;
    shutdown_press_armed_=false;
    // A gesture begun on empty Settings space may not migrate to a button.
    if(screen==UiScreen::Settings)lv_obj_add_flag(root_,LV_OBJ_FLAG_PRESS_LOCK);
    else lv_obj_clear_flag(root_,LV_OBJ_FLAG_PRESS_LOCK);
    const bool viewfinder=screen==UiScreen::Viewfinder;
    lv_obj_set_style_bg_color(root_,lv_color_hex(viewfinder||fullscreen_?ink:paper),0);
    lv_obj_set_style_text_color(root_,lv_color_hex(viewfinder||fullscreen_?paper:ink),0);
    const char* titles[]={"US6:MYLO","Галерея","Фотография","Фильтры","Настройки","Передача","" /* reserved retired DirectCard index */,"Удалить снимок?","Таймер","Питание","Проверка заряда"};
    if(screen==UiScreen::Gallery||(screen==UiScreen::Photo&&!fullscreen_)){
        auto* label=lv_label_create(root_);
        lv_obj_set_pos(label,6,2);lv_obj_set_width(label,228);
        lv_obj_set_style_text_line_space(label,3,0);
        lv_label_set_text(label,"");lv_obj_set_style_text_color(label,lv_color_hex(berry),0);
        auto* bar=lv_bar_create(root_);
        lv_obj_set_pos(bar,6,37);lv_obj_set_size(bar,228,12);
        lv_bar_set_range(bar,0,1000);
        lv_obj_set_style_bg_color(bar,lv_color_hex(powder),LV_PART_MAIN);
        lv_obj_set_style_bg_opa(bar,LV_OPA_COVER,LV_PART_MAIN);
        lv_obj_set_style_bg_color(bar,lv_color_hex(berry),LV_PART_INDICATOR);
        controls_.push_back({"sd_label",label});
        controls_.push_back({"sd_free",bar});
    } else if(!viewfinder&&!fullscreen_) {
        text(titles[static_cast<int>(screen)],6,5,228);
        lv_obj_set_style_text_color(lv_obj_get_child(root_,0),lv_color_hex(berry),0);
    }
    if(viewfinder) build_viewfinder();
    else if(screen==UiScreen::Gallery){
        build_grid();
        // Gallery can be entirely cached and static. Recover one lost LCD
        // frame without rebuilding the page or reading thumbnails again.
        static_repaint_tick_=lv_tick_get();static_repaint_pending_=true;
    }
    else if(screen==UiScreen::Photo){
        build_photo(std::move(rendered));
        // BusyOverlay flushed synchronously. Present the finished layout
        // before input resumes, including fullscreen and the edit fallback.
        lv_obj_invalidate(root_);
        lv_refr_now(lv_obj_get_disp(root_));
        // Static photos have no live refresh. Reuse the bounded Settings recovery.
        if(screen_==UiScreen::Photo){static_repaint_tick_=lv_tick_get();static_repaint_pending_=true;}
    }
    else if(screen==UiScreen::Filters) {
        text(filter_name(settings_.filter),5,33,230);
        {
            BusyOverlay waiting(root_,"Применяем фильтр");
            auto rendered=backend_.preview(0,settings_);
            frame(std::move(rendered),64,112);
        }
        lv_obj_set_height(button("previous_filter","<",5,90,52,event),60);
        lv_obj_set_height(button("next_filter",">",183,90,52,event),60);
        button("back","Назад",5,194,100,event);
        button("filter_done","Готово",135,194,100,event);
    }
    else if(screen==UiScreen::Settings) {
        char b[64];
        std::snprintf(b,sizeof b,"Яркость: %d%%",int(settings_.brightness));text(b,6,27,115);
        std::snprintf(b,sizeof b,"Громк.: %d%%",int(settings_.volume));text(b,125,27,110);
        const char* shakal[]{"Шакал: выкл","Шакал: 480px","Шакал: 240px","Шакал: 120px"};
        text(shakal[settings_.shakal],6,47,228);
        text(("Фильтр: "+std::string(filter_name(settings_.filter))).c_str(),6,67,228);
        button("mute",sound_status(settings_),5,94,110,event);
        auto sd=backend_.storage_info();
        if(sd.state==StorageState::Ready){
            std::snprintf(b,sizeof b,"SD %llu МБ",static_cast<unsigned long long>(sd.free_bytes/1000000));
            text(b,143,5,96);
        }else text(sd.state==StorageState::Missing?"\u041d\u0435\u0442 SD":sd.state==StorageState::Blocked?"SD заблок.":"SD --",143,5,96);
        auto timer=delay_seconds_?"Таймер "+std::to_string(delay_seconds_)+" с":std::string("Таймер");
        button("timer",timer.c_str(),125,94,110,event);
        button("power","Питание",5,144,110,event);
        button("transfer","Передать",125,144,110,event);
        button("back","Назад",5,194,110,event);
        auto* shutdown=button("shutdown","Выключить",125,194,110,nullptr);
        lv_obj_add_flag(shutdown,LV_OBJ_FLAG_PRESS_LOCK);
        lv_obj_add_event_cb(shutdown,shutdown_pointer_event,LV_EVENT_ALL,this);
        auto* caption=lv_obj_get_child(shutdown,0);
        lv_obj_set_width(caption,80);
        lv_obj_align(caption,LV_ALIGN_RIGHT_MID,-3,0);
        // Pixel-sized line art uses the existing palette without adding a glyph.
        static constexpr lv_point_t ring[]={{3,3},{1,5},{0,8},{1,11},{4,14},{9,14},{12,11},{13,8},{12,5},{10,3}};
        static constexpr lv_point_t stem[]={{6,0},{6,7}};
        const auto power_line=[shutdown](const lv_point_t* points,std::uint16_t size){
            auto* line=lv_line_create(shutdown);
            lv_obj_remove_style_all(line);
            lv_line_set_points(line,points,size);
            lv_obj_set_pos(line,10,13);
            lv_obj_set_style_line_color(line,lv_color_hex(ink),0);
            lv_obj_set_style_line_width(line,2,0);
            lv_obj_set_style_line_rounded(line,true,0);
            lv_obj_clear_flag(line,LV_OBJ_FLAG_CLICKABLE);
        };
        power_line(ring,sizeof ring/sizeof *ring);
        power_line(stem,sizeof stem/sizeof *stem);
        auto* notice=bounded_message(root_,"",47,42);
        lv_label_set_long_mode(notice,LV_LABEL_LONG_WRAP);
        lv_obj_set_style_bg_color(notice,lv_color_hex(powder),0);
        lv_obj_set_style_radius(notice,6,0);
        lv_obj_set_style_pad_ver(notice,4,0);
        lv_obj_set_style_pad_hor(notice,6,0);
        lv_obj_set_style_text_align(notice,LV_TEXT_ALIGN_CENTER,0);
        lv_obj_add_flag(notice,LV_OBJ_FLAG_HIDDEN);
        controls_.push_back({"shutdown_notice",notice});
        // A static Settings screen has no periodic clock-driven invalidation.
        // Request a single later presentation in case the first full frame did
        // not reach the LCD. The normal LVGL timer owns the actual redraw.
        static_repaint_tick_=lv_tick_get();
        static_repaint_pending_=true;
    }
    else if(screen==UiScreen::Power) {
        lv_obj_set_width(lv_obj_get_child(root_,0),100);
        build_firmware_version();
        power_source_=bounded_message(root_,"",28,22); controls_.push_back({"power_source",power_source_});
        power_bat_=bounded_message(root_,"",52,22); controls_.push_back({"power_bat",power_bat_});
        power_usb_=bounded_message(root_,"",76,22); controls_.push_back({"power_usb",power_usb_});
        power_charge_=bounded_message(root_,"",100,36); controls_.push_back({"power_charge",power_charge_});
        power_note_=bounded_message(root_,"",138,48); controls_.push_back({"power_note",power_note_});
        lv_label_set_long_mode(power_note_,LV_LABEL_LONG_WRAP);
        button("power_back","Назад",5,194,110,event);button("charge","Зарядка",125,194,110,event);refresh_power();
    }
    else if(screen==UiScreen::Charge) {
        charge_title_=lv_obj_get_child(root_,0);
        build_firmware_version();
        charge_source_=bounded_message(root_,"",28,20);controls_.push_back({"charge_source",charge_source_});
        charge_bat_=bounded_message(root_,"",50,20);controls_.push_back({"charge_bat",charge_bat_});
        charge_current_=bounded_message(root_,"",72,20);controls_.push_back({"charge_current",charge_current_});
        charge_phase_=bounded_message(root_,"",94,20);controls_.push_back({"charge_phase",charge_phase_});
        charge_time_=bounded_message(root_,"",116,20);controls_.push_back({"charge_time",charge_time_});
        charge_note_=bounded_message(root_,"",138,48);lv_label_set_long_mode(charge_note_,LV_LABEL_LONG_WRAP);controls_.push_back({"charge_note",charge_note_});
        auto* toggle=button("charge_toggle","Начать",125,194,110,event);
        lv_obj_add_event_cb(toggle,charge_pointer_event,LV_EVENT_PRESSED,this);
        lv_obj_add_event_cb(toggle,charge_pointer_event,LV_EVENT_PRESS_LOST,this);
        button("charge_back","Назад",5,194,110,event);refresh_charge();
    }
    else if(screen==UiScreen::Transfer) {
        const auto url=backend_.transfer_url(), network=backend_.wifi_qr_payload();
        if(backend_.transfer_active() && !url.empty()) {
            const bool show_network=(qr_network_||wifi_qr_heading_)&&!network.empty();
            auto* heading=lv_obj_get_child(root_,0);
            lv_label_set_text(heading,show_network?"1. Подключите Wi-Fi":"2. Откройте фото");
            controls_.push_back({"wifi_qr_heading",show_network?heading:nullptr});
            auto* white=lv_obj_create(root_); lv_obj_remove_style_all(white);
            // Center the unchanged QR canvas and quiet zone above the two
            // remaining, full-size navigation controls.
            lv_obj_clear_flag(white,LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_pos(white,48,22); lv_obj_set_size(white,144,144);
            lv_obj_set_style_bg_color(white,lv_color_white(),0); lv_obj_set_style_bg_opa(white,LV_OPA_COVER,0);
            auto* qr=lv_qrcode_create(white,108,lv_color_black(),lv_color_white()); lv_obj_set_pos(qr,18,18);
            const auto payload=show_network?network:url;
            const bool qr_created=payload.size()<=256 && lv_qrcode_update(qr,payload.data(),payload.size())==LV_RES_OK;
            if(!qr_created) {
                lv_obj_del(white);
                auto* error=bounded_message(root_,"Не удалось\nсоздать QR",62,44);
                lv_obj_set_width(error,144); lv_obj_set_x(error,48);
                lv_obj_set_style_text_align(error,LV_TEXT_ALIGN_CENTER,0);
            } else controls_.push_back({"transfer_qr",qr});
            if(!network.empty()) {
                button("qr_toggle",show_network?"Галерея":"Показать\nWi-Fi",5,194,110,event);
                button("stop_transfer","Завершить",125,194,110,event);
            } else button("stop_transfer","Завершить",5,194,230,event);
            if(qr_created&&show_network&&backend_.wifi_join_qr_pending())backend_.acknowledge_wifi_join_qr();
        } else {
            const bool active=backend_.transfer_active();
            status_=bounded_message(root_,backend_.status().c_str(),30,active?145:56);
            if(!active) {
                button("pc","ПК по USB",5,92,230,event);
                button("wifi","Wi-Fi",5,143,230,event);
            }
            if(active)button("stop_transfer","Завершить",5,194,230,event);
            else button("stop_transfer","Назад",5,194,230,event);
        }
    }
    else if(screen==UiScreen::DeleteConfirm) {
        text(("Фото "+std::to_string(selected_)+" и все его копии будут удалены.").c_str(),8,45,224);
        // A second press in the old Delete position can only cancel.
        button("confirm_delete","Удалить",5,115,110,event);
        button("keep","Оставить",5,194,230,event);
    }
    else if(screen==UiScreen::Timer){
        text("Запуск кнопкой спуска",6,27,228);
        text("Ещё раз для отмены",6,45,228);
        unsigned i=0;
        for(unsigned seconds:{2u,3u,5u,10u,15u,30u}){
            auto n=std::to_string(seconds);
            auto* item=button(("delay:"+n).c_str(),(n+" с").c_str(),5+79*(i%3),77+55*(i/3),72,event);
            if(seconds==delay_seconds_)lv_obj_set_style_bg_color(item,lv_color_hex(0xFFA4C2),0);
            ++i;
        }
        button("settings","Назад",5,194,106,event);
        button("delay:0","Выкл",128,194,107,event);
    }
}
void DeviceUi::build_firmware_version() {
    auto* version=lv_label_create(root_);
    lv_obj_set_width(version,128);
    lv_obj_set_pos(version,107,5);
    lv_label_set_long_mode(version,LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(version,LV_TEXT_ALIGN_RIGHT,0);
#ifdef ESP_PLATFORM
    char build_id[9]{};
    esp_ota_get_app_elf_sha256(build_id,sizeof build_id);
    lv_label_set_text_fmt(version,"MYLO 1.2  %s",build_id);
#else
    lv_label_set_text(version,"MYLO 1.2  SIM");
#endif
    controls_.push_back({"firmware_version",version});
}
void DeviceUi::refresh_power() {
    if(!power_header_ && !power_source_) return;
    const auto power=backend_.power_status(); char value[80];
    const bool policy_fault=(power.automatic_charge_enabled||power.diagnostic_observer||power.managed_charge)&&(power.usb_charge_state==UsbChargeState::Fault||power.usb_charge_state==UsbChargeState::TimedOut);
    const bool fault=power.available&&(power.charge==ChargeState::Fault || (power.faults_valid&&power.fault_current)||policy_fault);
    const bool low=show_low_battery_warning(power);
    const bool estimate=power.available&&power.adc_valid&&power.battery_voltage_valid&&
        (power.source==PowerSource::Usb||(power.source==PowerSource::Battery&&power.voltage_is_battery))&&
        power.battery_percent_valid&&power.battery_percent<=100&&!power.control_error&&!fault;
    const bool percent=estimate&&power.source==PowerSource::Battery&&power.voltage_is_battery;
    if(power_header_) {
        lv_obj_set_style_text_color(power_header_,lv_color_hex((power.control_error||fault||low)?0xFFB84D:paper),0);
        const bool complete=power.available&&power.source==PowerSource::Usb&&
            power.usb_charge_state==UsbChargeState::Complete&&power.charge==ChargeState::Held&&!power.control_error&&!fault;
        lv_obj_set_width(power_header_,(complete||low)?160:56);
        if(complete) {
            lv_label_set_text(power_header_,"Аккумулятор заряжен");
        } else if(low) {
            lv_label_set_text(power_header_,"Низкий заряд");
        }
        else if(estimate) {
            std::snprintf(value,sizeof value,"~%u%%",unsigned(power.battery_percent));lv_label_set_text(power_header_,value);
        }
        else lv_label_set_text(power_header_,"--%");
        if(power_usb_badge_) {
            lv_label_set_text(power_usb_badge_,"USB");
            lv_obj_set_style_text_color(power_usb_badge_,lv_color_hex((power.control_error||fault)?0xFFB84D:paper),0);
            if(power.available&&power.source==PowerSource::Usb)lv_obj_clear_flag(power_usb_badge_,LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(power_usb_badge_,LV_OBJ_FLAG_HIDDEN);
        }
    }
    if(!power_source_) return;
    lv_obj_set_style_text_color(power_bat_,lv_color_hex(ink),0);
    if(power.control_error) {
        lv_label_set_text(power_source_,"Питание: ошибка проверки"); lv_label_set_text(power_bat_,"BAT: нет данных");
        lv_label_set_text(power_usb_,"USB: нет данных"); lv_label_set_text(power_charge_,"Запрет заряда не проверен");
        lv_label_set_text(power_note_,"Отключите USB.\nПроверка заряда прервана."); return;
    }
    if(!power.available) {
        lv_label_set_text(power_source_,"Питание: нет данных"); lv_label_set_text(power_bat_,"BAT: нет данных");
        lv_label_set_text(power_usb_,"USB: нет данных"); lv_label_set_text(power_charge_,"Зарядка: нет данных");
        lv_label_set_text(power_note_,"Измерения недоступны."); return;
    }
    lv_label_set_text(power_source_,power_source_text(power.source));
    if(estimate) std::snprintf(value,sizeof value,"%s: %u.%02u В  ~%u%%",percent?"АКБ":"BAT",unsigned(power.bat_mv/1000),unsigned((power.bat_mv%1000)/10),unsigned(power.battery_percent));
    else if(power.battery_voltage_valid) std::snprintf(value,sizeof value,"%s: %u.%02u В",power.voltage_is_battery?"АКБ":"Вход BAT",unsigned(power.bat_mv/1000),unsigned((power.bat_mv%1000)/10));
    else std::snprintf(value,sizeof value,"BAT: нет данных");
    lv_label_set_text(power_bat_,value);
    if(power.usb_voltage_valid) std::snprintf(value,sizeof value,"USB: %u.%02u В",unsigned(power.usb_mv/1000),unsigned((power.usb_mv%1000)/10));
    else if(power.source==PowerSource::Battery) std::snprintf(value,sizeof value,"USB: не подключён");
    else std::snprintf(value,sizeof value,"USB: нет данных");
    lv_label_set_text(power_usb_,value);
    lv_obj_set_style_text_color(power_bat_,lv_color_hex(low?0x934600:ink),0);
    if(power.charge_current_valid&&power.adc_valid&&power.source==PowerSource::Usb&&
       (power.charge==ChargeState::Charging||power.charge==ChargeState::Precharge)&&!fault) {
        std::snprintf(value,sizeof value,"%s\nТок: %u мА",power_charge_text(power.charge),unsigned(power.charge_ma));
        lv_label_set_text(power_charge_,value);
    } else lv_label_set_text(power_charge_,power.automatic_charge_enabled&&(!fault||policy_fault)?usb_charge_label(power.usb_charge_state):power_charge_text(fault?ChargeState::Fault:power.charge));
    if(policy_fault)lv_label_set_text(power_note_,"Заряд остановлен.\nАвтоповтора нет.\nОткройте раздел зарядки.");
    else if(fault) lv_label_set_text(power_note_,"Ошибка зарядника.\nЗарядка не подтверждена.");
    else if(low) lv_label_set_text(power_note_,percent?"Низкое напряжение АКБ.\nПроцент по напряжению,\nшкала предварительная.":"Низкое напряжение АКБ.\nЗавершите работу.");
    else if(charge_ui_locked(power))
        lv_label_set_text(power_note_,power.managed_charge?charge_block_note(power.charge_block):"Заряд отключён.\nДиагностика питания.");
    else if(percent) lv_label_set_text(power_note_,"Оценка по напряжению.\nШкала предварительная.\nЭто не измерение ёмкости.");
    else if(power.usb_charge_state==UsbChargeState::RechargeHold)
        lv_label_set_text(power_note_,"Обычный заряд отключён.\nНужна проверка АКБ.");
    else if(power.automatic_charge_enabled)lv_label_set_text(power_note_,"Цель: 4.096 В / 128 мА.\nBOOT: погасить экран.\nТемпература АКБ не измерена.");
    else if(power.source==PowerSource::Usb && !power.voltage_is_battery)
        lv_label_set_text(power_note_,power.charge_inhibited?"Профиль АКБ не проверен.\nПри OFF напряжение BAT\nможет отличаться от АКБ.":"При OFF это не обязательно\nнапряжение аккумулятора.");
    else lv_label_set_text(power_note_,power.charge_inhibited?"Профиль АКБ не проверен.\nЗарядка приостановлена.":"Процент заряда пока\nне измеряется.");
}
void DeviceUi::refresh_charge() {
    if(!charge_source_)return;
    const auto power=backend_.power_status();char value[256];
    const bool version_visible=normal_charge_ui(power)&&!charge_ui_locked(power);
    auto* version=control("firmware_version");
    if(version_visible)lv_obj_clear_flag(version,LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(version,LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_width(charge_title_,version_visible?100:228);
    if(normal_charge_ui(power)&&power.available&&power.source==PowerSource::Usb&&power.usb_voltage_valid) {
        std::snprintf(value,sizeof value,"От USB: %u.%02u В",unsigned(power.usb_mv/1000),unsigned(power.usb_mv%1000/10));
        lv_label_set_text(charge_source_,value);
    } else lv_label_set_text(charge_source_,power.available?power_source_text(power.source):"Питание: нет данных");
    const bool usb=power.source==PowerSource::Usb;
    if(normal_charge_ui(power)&&power.available&&power.adc_valid&&power.battery_voltage_valid&&
       (usb||(power.voltage_is_battery&&power.source==PowerSource::Battery))&&power.battery_percent_valid&&
       power.battery_percent<=100&&!power.control_error&&power.charge!=ChargeState::Fault&&!(power.faults_valid&&power.fault_current))
        std::snprintf(value,sizeof value,"%s: %u.%02u В  ~%u%%",usb?"BAT":"АКБ",unsigned(power.bat_mv/1000),unsigned(power.bat_mv%1000/10),unsigned(power.battery_percent));
    else if(power.available&&power.adc_valid&&power.battery_voltage_valid)
        std::snprintf(value,sizeof value,"%s: %u.%02u В",power.voltage_is_battery?"АКБ":"Вход BAT",unsigned(power.bat_mv/1000),unsigned((power.bat_mv%1000)/10));
    else std::snprintf(value,sizeof value,"BAT: нет данных");
    lv_label_set_text(charge_bat_,value);
    const bool measured=power.available&&power.adc_valid&&power.charge_current_valid&&power.source==PowerSource::Usb&&
        (power.charge==ChargeState::Charging||power.charge==ChargeState::Precharge)&&!power.control_error&&power.charge!=ChargeState::Fault;
    if(measured)std::snprintf(value,sizeof value,"Ток: %u мА (измерен)",unsigned(power.charge_ma));
    else std::snprintf(value,sizeof value,"Ток: нет измерения");
    lv_label_set_text(charge_current_,value);
    if(charge_ui_locked(power)) {
        lv_label_set_text(charge_title_,power.diagnostic_observer?"Диагностика питания":"Зарядка");
        lv_label_set_text(charge_phase_,power.control_error?"Запрет не подтверждён":
            power.usb_charge_state==UsbChargeState::Fault?"Заряд: ошибка":"Заряд отключён");
        lv_label_set_text(charge_time_,power.diagnostic_observer?"Режим наблюдения":"Автозаряд недоступен");
        lv_label_set_text(charge_note_,power.control_error?"Отключите USB.\nОстановка не подтверждена.":
            show_low_battery_warning(power)?"Низкое напряжение АКБ.\nЗавершите работу.":
            power.managed_charge?charge_block_note(power.charge_block):
            power.usb_charge_state==UsbChargeState::Fault?"Остановка без повтора.\nПроверьте журнал питания.":
            "Автозаряд недоступен.\nНужна проверка АКБ.");
        auto* toggle=control("charge_toggle");
        lv_obj_add_state(toggle,LV_STATE_DISABLED);
        lv_label_set_text(lv_obj_get_child(toggle,0),"Заряд отключён");
        return;
    }
    lv_label_set_text(charge_title_,normal_charge_ui(power)?"Питание":"Проверка заряда");
    if(normal_charge_ui(power)) {
        const bool waiting_current=power.usb_charge_state==UsbChargeState::Charging&&(!measured||!power.charge_ma);
        lv_label_set_text(charge_phase_,power.control_error?"Контроль не подтверждён":waiting_current?"Ожидание тока":usb_charge_label(power.usb_charge_state));
        std::snprintf(value,sizeof value,"Предел: %u мА / %u.%03u В",unsigned(PowerControl::charge_test_current_ma),unsigned(PowerControl::charge_test_target_mv/1000),unsigned(PowerControl::charge_test_target_mv%1000));
        lv_label_set_text(charge_time_,value);
        if(power.control_error)lv_label_set_text(charge_note_,"Отключите USB.\nОстановка не подтверждена.");
        else if(charge_action_declined_&&charge_declined_auto_&&power.usb_charge_state==charge_declined_state_)lv_label_set_text(charge_note_,"Действие отклонено.\nПроверьте питание USB.");
        else if(power.usb_charge_state==UsbChargeState::Complete)lv_label_set_text(charge_note_,"Цель: 4.096 В.\nЭто не 100% ёмкости.\nBOOT: погасить экран.");
        else if(power.usb_charge_state==UsbChargeState::Fault||power.usb_charge_state==UsbChargeState::TimedOut)lv_label_set_text(charge_note_,"Заряд остановлен.\nПроверьте питание USB.\nАвтоповтора нет.");
        else if(power.usb_charge_state==UsbChargeState::RechargeHold)
            lv_label_set_text(charge_note_,"Обычный заряд отключён.\nНужна проверка АКБ.");
        else if(power.usb_charge_state==UsbChargeState::Paused)lv_label_set_text(charge_note_,"Пауза до продолжения.\nBOOT: погасить экран.");
        else if(!power.available)lv_label_set_text(charge_note_,"Измерения недоступны.");
        else if(show_low_battery_warning(power))lv_label_set_text(charge_note_,"Низкое напряжение АКБ.\nЗавершите работу.");
        else if(power.source==PowerSource::Battery)lv_label_set_text(charge_note_,"Оценка по напряжению.\nЗаряд начнётся при\nподключении USB.");
        else lv_label_set_text(charge_note_,"Автоматически от USB.\nВыход не прерывает заряд.\nBOOT: погасить экран.");
        auto* toggle=control("charge_toggle");
        const bool blocked=power.usb_charge_state==UsbChargeState::RechargeHold;
        const bool disabled=blocked||(power.managed_charge&&!usb_charge_pause_action(power.usb_charge_state))||
            power.usb_charge_state==UsbChargeState::Complete||power.usb_charge_state==UsbChargeState::Waiting||power.usb_charge_state==UsbChargeState::Off;
        if(disabled)lv_obj_add_state(toggle,LV_STATE_DISABLED);else lv_obj_clear_state(toggle,LV_STATE_DISABLED);
        lv_label_set_text(lv_obj_get_child(toggle,0),usb_charge_pause_action(power.usb_charge_state)?"Пауза":power.usb_charge_state==UsbChargeState::Complete?"Завершён":blocked?"Заряд отключён":disabled?"Нет USB":power.usb_charge_state==UsbChargeState::Paused?"Продолжить":"Повторить");
        return;
    }
    lv_label_set_text(charge_phase_,power.control_error?"Запрет не подтверждён":power_charge_text(power.available?power.charge:ChargeState::Unknown));
    if(power.charge_test_active) {
        const auto seconds=power.charge_test_remaining_ms/1000+(power.charge_test_remaining_ms%1000!=0);
        std::snprintf(value,sizeof value,"Осталось: %02u:%02u",unsigned(seconds/60),unsigned(seconds%60));
    }
    else std::snprintf(value,sizeof value,"Предел: %u мА / %u.%03u В",unsigned(PowerControl::charge_test_current_ma),unsigned(PowerControl::charge_test_target_mv/1000),unsigned(PowerControl::charge_test_target_mv%1000));
    lv_label_set_text(charge_time_,value);
    if(power.control_error)lv_label_set_text(charge_note_,"Отключите USB.\nПроверка заряда прервана.");
    else if(charge_action_declined_&&power.charge_test_result==charge_declined_result_)lv_label_set_text(charge_note_,"Действие отклонено.\nПроверьте питание и USB.");
    else if(power.charge_test_active) {
        std::snprintf(value,sizeof value,"Предел %u мА / %u.%03u В.\nТолько под наблюдением.\nПри нагреве отключите USB.",unsigned(PowerControl::charge_test_current_ma),unsigned(PowerControl::charge_test_target_mv/1000),unsigned(PowerControl::charge_test_target_mv%1000));
        lv_label_set_text(charge_note_,value);
    } else if(power.charge_test_result!=ChargeTestResult::None) {
        std::snprintf(value,sizeof value,"%s\nЭто не полный заряд.",charge_test_result_text(power.charge_test_result));lv_label_set_text(charge_note_,value);
    } else {
        std::snprintf(value,sizeof value,"%u мин. Не полный заряд.\nНе оставляйте без присмотра.\nПри нагреве отключите USB.",unsigned(PowerControl::charge_test_duration_ms/60000));lv_label_set_text(charge_note_,value);
    }
    auto* toggle=control("charge_toggle");lv_obj_clear_state(toggle,LV_STATE_DISABLED);lv_label_set_text(lv_obj_get_child(toggle,0),power.charge_test_active?"Остановить":"Начать");
}
void DeviceUi::show_shutdown_refusal() {
    if(auto* notice=control("shutdown_notice")){
        lv_label_set_text(notice,backend_.status().c_str());
        shutdown_notice_tick_=lv_tick_get();
        lv_obj_clear_flag(notice,LV_OBJ_FLAG_HIDDEN);
    }
}
void DeviceUi::refresh() {
    if(auto* notice=control("shutdown_notice");notice&&lv_tick_elaps(shutdown_notice_tick_)>=2500)
        lv_obj_add_flag(notice,LV_OBJ_FLAG_HIDDEN);
    if(static_repaint_pending_&&(screen_==UiScreen::Settings||screen_==UiScreen::Photo||screen_==UiScreen::Gallery)&&lv_tick_elaps(static_repaint_tick_)>=200){
        static_repaint_pending_=false;
        lv_obj_invalidate(root_);
    }
    if(screen_==UiScreen::Gallery&&!backend_.gallery_loop_driven())gallery_tick();
    if(screen_==UiScreen::Viewfinder){
        auto* timer=control("delay");
        unsigned elapsed=counting_?lv_tick_elaps(countdown_start_)/1000:0;
        if(counting_&&elapsed>=delay_seconds_){
            cancel_timer();
            if(!backend_.capture_busy()&&!backend_.transfer_active())backend_.capture();
        }
        if(delay_seconds_){
            auto caption=std::string(counting_?"Снимок: ":"Таймер: ")+std::to_string(delay_seconds_-elapsed)+" с";
            if(caption!=lv_label_get_text(timer))lv_label_set_text(timer,caption.c_str());
            lv_obj_clear_flag(timer,LV_OBJ_FLAG_HIDDEN);
        }else lv_obj_add_flag(timer,LV_OBJ_FLAG_HIDDEN);
    }
    refresh_power();
    refresh_charge();
    const bool failed=backend_.focus_failed();
    if(screen_==UiScreen::Viewfinder && failed!=last_focus_failed_) {
        last_focus_failed_=failed; show(UiScreen::Viewfinder); return;
    }
    if(status_&&screen_!=UiScreen::Viewfinder) {
        const auto value=backend_.status();
        if(value!=lv_label_get_text(status_))lv_label_set_text(status_,value.c_str());
    }
    const bool busy=screen_==UiScreen::Viewfinder && backend_.capture_busy();
    if(screen_==UiScreen::Viewfinder) {
        if(panel_open_&&(busy||(lv_tick_elaps(panel_tick_)>=4000&&lv_disp_get_inactive_time(nullptr)>=4000)))set_panel(false);
        const auto power=backend_.power_status();
        lv_obj_clear_flag(power_header_,LV_OBJ_FLAG_HIDDEN);
        if(power_usb_badge_) {
            if(power.available&&power.source==PowerSource::Usb)lv_obj_clear_flag(power_usb_badge_,LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(power_usb_badge_,LV_OBJ_FLAG_HIDDEN);
        }
        const auto notice=backend_.status();
        if(notice!=last_notice_) {
            last_notice_=notice;
            notice_tick_=lv_tick_get();
            lv_label_set_text(status_,notice.c_str());
        }
        const bool missing_sd=notice.find("Нет карты SD")==0;
        if(missing_sd)lv_obj_clear_flag(control("no_sd"),LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(control("no_sd"),LV_OBJ_FLAG_HIDDEN);
        const bool important=busy||failed||(missing_sd&&panel_open_)||notice.find("Ошибка")==0||
            notice.find("Отключите USB")==0||!image_;
        const bool saved=notice=="Сохранено"||notice=="Копия сохранена";
        const bool visible=important||(!notice.empty()&&notice!="Готово"&&notice.find("Симулятор")==std::string::npos&&
            (saved?(!panel_open_&&lv_tick_elaps(notice_tick_)<900):lv_tick_elaps(notice_tick_)<2500));
        if(visible){
            const bool compact=busy||saved;
            lv_obj_set_pos(status_,compact?30:5,compact?192:110);
            lv_obj_set_size(status_,compact?180:230,32);
            lv_obj_set_style_pad_top(status_,compact?7:0,0);
        }
        if(visible)lv_obj_clear_flag(status_,LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(status_,LV_OBJ_FLAG_HIDDEN);
        if(panel_open_&&failed)lv_obj_add_flag(control("preset"),LV_OBJ_FLAG_HIDDEN);
        else if(panel_open_)lv_obj_clear_flag(control("preset"),LV_OBJ_FLAG_HIDDEN);
    }
    // SD writes block the render loop. Keep the last good image and one static
    // caption. Repaint the margins too, even if no fresh camera frame is ready.
    if(capture_visible_!=busy){
        capture_visible_=busy;
        lv_obj_invalidate(root_);
        if(!busy){
            last_live_tick_=lv_tick_get();
            lv_refr_now(nullptr);
        }
    }
    if(screen_==UiScreen::Viewfinder && !busy && lv_tick_elaps(last_live_tick_)>=150) {
        last_live_tick_=lv_tick_get(); auto live=backend_.live_frame();
        if(!live.pixels.empty()) { frame(std::move(live),0,240); if(image_) lv_obj_move_background(image_); }
    }
}
void DeviceUi::show_transfer() {
    const bool wifi=!backend_.wifi_qr_payload().empty();
    qr_network_=wifi;
    wifi_qr_heading_=qr_network_;
    show(UiScreen::Transfer);
}
void DeviceUi::cancel_timer(){
    counting_=false;delay_seconds_=0;
}
void DeviceUi::shutter(){
    if(screen_==UiScreen::Transfer||backend_.transfer_active()||backend_.capture_busy())return;
    if(screen_!=UiScreen::Viewfinder){selected_=0;show(UiScreen::Viewfinder);return;}
    set_panel(false);
    notice_tick_=lv_tick_get();
    if(counting_)cancel_timer();
    else if(delay_seconds_){counting_=true;countdown_start_=lv_tick_get();}
    else backend_.capture();
    refresh();
}
void DeviceUi::action(const std::string& id) {
    if(id=="latest"||id.rfind("photo:",0)==0){
        auto* tile=control(id.c_str());
        if(screen_!=UiScreen::Gallery||!tile||!lv_obj_has_flag(tile,LV_OBJ_FLAG_CLICKABLE)||
           backend_.capture_busy()||backend_.transfer_active()||grid_revision_!=backend_.gallery_revision())return;
    }
    if(screen_==UiScreen::Viewfinder) {
        if(backend_.capture_busy()||counting_)return;
        if(id=="finder") {
            set_panel(!panel_open_);refresh();
            return;
        }
        if(!panel_open_&&id!="unfocused")return;
        if(id=="quick_sound") {
            auto next=settings_;
            next.muted=!next.muted&&next.volume>0;
            if(!next.volume)next.volume=50;
            if(backend_.save_settings(next)) {
                settings_=next;
                lv_label_set_text(lv_obj_get_child(control("quick_sound"),0),sound_status(settings_));
            }
            panel_tick_=lv_tick_get();
            refresh();
            return;
        }
    }
    if(id=="unfocused") { backend_.capture_unfocused(); refresh(); }
    else if(id=="gallery") {
        if(screen_==UiScreen::Viewfinder){before_=1000000;newer_pages_.clear();}
        show(UiScreen::Gallery);
    }
    else if(id=="older" && has_older_ && !photos_.empty()) {
        newer_pages_.push_back(before_);before_=photos_.back().id;
        show(UiScreen::Gallery);
    }
    else if(id=="newer" && !newer_pages_.empty()) {
        before_=newer_pages_.back();newer_pages_.pop_back();
        show(UiScreen::Gallery);
    }
    else if(id=="latest" && !photos_.empty()) {
        selected_=photos_.front().id;fullscreen_=true;show(UiScreen::Photo);
    }
    else if(id=="variant"&&screen_==UiScreen::Photo){
        viewing_edit_=!viewing_edit_;show(UiScreen::Photo);
    }
    else if(id=="fullscreen"&&screen_==UiScreen::Photo) {
        // Only the layout changes; retain the currently displayed variant and ID.
        fullscreen_=!fullscreen_;show(UiScreen::Photo,std::move(frame_));
    }
    else if(id.rfind("photo:",0)==0) { selected_=static_cast<uint32_t>(std::stoul(id.substr(6))); show(UiScreen::Photo); }
    else if(id=="filters") {
        show(UiScreen::Filters);
    }
    else if(id=="settings") show(UiScreen::Settings);
    else if(id=="power") {
        charge_action_declined_=false;
        show(normal_charge_ui(backend_.power_status())?UiScreen::Charge:UiScreen::Power);
    }
    else if(id=="power_back") show(UiScreen::Settings);
    else if(id=="charge") {charge_action_declined_=false;show(UiScreen::Charge);}
    else if(id=="charge_back") show(normal_charge_ui(backend_.power_status())?UiScreen::Settings:UiScreen::Power);
    else if(id=="charge_toggle") {
        if(!charge_press_valid_)return;
        const bool stop=charge_press_stop_;charge_press_valid_=false;
        const auto power=backend_.power_status();
        if(charge_ui_locked(power)||charge_press_auto_!=normal_charge_ui(power)) {refresh_charge();return;}
        if(normal_charge_ui(power)) {
            if(charge_press_state_!=power.usb_charge_state||stop!=usb_charge_pause_action(power.usb_charge_state)) {charge_action_declined_=false;refresh_charge();return;}
            if(power.usb_charge_state==UsbChargeState::RechargeHold||(power.managed_charge&&!stop)) {refresh_charge();return;}
            charge_action_declined_=!(stop?backend_.pause_usb_charge():backend_.resume_usb_charge());
            charge_declined_auto_=true;charge_declined_state_=backend_.power_status().usb_charge_state;refresh_charge();return;
        }
        charge_declined_auto_=false;
        // A release may occur after timeout/Serial changed the trial. Never
        // reinterpret a held Stop press as Start, or a Start press as Stop.
        if(stop!=backend_.power_status().charge_test_active) {charge_action_declined_=false;refresh_charge();return;}
        charge_action_declined_=!(stop?backend_.stop_charge_test():backend_.start_charge_test());
        charge_declined_result_=backend_.power_status().charge_test_result;refresh_charge();
    }
    else if(id=="back") {
        if(screen_==UiScreen::Filters)settings_=normalize_settings(backend_.settings());
        show(UiScreen::Viewfinder);
    }
    else if(id=="next_filter"||id=="previous_filter") {
        settings_.filter=next_filter(settings_.filter,id=="next_filter"?1:-1);show(UiScreen::Filters);
    }
    else if(id=="filter_done") {
        if(backend_.save_settings(settings_))show(UiScreen::Viewfinder);
        else {settings_=normalize_settings(backend_.settings());show(UiScreen::Filters);bounded_message(root_,"Не удалось сохранить",55,28);}
    }
    else if(id=="delete"&&backend_.can_remove_photo()&&screen_==UiScreen::Photo) show(UiScreen::DeleteConfirm);
    else if(id=="keep"&&screen_==UiScreen::DeleteConfirm) show(UiScreen::Photo);
    else if(id=="confirm_delete"&&backend_.can_remove_photo()) { bool removed; { BusyOverlay waiting(root_,"Удаляем фото"); removed=backend_.remove_photo(selected_); } if(removed) { before_=1000000;newer_pages_.clear(); show(UiScreen::Gallery); } else bounded_message(root_,backend_.status().c_str(),78,32); }
    else if(id=="transfer"&&screen_==UiScreen::Settings) show(UiScreen::Transfer);
    else if(id=="transfer") show(UiScreen::Transfer);
    else if((id=="wifi"||id=="pc") && screen_==UiScreen::Transfer && !backend_.transfer_active()) {
        bool started;
        { BusyOverlay waiting(root_,id=="wifi"?"Включаем Wi-Fi":"Подключаем USB");
          started=id=="pc"?backend_.start_pc():backend_.start_transfer(false); }
        if(started)show_transfer();else show(UiScreen::Transfer);
    }
    else if(id=="qr_toggle"&&screen_==UiScreen::Transfer&&backend_.transfer_active()&&!backend_.wifi_qr_payload().empty()) {
        qr_network_=!qr_network_;wifi_qr_heading_=qr_network_;show(UiScreen::Transfer);
    }
    else if(id=="stop_transfer"&&screen_==UiScreen::Transfer) {
        if(!backend_.transfer_active()) settings_=normalize_settings(backend_.settings());
        else {BusyOverlay waiting(root_,"Завершаем передачу");backend_.stop_transfer();settings_=normalize_settings(backend_.settings());}
        show(backend_.transfer_active()?UiScreen::Transfer:UiScreen::Settings);
    }
    else if(id=="timer")show(UiScreen::Timer);
    else if(screen_==UiScreen::Timer&&id.rfind("delay:",0)==0){
        delay_seconds_=unsigned(std::stoul(id.substr(6)));
        show(UiScreen::Viewfinder);
    }
    else if(id=="mute"){
        settings_.muted=!settings_.muted && settings_.volume>0;
        if(!settings_.volume)settings_.volume=50;
        show(UiScreen::Settings);save_settings();
    }
}
}
