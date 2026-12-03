#include "mylo/device_ui.hpp"
#include <algorithm>
#include <cstdio>

extern "C" { LV_FONT_DECLARE(mylo_font); }
namespace mylo {
namespace {
lv_obj_t* bounded_message(lv_obj_t* parent,const char* value,int y,int height) {
    auto* label=lv_label_create(parent); lv_label_set_long_mode(label,LV_LABEL_LONG_DOT); lv_obj_set_size(label,230,height); lv_obj_set_pos(label,5,y); lv_label_set_text(label,value); lv_obj_set_style_bg_color(label,lv_color_hex(0x181926),0); lv_obj_set_style_bg_opa(label,LV_OPA_COVER,0); return label;
}
}
DeviceUi::~DeviceUi() { lv_img_cache_invalidate_src(&image_descriptor_); if(root_) lv_obj_del(root_); }
void DeviceUi::create() { settings_=normalize_settings(backend_.settings()); root_=lv_obj_create(nullptr); lv_obj_set_size(root_,240,240); lv_obj_clear_flag(root_,LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scrollbar_mode(root_,LV_SCROLLBAR_MODE_OFF); lv_obj_set_style_pad_all(root_,0,0); lv_obj_set_style_border_width(root_,0,0); lv_obj_set_style_bg_color(root_,lv_color_hex(0x181926),0); lv_obj_set_style_text_color(root_,lv_color_hex(0xf1e9ec),0); lv_obj_set_style_text_font(root_,&mylo_font,0); lv_scr_load(root_); show(UiScreen::Viewfinder); }
void DeviceUi::text(const char* value,int x,int y,int width) { auto* label=lv_label_create(root_); lv_label_set_text(label,value); lv_obj_set_pos(label,x,y); lv_obj_set_width(label,width); }
lv_obj_t* DeviceUi::button(const char* id,const char* value,int x,int y,int width,lv_event_cb_t callback) { auto* b=lv_btn_create(root_); lv_obj_set_pos(b,x,y); lv_obj_set_size(b,width,42); lv_obj_set_style_radius(b,4,0); lv_obj_set_style_bg_color(b,lv_color_hex(0x493544),0); lv_obj_set_style_shadow_width(b,0,0); lv_obj_add_event_cb(b,callback,LV_EVENT_CLICKED,this); auto* l=lv_label_create(b); lv_label_set_text(l,value); lv_obj_set_width(l,width-6); lv_label_set_long_mode(l,LV_LABEL_LONG_WRAP); lv_obj_center(l); controls_.push_back({id,b}); return b; }
lv_obj_t* DeviceUi::control(const char* id) const { for(const auto& item:controls_) if(item.first==id) return item.second; return nullptr; }
void DeviceUi::event(lv_event_t* event) { auto* self=static_cast<DeviceUi*>(lv_event_get_user_data(event)); std::string id; for(const auto& item:self->controls_) if(item.second==lv_event_get_target(event)) id=item.first; if(!id.empty()) self->action(id); }
void DeviceUi::save_settings() { if(!backend_.save_settings(settings_)) { settings_=normalize_settings(backend_.settings()); show(UiScreen::Settings); bounded_message(root_,"Не удалось сохранить",169,22); } }
void DeviceUi::frame(UiFrame image,int y,int height) { if(image.width<=0||image.height<=0||image.width>640||image.height>640||image.pixels.size()!=std::size_t(image.width*image.height)) { bounded_message(root_,backend_.status().c_str(),y,std::min(height,32)); return; } if(image_) { lv_obj_del(image_); image_=nullptr; } lv_img_cache_invalidate_src(&image_descriptor_); frame_=std::move(image); image_descriptor_={}; image_descriptor_.header.cf=LV_IMG_CF_TRUE_COLOR; image_descriptor_.header.w=frame_.width; image_descriptor_.header.h=frame_.height; image_descriptor_.data_size=frame_.pixels.size()*2; image_descriptor_.data=reinterpret_cast<const uint8_t*>(frame_.pixels.data()); image_=lv_img_create(root_); lv_img_set_src(image_,&image_descriptor_); int zoom=std::min(230*256/frame_.width,height*256/frame_.height); lv_img_set_zoom(image_,static_cast<uint16_t>(zoom)); lv_img_set_pivot(image_,0,0); lv_obj_set_pos(image_,(240-frame_.width*zoom/256)/2,y+(height-frame_.height*zoom/256)/2); }
void DeviceUi::show(UiScreen screen) {
    if(!root_) return; screen_=screen; lv_obj_clean(root_); controls_.clear(); image_=nullptr; status_=nullptr; lv_img_cache_invalidate_src(&image_descriptor_); frame_={};
    const char* titles[]={"US6:MYLO","Галерея","Фотография","Фильтры","Настройки","Передача","Удалить снимок?","Дата для штампа"};
    text(titles[static_cast<int>(screen)],6,5,228);
    if(screen==UiScreen::Viewfinder) { frame(backend_.preview(0,settings_),28,backend_.focus_failed()?80:126); button("gallery","Фото",4,194,74,event); button("filters","Фильтр",83,194,74,event); button("settings","Меню",162,194,74,event); if(backend_.focus_failed()) button("unfocused","Без фокуса",5,145,230,event); status_=bounded_message(root_,"",backend_.focus_failed()?112:156,backend_.focus_failed()?28:32); controls_.push_back({"status",status_}); refresh(); }
    else if(screen==UiScreen::Gallery) { photos_=backend_.photos(before_,3); int y=30; for(const auto& photo:photos_) { button(("photo:"+std::to_string(photo.id)).c_str(),photo.title.c_str(),5,y,230,event); y+=45; } if(photos_.empty()) text("Снимков пока нет",8,55,224); button("back","Назад",5,195,110,event); button("older","Ещё",125,195,110,event); }
    else if(screen==UiScreen::Photo) { frame(backend_.preview(selected_,settings_),25,115); button("edit","Фильтр",5,145,110,event); button("copy","Копия",125,145,110,event); button("gallery","Назад",5,194,110,event); button("delete","Удалить",125,194,110,event); }
    else if(screen==UiScreen::Filters) { text(filter_name(settings_.filter),5,30,230); frame(backend_.preview(selected_,settings_),55,85); button("previous_filter","<",5,145,70,event); button("next_filter",">",165,145,70,event); button("filter_done","Готово",80,194,155,event); button("back","Назад",5,194,70,event); }
    else if(screen==UiScreen::Settings) { char b[40]; std::snprintf(b,sizeof b,"Яркость %d",int(settings_.brightness)); button("brightness",b,5,28,110,event); std::snprintf(b,sizeof b,"Звук %d",settings_.muted?0:int(settings_.volume)); button("volume",b,125,28,110,event); button("mute",settings_.muted?"Без звука":"Со звуком",5,74,110,event); button("date",settings_.date_stamp?"Дата: вкл":"Дата: выкл",125,74,110,event); const char* shakal[]{"Шакал: выкл","Шакал: 480px","Шакал: 240px","Шакал: 120px"}; button("shakal",shakal[settings_.shakal],5,120,110,event); button("clock","Задать дату",125,120,110,event); button("back","Назад",5,194,110,event); button("transfer","Передать",125,194,110,event); }
    else if(screen==UiScreen::Transfer) {
        const auto url=backend_.transfer_url(), network=backend_.wifi_qr_payload();
        if(backend_.transfer_active() && !url.empty()) {
            lv_label_set_text(lv_obj_get_child(root_,0),(qr_network_&&!network.empty())?"1. Подключите Wi-Fi":"2. Откройте фото");
            auto* white=lv_obj_create(root_); lv_obj_remove_style_all(white);
            lv_obj_clear_flag(white,LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_pos(white,38,24); lv_obj_set_size(white,164,164);
            lv_obj_set_style_bg_color(white,lv_color_white(),0); lv_obj_set_style_bg_opa(white,LV_OPA_COVER,0);
            // 20px quiet zone: at least four modules even for the shortest QR.
            auto* qr=lv_qrcode_create(white,124,lv_color_black(),lv_color_white()); lv_obj_set_pos(qr,20,20);
            const auto payload=(qr_network_&&!network.empty())?network:url;
            if(payload.size()>256 || lv_qrcode_update(qr,payload.data(),payload.size())!=LV_RES_OK) {
                lv_obj_del(white); bounded_message(root_,"Не удалось создать QR",65,60);
            } else controls_.push_back({"transfer_qr",qr});
            if(!network.empty()) { button("qr_toggle",qr_network_?"Галерея":"Wi-Fi",5,194,110,event); button("stop_transfer","Завершить",125,194,110,event); }
            else button("stop_transfer","Завершить",5,194,230,event);
        } else {
            bounded_message(root_,backend_.status().c_str(),30,105); if(!backend_.transfer_active()) { button("wifi","Wi-Fi",5,145,110,event); button("usb","USB",125,145,110,event); } button("stop_transfer","Завершить",5,194,230,event);
        }
    }
    else if(screen==UiScreen::DeleteConfirm) { text("Оригинал и его копии будут удалены.",8,50,224); button("keep","Оставить",5,194,110,event); button("confirm_delete","Удалить",125,194,110,event); }
    else if(screen==UiScreen::Clock) { char b[40]; std::snprintf(b,sizeof b,"%04d-%02d-%02d",year_,month_,day_); text(b,20,35,210); button("year","Год +",5,85,74,event); button("month","Мес +",83,85,74,event); button("day","День +",162,85,74,event); button("year_minus","Год -",5,132,74,event); button("month_minus","Мес -",83,132,74,event); button("day_minus","День -",162,132,74,event); button("clock_back","Назад",5,194,110,event); button("set_clock","Задать",125,194,110,event); }
}
void DeviceUi::refresh() { bool failed=backend_.focus_failed(); if(screen_==UiScreen::Viewfinder && failed!=last_focus_failed_) { last_focus_failed_=failed; show(UiScreen::Viewfinder); return; } if(status_) lv_label_set_text(status_,backend_.status().c_str()); if(screen_==UiScreen::Viewfinder && lv_tick_elaps(last_live_tick_)>=150) { last_live_tick_=lv_tick_get(); auto live=backend_.live_frame(); if(!live.pixels.empty()) { frame(std::move(live),28,failed?80:126); if(image_) lv_obj_move_background(image_); } } }
void DeviceUi::shutter() { if(screen_==UiScreen::Transfer) return; if(screen_!=UiScreen::Viewfinder) { selected_=0; show(UiScreen::Viewfinder); return; } backend_.capture(); refresh(); }
void DeviceUi::action(const std::string& id) {
    if(id=="unfocused") { backend_.capture_unfocused(); refresh(); }
    else if(id=="gallery") { before_=1000000; show(UiScreen::Gallery); }
    else if(id=="older") { if(!photos_.empty()) before_=photos_.back().id; show(UiScreen::Gallery); }
    else if(id.rfind("photo:",0)==0) { selected_=static_cast<uint32_t>(std::stoul(id.substr(6))); show(UiScreen::Photo); }
    else if(id=="filters"||id=="edit") { if(id=="filters") selected_=0; show(UiScreen::Filters); }
    else if(id=="settings") show(UiScreen::Settings);
    else if(id=="back") { if(screen_==UiScreen::Filters) { settings_=normalize_settings(backend_.settings()); show(selected_?UiScreen::Photo:UiScreen::Viewfinder); } else { selected_=0; show(UiScreen::Viewfinder); } }
    else if(id=="next_filter"||id=="previous_filter") { settings_.filter=static_cast<FilterId>((static_cast<int>(settings_.filter)+(id=="next_filter"?1:5))%6); show(UiScreen::Filters); }
    else if(id=="filter_done") { if(backend_.save_settings(settings_)) show(selected_?UiScreen::Photo:UiScreen::Viewfinder); else { settings_=normalize_settings(backend_.settings()); show(UiScreen::Filters); bounded_message(root_,"Не удалось сохранить",55,28); } }
    else if(id=="copy") { if(backend_.save_copy(selected_,settings_)) bounded_message(root_,"Копия сохранена",112,28); else bounded_message(root_,backend_.status().c_str(),112,28); }
    else if(id=="delete") show(UiScreen::DeleteConfirm);
    else if(id=="keep") show(UiScreen::Photo);
    else if(id=="confirm_delete") { if(backend_.remove_photo(selected_)) { before_=1000000; show(UiScreen::Gallery); } else bounded_message(root_,backend_.status().c_str(),130,32); }
    else if(id=="transfer") show(UiScreen::Transfer);
    else if(id=="wifi"||id=="usb") { if(backend_.start_transfer(id=="usb")) qr_network_=!backend_.wifi_qr_payload().empty(); show(UiScreen::Transfer); }
    else if(id=="qr_toggle") { qr_network_=!qr_network_; show(UiScreen::Transfer); }
    else if(id=="stop_transfer") { backend_.stop_transfer(); show(backend_.transfer_active()?UiScreen::Transfer:UiScreen::Settings); }
    else if(id=="clock") show(UiScreen::Clock);
    else if(id=="clock_back") show(UiScreen::Settings);
    else if(id=="year"||id=="month"||id=="day") { if(id=="year") year_=year_==2099?2020:year_+1; if(id=="month") month_=month_%12+1; if(id=="day") day_=day_%31+1; show(UiScreen::Clock); }
    else if(id=="year_minus"||id=="month_minus"||id=="day_minus") { if(id=="year_minus") year_=year_<=2020?2099:year_-1; if(id=="month_minus") month_=month_<=1?12:month_-1; if(id=="day_minus") day_=day_<=1?31:day_-1; show(UiScreen::Clock); }
    else if(id=="set_clock") { char b[32]; std::snprintf(b,sizeof b,"%04d-%02d-%02d 12:00",year_,month_,day_); if(backend_.set_datetime(b)) show(UiScreen::Settings); else bounded_message(root_,"Проверьте дату",58,22); }
    else { if(id=="brightness") settings_.brightness=settings_.brightness>=100?10:settings_.brightness+10; else if(id=="volume") settings_.volume=settings_.volume>=100?0:settings_.volume+10; else if(id=="mute") settings_.muted=!settings_.muted; else if(id=="date") { if(!settings_.date_stamp&&!backend_.date_time_valid()) { show(UiScreen::Clock); return; } settings_.date_stamp=!settings_.date_stamp; } else if(id=="shakal") settings_.shakal=(settings_.shakal+1)%4; show(UiScreen::Settings); save_settings(); }
}
}
