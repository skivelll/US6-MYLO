#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include "mylo/splash.hpp"
#include "mylo/device_ui.hpp"
#include "mylo/battery_monitor.hpp"
#include "mylo_loader.hpp"
#ifndef MYLO_UI_TEST_ONLY
#include "host_backend.hpp"
#endif
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <array>
#include <cstdio>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
using namespace mylo;
static std::array<uint16_t,240*240> pixels{};
static bool pressed=false; static int mouse_x=0,mouse_y=0;
// Optional live target: headless runs keep both null. A synchronous lv_refr_now
// must reach the window before the backend starts blocking work.
static SDL_Renderer* live_renderer=nullptr;
static SDL_Texture* live_texture=nullptr;
static void present_frame() {
    if(!live_renderer||!live_texture) return;
    SDL_UpdateTexture(live_texture,nullptr,pixels.data(),480);
    SDL_RenderClear(live_renderer); SDL_RenderCopy(live_renderer,live_texture,nullptr,nullptr);
    SDL_RenderPresent(live_renderer);
}
static bool drop_next_full=false;
static unsigned full_attempts=0,full_dropped=0;
static void flush(lv_disp_drv_t* driver,const lv_area_t* area,lv_color_t* data) {
    if(lv_disp_flush_is_last(driver)&&area->x1==0&&area->y1==0&&area->x2==239&&area->y2==239){
        ++full_attempts;
        if(drop_next_full){drop_next_full=false;++full_dropped;lv_disp_flush_ready(driver);return;}
    }
 for(int y=area->y1;y<=area->y2;++y) for(int x=area->x1;x<=area->x2;++x) { if(x>=0&&x<240&&y>=0&&y<240) pixels[y*240+x]=data->full; ++data; } const bool last=lv_disp_flush_is_last(driver); lv_disp_flush_ready(driver); if(last) present_frame(); }
static void pointer(lv_indev_drv_t*,lv_indev_data_t* data) { data->state=pressed?LV_INDEV_STATE_PRESSED:LV_INDEV_STATE_RELEASED; data->point.x=mouse_x; data->point.y=mouse_y; }
static void pump(unsigned ms) { for(unsigned elapsed=0;elapsed<ms;) { const unsigned step=std::min(5U,ms-elapsed); lv_tick_inc(step); lv_timer_handler(); elapsed+=step; } }
static void screenshot(const char* filename) { lv_refr_now(nullptr); SDL_Surface* surface=SDL_CreateRGBSurfaceFrom(pixels.data(),240,240,16,480,0xf800,0x07e0,0x001f,0); if(!surface||SDL_SaveBMP(surface,filename)) throw std::runtime_error(SDL_GetError()); SDL_FreeSurface(surface); }
class TestBackend:public UiBackend {
 public: Settings s{}; int captures=0,deletes=0,password_changes=0,wifi_join_qr_acknowledgments=0,pc_starts=0,raw_usb_starts=0; bool remove_enabled=true; bool transfer=false,usb_mode=false,clock=false,focus=false,fail_save=false,refuse_stop=false,busy=false; FilterId last_filter=FilterId::Clean; std::string extra_status; PowerStatus power{};
Settings settings() override{return s;} bool save_settings(const Settings& value) override{if(fail_save)return false;s=value;return true;}
bool capture_busy() const override{return busy;}
StorageInfo space{StorageState::Ready,12400000000ULL,32000000000ULL};
unsigned storage_queries=0;
StorageInfo storage_info() override { ++storage_queries;return space; }
PowerStatus power_status() override{return power;}
int charge_starts=0,charge_stops=0;bool refuse_charge=false;
int usb_charge_pauses=0,usb_charge_resumes=0;
bool pause_usb_charge() override {++usb_charge_pauses;if(refuse_charge)return false;power.charging_active=false;power.charge=ChargeState::Held;power.usb_charge_state=UsbChargeState::Paused;return true;}
bool resume_usb_charge() override {++usb_charge_resumes;if(refuse_charge)return false;power.charging_active=true;power.charge=ChargeState::Charging;power.usb_charge_state=UsbChargeState::Charging;return true;}
bool start_charge_test() override {++charge_starts;if(refuse_charge)return false;power.charge_test_active=true;power.charge_test_remaining_ms=1800000;power.charge_test_result=ChargeTestResult::Running;return true;}
bool stop_charge_test() override {++charge_stops;if(refuse_charge)return false;power.charge_test_active=false;power.charge_test_remaining_ms=0;power.charge_test_result=ChargeTestResult::UserStopped;return true;}
void capture() override{if(!transfer) ++captures;} bool focus_failed() override{return focus;} void capture_unfocused() override{focus=false;++captures;}
 bool has_edit(uint32_t id) override{return id==8;}
 UiFrame edit_frame(uint32_t id) override{last_view=id;return thumbnail(id);}
 std::string local_clock() override{return "19.12.2026 07:00";}
 bool demo_finder=false;
 unsigned photo_count=1,last_view=0,thumb_count=0;
std::vector<UiPhoto> photos(uint32_t before,std::size_t limit) override{
    std::vector<UiPhoto> page;
    for(unsigned i=std::min(photo_count,before-1);i>0 && page.size()<limit;--i)
        page.push_back({i,std::to_string(i)});
    return page;
}
UiFrame thumbnail(uint32_t id) override{
    ++thumb_count;
    UiFrame f;f.width=180;f.height=240;f.pixels.resize(180*240);
    // Synthetic chart with a horizon and an off-centre disc for orientation tests.
    for(int y=0;y<240;++y)for(int x=0;x<180;++x){
        auto dx=x-20-int(id*17%110),dy=y-85;
        f.pixels[y*180+x]=y>137?0x3947+((x+y*2)%55)/10:
            dx*dx+dy*dy<600?0xff76:
            static_cast<unsigned short>(((y/8+id*3)%29+3)*2048+(y/4+15)%64*32+26);
    }
    return f;
}
UiFrame preview(uint32_t id,const Settings& value) override{
    if(id) {
        last_view=id;
        auto* overlay=lv_obj_get_child(lv_scr_act(),-1);
        auto* label=lv_obj_get_child(overlay,-1);
        if(!label||!lv_obj_check_type(label,&lv_label_class))throw std::runtime_error("photo load missing feedback");
        const std::string operation=lv_label_get_text(label);
        if(operation!="Открываем фото")throw std::runtime_error("wrong photo operation");
        if(pixels[0]!=lv_color_hex(0xF8EDF2).full||std::count(pixels.begin()+190*240,pixels.end(),lv_color_hex(0x251D26).full)<10)throw std::runtime_error("overlay not flushed");
        screenshot("build/ui_photo_loading.bmp");
    }
    last_filter=value.filter;
    if(!id&&demo_finder)return thumbnail(8);
    if(id&&photo_count>1)return thumbnail(id);
    UiFrame f;f.width=180;f.height=240;f.pixels.assign(180*240,0x9cf3);return f;
}
bool start_pc() override{if(transfer)return false;++pc_starts;usb_mode=true;transfer=true;return true;}
 bool can_remove_photo() const override{return remove_enabled;}
bool save_copy(uint32_t,const Settings&) override{return false;} bool remove_photo(uint32_t) override{++deletes;return true;}
 bool start_transfer(bool use_usb) override{if(use_usb)++raw_usb_starts;if(transfer)return false;usb_mode=use_usb;transfer=true;return true;} void stop_transfer() override{if(!refuse_stop)transfer=false;} bool transfer_active() const override{return transfer;}
  bool wifi_join_qr_pending() override{return s.wifi_join_qr_pending;}
  bool acknowledge_wifi_join_qr() override{++wifi_join_qr_acknowledgments;if(fail_save)return false;s.wifi_join_qr_pending=false;return true;}
  bool change_wifi_password() override{++password_changes;if(!transfer||usb_mode)return false;s.wifi_password="NEWPASS23456";s.wifi_join_qr_pending=true;return true;}
std::string qr_url="http://192.168.4.1/";
std::string transfer_url() const override{return transfer&&!usb_mode?qr_url:"";}
std::string wifi_qr_payload() const override{return transfer&&!usb_mode?"WIFI:T:WPA;S:US6-MYLO;P:"+(s.wifi_password.empty()?std::string("test1234"):s.wifi_password)+";;":"";}
std::string status() override{if(!extra_status.empty())return extra_status;return transfer?(usb_mode?"USB: подключите кабель":"Wi-Fi MYLO / test1234"):"Готово";} bool set_datetime(const std::string&) override{clock=true;return true;} bool date_time_valid() override{return clock;}
};
static void require(bool condition,const char* message){if(!condition){std::cerr<<"SELF-TEST FAIL: "<<message<<'\n';throw std::runtime_error(message);}}
static void tap(int x,int y){mouse_x=x;mouse_y=y;pressed=true;pump(60);pressed=false;pump(60);}
static void click(DeviceUi& ui,const char* id){
    auto* object=ui.control(id);require(object,id);
    if(ui.screen()==UiScreen::Gallery&&(std::string(id)=="latest"||std::string(id).find("photo:")==0)){
        for(int i=0;i<6&&!lv_obj_has_flag(object,LV_OBJ_FLAG_CLICKABLE);++i){ui.refresh();pump(40);}
        require(lv_obj_has_flag(object,LV_OBJ_FLAG_CLICKABLE),"thumbnail displayed before click");
    }
    lv_obj_update_layout(object); lv_area_t area;lv_obj_get_coords(object,&area);tap((area.x1+area.x2)/2,(area.y1+area.y2)/2);
}

// Synthetic fixtures are exclusive to --power-demo and self-tests. The ordinary
// HostBackend never receives these values or pretends to measure a battery.
static PowerStatus power_demo_status(unsigned scenario) {
    PowerStatus status;
    if(scenario==7) return status;
    if(scenario==8) {status.control_error=true;return status;}
    status.available=status.adc_valid=status.battery_voltage_valid=status.system_voltage_valid=true;
    status.source=PowerSource::Battery;status.voltage_is_battery=true;
    status.bat_mv=3840;status.system_mv=3840;status.charge=ChargeState::Idle;status.charge_inhibited=true;
    if(scenario==2) status.bat_mv=status.system_mv=3444;
    if(scenario>=3) {
        status.source=PowerSource::Usb;status.voltage_is_battery=false;
        status.usb_voltage_valid=true;status.usb_mv=5000;status.bat_mv=4204;status.system_mv=4304;
        status.charge=ChargeState::Held;
    }
    if(scenario==4) {status.charge_inhibited=false;status.charge=ChargeState::Charging;status.charge_current_valid=true;status.charge_ma=250;}
    if(scenario==5) {status.charge_inhibited=false;status.charge=ChargeState::Complete;}
    if(scenario==6) {status.charge=ChargeState::Fault;status.faults_valid=true;status.fault_current=0x10;}
    BatteryMonitor monitor;
    // Advance logical time with valid polling intervals; do not sleep ten
    // seconds or inject Low directly, so the demo exercises real policy.
    for(std::uint32_t elapsed=0;elapsed<=10000;elapsed+=1000) monitor.update(status,elapsed);
    status.battery_warning=monitor.warning();
    status.battery_percent_valid=monitor.estimate_valid();
    status.battery_percent=monitor.estimated_percent();
    return status;
}

static void storage_ui_test(DeviceUi& ui,TestBackend& backend) {
    const auto initial=backend.space;
    auto label=[&](){return std::string(lv_label_get_text(ui.control("sd_label")));};
    ui.show(UiScreen::Gallery);pump(40);
    const std::string expected="Занято   19,6 ГБ  61%\nСвободно 12,4 ГБ  39%";
    require(label()==expected,"SD label");
    require(lv_obj_get_height(ui.control("sd_free"))==12&&lv_obj_get_height(ui.control("sd_label"))<=35,"SD header fits");
    require(lv_bar_get_value(ui.control("sd_free"))==387,"SD free fraction");
    auto calls=backend.storage_queries;
    ui.refresh();ui.refresh();pump(40);
    require(calls==backend.storage_queries,"storage not polled by display refresh");
    click(ui,"photo:1");
    require(label()==expected,"SD on open photo");
    screenshot("build/ui_sd_photo.bmp");
    backend.space.free_bytes=backend.space.total_bytes-6098556;
    ui.show(UiScreen::Photo);pump(40);
    require(label()=="Занято   6 МБ  <1%\nСвободно 31,9 ГБ  >99%","small usage not rounded away");
    screenshot("build/ui_sd_walk.bmp");
    backend.space.free_bytes=0;
    ui.show(UiScreen::Gallery);
    require(label()=="Занято   32,0 ГБ  100%\nСвободно 0 МБ  0%"&&lv_bar_get_value(ui.control("sd_free"))==0,"SD full capacity display");
    for(auto state:{StorageState::Busy,StorageState::Missing,StorageState::Blocked,StorageState::Unknown}){
        backend.space.state=state;
        ui.show(UiScreen::Gallery);
        require(lv_obj_has_flag(ui.control("sd_free"),LV_OBJ_FLAG_HIDDEN),"hide invalid capacity");
        require(label()==(state==StorageState::Busy?"\u041a\u0430\u0440\u0442\u0430 SD \u0437\u0430\u043d\u044f\u0442\u0430":state==StorageState::Missing?"\u041d\u0435\u0442 \u043a\u0430\u0440\u0442\u044b SD":state==StorageState::Blocked?"SD \u0437\u0430\u0431\u043b\u043e\u043a\u0438\u0440\u043e\u0432\u0430\u043d\u0430":"SD: \u043d\u0435\u0442 \u0434\u0430\u043d\u043d\u044b\u0445"),"SD unavailable reason");
    }
    backend.space=initial;
    ui.shutter();
    std::cout<<"PASS SD free space on gallery and photo, capacity and unavailable states\n";
}
static void gallery_ui_test(DeviceUi& ui,TestBackend& backend) {
    backend.photo_count=8;backend.thumb_count=0;
    ui.show(UiScreen::Gallery);pump(40);
    require(ui.control("photo:8")&&ui.control("photo:3")&&!ui.control("photo:2"),"six newest tiles");
    for(unsigned n=0;n<6;++n){
        ui.refresh();pump(40);
        require(backend.thumb_count==n+1,"one thumbnail per refresh");
    }
    screenshot("build/ui_camera_grid.bmp");
    click(ui,"older");require(ui.control("photo:2")&&ui.control("photo:1"),"page 2");
    click(ui,"newer");click(ui,"latest");
    require(backend.last_view==8&&!ui.control("sd_label"),"latest in full screen");
    screenshot("build/ui_camera_full.bmp");
    click(ui,"photo_area");click(ui,"variant");
    require(backend.last_view==8&&ui.control("variant"),"verified copy");
    screenshot("build/ui_variant.bmp");
    click(ui,"variant");click(ui,"photo_area");
    auto swipe=[](int start,int end){
        mouse_x=start;mouse_y=120;pressed=true;pump(60);
        mouse_x=end;pump(60);pressed=false;pump(60);
    };
    for(unsigned n=0;n<7;++n){
        swipe(200,40);require(backend.last_view==7-n,"swipe older across pages");
    }
    swipe(200,40);require(backend.last_view==1,"oldest boundary");
    swipe(40,200);swipe(40,200);require(backend.last_view==3,"swipe newer across pages");
    click(ui,"photo_area");require(ui.control("gallery")&&ui.control("sd_label"),"tap restores viewing controls");
    for(const char* id:{"gallery","fullscreen","delete"}){
        lv_area_t area{};lv_obj_get_coords(ui.control(id),&area);
        require(area.x1>=0&&area.y1>=0&&area.x2<240&&area.y2<240,"photo viewing/deletion action stays within 240x240");
    }
    for(const char* id:{"rotate","edit","copy","filters","next_filter","previous_filter","filter_done"})
        require(!ui.control(id),"photo editing actions are absent");
    click(ui,"fullscreen");
    require(!ui.control("gallery")&&!ui.control("sd_label"),"full-screen viewing action hides controls");
    click(ui,"photo_area");
    require(ui.control("gallery")&&ui.control("sd_label"),"photo tap restores viewing controls");
    click(ui,"delete");screenshot("build/ui_camera_confirm.bmp");
    mouse_x=120;mouse_y=215;pressed=true;pump(60);pressed=false;pump(60);
    require(backend.deletes==0&&ui.screen()==UiScreen::Photo,"double tap cannot delete");
    click(ui,"gallery");require(ui.control("photo:3"),"return to selected page");
    backend.remove_enabled=false;click(ui,"photo:3");
    require(!ui.control("delete"),"camera-gated deletion stays hidden");
    backend.remove_enabled=true;backend.photo_count=1;ui.shutter();
    std::cout<<"PASS thumbnail grid, paging, full-screen gestures, view/delete-only photo screen\n";
}
static lv_area_t bounds(DeviceUi& ui,const char* id) {
    auto* obj=ui.control(id); require(obj,id); lv_obj_update_layout(obj);
    lv_area_t rect{}; lv_obj_get_coords(obj,&rect); return rect;
}
static void wifi_qr_layout_test(DeviceUi& ui,TestBackend& backend) {
    require(!ui.control("change_wifi_password")&&!ui.control("confirm_wifi_password")&&!ui.control("cancel_wifi_password"),"no password control on either QR page");
    unsigned buttons=0;
    auto* root=lv_scr_act();
    for(unsigned n=0;n<lv_obj_get_child_cnt(root);++n){
        auto* child=lv_obj_get_child(root,n);
        if(lv_obj_check_type(child,&lv_btn_class)) {
            ++buttons;
            require(child==ui.control("qr_toggle")||child==ui.control("stop_transfer"),"only the two visible QR buttons");
        }
    }
    require(buttons==2,"exact QR action count");
    const auto heading=ui.control("wifi_qr_heading")!=nullptr;
    const auto password=backend.s.wifi_password;
    const auto network=backend.wifi_qr_payload();
    for(int x:{158,196,234})for(int y:{115,136,156}){
        tap(x,y);
        require(backend.password_changes==0&&backend.s.wifi_password==password&&backend.wifi_qr_payload()==network&&
                ui.control("transfer_qr")&&(ui.control("wifi_qr_heading")!=nullptr)==heading,"every former password target is inert");
    }
    auto check=[](lv_area_t a){require(a.x1>=5&&a.y1>=0&&a.x2<=234&&a.y2<=235,"Wi-Fi control fits 240x240 with margin");};
    auto button=[&](const char* id){
        const auto hit=bounds(ui,id);
        check(hit);
        require(lv_obj_has_flag(ui.control(id),LV_OBJ_FLAG_CLICKABLE)&&hit.y2-hit.y1+1>=42,"full touch target");
        auto* label=lv_obj_get_child(ui.control(id),0);
        lv_area_t text{}; lv_obj_get_coords(label,&text);
        require(text.x1>=hit.x1&&text.x2<=hit.x2&&text.y1>=hit.y1&&text.y2<=hit.y2,"button label fits");
        return hit;
    };
    const auto qr=bounds(ui,"transfer_qr"), toggle=button("qr_toggle"), finish=button("stop_transfer");
    auto* white=lv_obj_get_parent(ui.control("transfer_qr"));
    lv_area_t square{}; lv_obj_get_coords(white,&square); check(square);
    require(qr.x2-qr.x1+1==108&&qr.y2-qr.y1+1==108,"QR canvas resolution unchanged");
    require(qr.x1-square.x1==18&&qr.y1-square.y1==18&&square.x2-qr.x2==18&&square.y2-qr.y2==18,"white quiet zone unchanged");
    require(square.x1==48&&square.x2==191&&square.y2+16<toggle.y1&&square.y2+16<finish.y1,"QR centered with a clear margin to both controls");
    require(toggle.x2+8<finish.x1&&toggle.x2-toggle.x1+1>=110&&finish.x2-finish.x1+1>=110,"wide controls safely separated");
    lv_refr_now(nullptr);
    const auto white_px=lv_color_white().full;
    for(int y=square.y1;y<=square.y2;++y)for(int x=square.x1;x<=square.x2;++x)
        if(x<qr.x1||x>qr.x2||y<qr.y1||y>qr.y2)require(pixels[y*240+x]==white_px,"quiet zone is white in framebuffer");
}
static std::vector<uint16_t> transfer_qr_pixels(DeviceUi& ui) {
    const auto qr=bounds(ui,"transfer_qr");
    lv_refr_now(nullptr);
    std::vector<uint16_t> result;
    for(int y=qr.y1;y<=qr.y2;++y)
        for(int x=qr.x1;x<=qr.x2;++x)result.push_back(pixels[y*240+x]);
    return result;
}
static void transfer_ui_test(DeviceUi& ui,TestBackend& backend) {
    const auto captures=backend.captures;
    backend.s.wifi_password="test1234";
    const auto initial_password=backend.s.wifi_password;
    ui.show(UiScreen::Transfer);
    click(ui,"wifi");
    wifi_qr_layout_test(ui,backend);
    click(ui,"stop_transfer");
    ui.show(UiScreen::Transfer);
    require(ui.control("pc")&&ui.control("wifi")&&!ui.control("direct_card")&&!ui.control("more_transfer"),"transfer offers only PC and Wi-Fi, no raw SD");
    tap(180,164); // previously the More/USB disk position, now Wi-Fi (or idle), never raw SD.
    require(backend.raw_usb_starts==0,"former card-menu coordinate cannot activate raw SD");
    if(backend.transfer_active())click(ui,"stop_transfer");
    ui.show(UiScreen::Transfer);
    click(ui,"pc");
    require(backend.pc_starts==1&&backend.raw_usb_starts==0&&backend.transfer_active()&&backend.usb_mode,"PC USB transfer active without raw SD");
    require(!ui.control("transfer_qr"),"USB must never show a Wi-Fi QR");
    require(!ui.control("wifi")&&!ui.control("pc")&&!ui.control("more_transfer"),"active USB has no mode-switch buttons");
    screenshot("build/ui_usb_transfer.bmp");
    ui.shutter();require(backend.captures==captures,"USB blocks shutter");
    backend.refuse_stop=true;click(ui,"stop_transfer");
    require(backend.transfer_active()&&ui.screen()==UiScreen::Transfer,"refused stop stays transfer screen");
    ui.shutter();require(backend.captures==captures,"refused stop keeps shutter locked");
    backend.refuse_stop=false;click(ui,"stop_transfer");
    require(!backend.transfer&&ui.screen()==UiScreen::Settings,"successful stop exits transfer");
    backend.s.wifi_join_qr_pending=true;
    backend.fail_save=true;
    click(ui,"transfer");click(ui,"wifi");
    require(ui.control("transfer_qr")&&ui.control("stop_transfer")&&ui.control("wifi_qr_heading"),"new credential starts at Wi-Fi QR with heading and exit");
    wifi_qr_layout_test(ui,backend);
    require(backend.s.wifi_join_qr_pending&&backend.wifi_join_qr_acknowledgments==1,"failed marker persistence keeps Wi-Fi QR pending");
    const auto join_payload_pixels=transfer_qr_pixels(ui);
    backend.fail_save=false;
    ui.show_transfer();
    require(!backend.s.wifi_join_qr_pending&&backend.wifi_join_qr_acknowledgments==2,"presenting Wi-Fi QR acknowledges the pending marker");
    click(ui,"qr_toggle");require(ui.control("transfer_qr")&&!ui.control("wifi_qr_heading"),"pending credential can switch to gallery QR");
    wifi_qr_layout_test(ui,backend);
    click(ui,"qr_toggle");require(ui.control("wifi_qr_heading"),"Wi-Fi QR toggle returns to join QR");
    wifi_qr_layout_test(ui,backend);
    const auto join_finish=bounds(ui,"stop_transfer");tap((join_finish.x1+join_finish.x2)/2,join_finish.y2-3);
    require(!backend.transfer&&ui.screen()==UiScreen::Settings,"stop initial Wi-Fi session near Finish lower edge");
    click(ui,"transfer");click(ui,"wifi");
    require(ui.control("transfer_qr")&&ui.control("qr_toggle")&&ui.control("wifi_qr_heading"),"routine Wi-Fi session starts at network QR");
    require(!backend.s.wifi_join_qr_pending&&backend.wifi_join_qr_acknowledgments==2,"routine network QR does not rewrite an acknowledged marker");
    require(transfer_qr_pixels(ui)==join_payload_pixels,"routine network QR renders the same join payload");
    wifi_qr_layout_test(ui,backend);
    require(std::string(lv_label_get_text(lv_obj_get_child(ui.control("qr_toggle"),0)))=="Галерея","network QR offers Gallery next");
    click(ui,"qr_toggle");
    require(ui.control("transfer_qr")&&!ui.control("wifi_qr_heading"),"routine Wi-Fi session switches to gallery URL QR");
    require(transfer_qr_pixels(ui)!=join_payload_pixels,"gallery URL QR differs from network credential QR");
    wifi_qr_layout_test(ui,backend);
    const auto toggle=bounds(ui,"qr_toggle");
    const auto finish_before=bounds(ui,"stop_transfer");
    tap((toggle.x2+finish_before.x1)/2,(toggle.y1+toggle.y2)/2);
    require(backend.password_changes==0&&ui.control("transfer_qr")&&backend.transfer_active(),"tap in the control gap changes nothing");
    mouse_x=(toggle.x1+toggle.x2)/2;mouse_y=(toggle.y1+toggle.y2)/2;pressed=true;pump(60);
    mouse_x=196;mouse_y=136;pump(60);pressed=false;pump(60);
    require(backend.password_changes==0&&ui.control("transfer_qr")&&!ui.control("wifi_qr_heading"),"sliding from QR switch into former password area changes nothing");
    require(std::string(lv_label_get_text(lv_obj_get_child(ui.control("qr_toggle"),0)))=="Показать\nWi-Fi","gallery QR offers explicit Wi-Fi toggle");
    screenshot("build/ui_qr_gallery.bmp");
    click(ui,"qr_toggle");require(ui.control("transfer_qr")&&ui.control("wifi_qr_heading"),"network QR visible after explicit toggle");
    wifi_qr_layout_test(ui,backend);
    require(backend.wifi_qr_payload()=="WIFI:T:WPA;S:US6-MYLO;P:test1234;;","protected Wi-Fi QR credential unchanged");
    require(transfer_qr_pixels(ui)==join_payload_pixels&&backend.wifi_join_qr_acknowledgments==2,"toggle back restores join QR without marker rewrite");
    screenshot("build/ui_qr_wifi.bmp");
    backend.qr_url="http://127.0.0.1:54321/?token=0123456789abcdef0123456789abcdef";
    click(ui,"qr_toggle");require(ui.control("transfer_qr")&&!ui.control("wifi_qr_heading"),"authenticated gallery QR visible");
    wifi_qr_layout_test(ui,backend);
    screenshot("build/ui_qr_token.bmp");
    ui.shutter();require(backend.captures==captures,"transfer blocks shutter");
    const auto finish=bounds(ui,"stop_transfer");
    tap((finish.x1+finish.x2)/2,finish.y2-3);
    require(!backend.transfer&&ui.screen()==UiScreen::Settings,"bottom edge of Finish is tappable");
    click(ui,"transfer");click(ui,"wifi");
    require(ui.control("wifi_qr_heading")&&transfer_qr_pixels(ui)==join_payload_pixels,"another Wi-Fi session starts at network QR after gallery exit");
    backend.refuse_stop=true;click(ui,"stop_transfer");
    require(backend.transfer_active()&&ui.screen()==UiScreen::Transfer&&ui.control("transfer_qr")&&ui.control("stop_transfer"),"refused Wi-Fi end stays on QR screen");
    wifi_qr_layout_test(ui,backend);
    backend.refuse_stop=false;click(ui,"stop_transfer");
    require(!backend.transfer_active()&&ui.screen()==UiScreen::Settings,"Finish remains usable after refused Wi-Fi stop");
    require(backend.password_changes==0&&backend.settings().wifi_password==initial_password,"UI never rotates the protected AP password");
    require(backend.raw_usb_starts==0,"no raw media starts across the normal UI");
    std::cout<<"PASS both Wi-Fi QR layouts, quiet zone, full Finish coordinates, no visible or tappable password action on either page, PC USB without raw SD\n";
}
static void menu_present_recovery_test(DeviceUi& ui,TestBackend& backend) {
    // Full double buffer and full_refresh match the firmware scheduling.
    ui.show(UiScreen::Timer);pump(120);
    const auto stale=pixels;
    const auto initial=full_attempts;
    drop_next_full=true;
    ui.show(UiScreen::Settings);pump(120);
    require(full_attempts==initial+1&&full_dropped==1&&pixels==stale&&ui.control("mute"),"one complete Settings frame dropped; scene changed but displayed frame is old");
    ui.refresh();pump(30);
    require(full_attempts==initial+1&&pixels==stale,"retry not premature");
    pump(110);ui.refresh();pump(70);
    require(full_attempts==initial+2&&pixels!=stale,"one deferred full Settings redraw repairs missed presentation");
    const auto recovered=pixels;
    require(!ui.control("local_clock")&&!ui.control("clock"),"date and clock stay absent");
    for(unsigned i=0;i<20;++i){pump(150);ui.refresh();pump(40);}
    require(full_attempts==initial+2&&pixels==recovered,"idle Settings has no continuous repaint");
    screenshot("build/ui_settings_recovered.bmp");

    // Leave before retry is due. The old Settings redraw must not leak.
    ui.show(UiScreen::Settings);pump(60);
    ui.show(UiScreen::Timer);pump(70);
    const auto timer_present=full_attempts;
    for(unsigned i=0;i<4;++i){pump(150);ui.refresh();pump(70);}
    require(full_attempts==timer_present&&pixels==stale,"leaving Settings cancels its retry");

    // Re-entry creates a fresh, independently bounded opportunity.
    drop_next_full=true;
    ui.show(UiScreen::Settings);pump(100);
    const auto reopened=full_attempts;
    require(pixels==stale&&full_dropped==2,"reopened Settings first frame was dropped");
    pump(160);ui.refresh();pump(70);
    require(full_attempts==reopened+1&&pixels==recovered,"re-entry re-arms a single retry");
    require(!backend.clock,"no wall clock mutation");
    std::cout<<"PASS missed full Settings presentation, single deferred redraw, no continuous redraw, navigation cancels pending retry\n";
}
static void date_free_ui_test(DeviceUi& ui,TestBackend& backend) {
    ui.show(UiScreen::Settings);pump(1200);ui.refresh();
    require(!ui.control("local_clock")&&!ui.control("clock")&&!ui.control("date_stamp"),"no date or clock control");
    auto* root=lv_scr_act();
    for(unsigned i=0;i<lv_obj_get_child_cnt(root);++i){
        auto* child=lv_obj_get_child(root,i);
        if(!lv_obj_check_type(child,&lv_label_class))continue;
        const std::string label=lv_label_get_text(child);
        require(label.find("Дата")==label.npos&&label.find("Часы")==label.npos&&label.find("19.12.2026")==label.npos,"no visible calendar/clock label");
    }
    require(std::string(lv_label_get_text(lv_obj_get_child(root,0)))=="Настройки","stable Settings title");
    require(ui.control("mute")&&ui.control("timer")&&ui.control("power")&&ui.control("transfer"),"normal controls retained");
    screenshot("build/ui_settings_no_date.bmp");
    click(ui,"mute");require(!backend.s.date_stamp&&!backend.clock,"save cannot reactivate date or clock");
    std::cout<<"PASS LCD date-free settings and stable heading\n";
}
static void power_ui_test(DeviceUi& ui,TestBackend& backend) {
    ui.show(UiScreen::Viewfinder);
    storage_ui_test(ui,backend);
    gallery_ui_test(ui,backend);
    ui.show(UiScreen::Filters);pump(80);
    screenshot("build/ui_filter_spacing.bmp");
    const auto filter=backend.s.filter;
    for(int x:{30,210}){
        mouse_x=x;mouse_y=170;pressed=true;pump(60);pressed=false;pump(60);
        require(ui.screen()==UiScreen::Filters,"gap must not exit filters");
        mouse_y=120;pressed=true;pump(60);mouse_y=214;pump(60);pressed=false;pump(60);
        require(ui.screen()==UiScreen::Filters,"sliding from arrow must not exit");
    }
    click(ui,"next_filter");click(ui,"back");
    require(ui.screen()==UiScreen::Viewfinder&&backend.s.filter==filter,"back discards filter");
    auto hidden=[&](){return lv_obj_has_flag(ui.control("settings"),LV_OBJ_FLAG_HIDDEN);};
    require(hidden(),"finder starts clean");
    pump(60);
      const auto portrait_pixels=std::count(pixels.begin()+40*240,pixels.end(),uint16_t(0x9cf3));
      require(portrait_pixels>=180*200-2000&&portrait_pixels<=180*200,"portrait frame remains visible below persistent power chips");
     require(pixels[30]==0x9cf3&&pixels[239*240+209]==0x9cf3&&pixels[29]!=0x9cf3&&pixels[210]!=0x9cf3,"centered without crop");
     require(std::string(lv_label_get_text(ui.control("power_header")))=="--%"&&!lv_obj_has_flag(ui.control("power_header"),LV_OBJ_FLAG_HIDDEN),"unknown estimate has persistent placeholder");
     require(lv_obj_has_flag(ui.control("power_usb_badge"),LV_OBJ_FLAG_HIDDEN),"USB badge hidden when source is unknown");
      lv_area_t percent_chip_area,usb_chip_area;lv_obj_get_coords(ui.control("power_header"),&percent_chip_area);lv_obj_get_coords(ui.control("power_usb_badge"),&usb_chip_area);
      require(percent_chip_area.x1>=0&&percent_chip_area.x2<240&&usb_chip_area.x1>=0&&usb_chip_area.x2<240,"power chips stay within viewfinder width");
      require(percent_chip_area.x2<usb_chip_area.x1,"percentage and USB chips do not overlap");
      require(lv_obj_get_width(ui.control("power_header"))<=60,"compact power indicator leaves the image clear");
    click(ui,"finder");ui.shutter();
    require(hidden()&&backend.captures==1,"one shutter with open panel");
    backend.captures=0;
    mouse_x=200;mouse_y=210;pressed=true;pump(120);
    require(hidden(),"press does not open menu under finger");
    pressed=false;pump(60);
    require(!hidden()&&ui.screen()==UiScreen::Viewfinder,"release reveals panel only");
    auto sound_text=[&](){return std::string(lv_label_get_text(lv_obj_get_child(ui.control("quick_sound"),0)));};
    require(sound_text()=="Звук: вкл","sound reports current state");
    for(const char* id:{"quick_sound","filters","gallery","settings"}){
        lv_area_t area;lv_obj_get_coords(ui.control(id),&area);
        require(area.y1>=120&&area.y2<240&&area.y2-area.y1+1>=42,"bottom half touch targets");
    }
    click(ui,"quick_sound");require(backend.s.muted,"quick mute");
    require(sound_text()=="Звук: выкл","mute status changed");
    click(ui,"quick_sound");require(!backend.s.muted&&backend.s.volume==50,"restore volume");
    click(ui,"finder");require(hidden(),"tap away dismisses");
    click(ui,"finder");pump(4100);ui.refresh();require(hidden(),"idle panel times out");
    click(ui,"finder");mouse_x=200;mouse_y=210;pressed=true;pump(4200);ui.refresh();
    require(!hidden(),"touch holds panel");
    mouse_x=100;mouse_y=100;pump(100);pressed=false;pump(60);
    require(ui.screen()==UiScreen::Viewfinder,"drag off cancels menu");
    if(hidden())click(ui,"finder");
    mouse_x=200;mouse_y=210;pressed=true;pump(60);mouse_x=30;pump(80);pressed=false;pump(60);
    require(ui.screen()==UiScreen::Viewfinder&&!hidden(),"drag across two buttons cannot activate either");
    backend.extra_status="Нет карты SD";ui.refresh();click(ui,"finder");pump(3000);ui.refresh();
    require(lv_obj_has_flag(ui.control("status"),LV_OBJ_FLAG_HIDDEN)&&!lv_obj_has_flag(ui.control("no_sd"),LV_OBJ_FLAG_HIDDEN),"no SD collapses to margin badge");
    backend.extra_status.clear();click(ui,"finder");
    click(ui,"settings");
    for(const char* id:{"brightness","volume","date","shakal"})require(!ui.control(id),"shooting settings are read only");
    const char* buttons[]{"mute","timer","power","transfer","back"};
    for(std::size_t i=0;i<5;++i) {
        lv_area_t a; lv_obj_get_coords(ui.control(buttons[i]),&a);
        require(a.x1>=0&&a.x2<240&&a.y1>=24&&a.y2<240&&a.y2-a.y1+1>=40,"settings touch target bounds");
        for(std::size_t j=0;j<i;++j) {lv_area_t b;lv_obj_get_coords(ui.control(buttons[j]),&b);
            require(a.x2<b.x1||b.x2<a.x1||a.y2<b.y1||b.y2<a.y1,"settings targets do not overlap");}
    }
    click(ui,"power");require(ui.screen()==UiScreen::Power,"power navigation");
    require(std::string(lv_label_get_text(ui.control("power_bat"))).find("нет данных")!=std::string::npos,"unknown battery stays unknown");
     backend.power.available=backend.power.adc_valid=true;backend.power.source=PowerSource::Usb;backend.power.charge=ChargeState::Held;
    backend.power.charge_inhibited=true;backend.power.battery_voltage_valid=true;backend.power.bat_mv=4204;
    backend.power.usb_voltage_valid=true;backend.power.usb_mv=4900;
    auto* label=ui.control("power_bat");auto* parent=lv_obj_get_parent(label);const auto children=lv_obj_get_child_cnt(parent);
    ui.refresh();pump(20);
    require(ui.control("power_bat")==label&&lv_obj_get_child_cnt(parent)==children,"power refresh keeps existing objects");
    require(std::string(lv_label_get_text(label)).find("Вход BAT: 4.20")!=std::string::npos,"USB reading labels BAT node");
    require(std::string(lv_label_get_text(ui.control("power_note"))).find("OFF")!=std::string::npos,"USB reading warns about OFF path");
    require(std::string(lv_label_get_text(ui.control("power_charge")))==power_charge_text(ChargeState::Held),"charge hold visible");
    screenshot("build/ui_power_usb.bmp");
     backend.power.source=PowerSource::Battery;backend.power.voltage_is_battery=true;backend.power.bat_mv=3890;
     backend.power.battery_percent_valid=true;backend.power.battery_percent=55;
    backend.power.usb_voltage_valid=false;ui.refresh();pump(20);
    require(std::string(lv_label_get_text(label)).find("АКБ: 3.89")!=std::string::npos,"battery-only voltage shown");
    screenshot("build/ui_power_battery.bmp");
    click(ui,"power_back");require(ui.screen()==UiScreen::Settings,"power returns to settings");click(ui,"back");
     require(std::string(lv_label_get_text(ui.control("power_header")))=="~55%","battery percentage header");
     screenshot("build/ui_power_header.bmp");backend.power.source=PowerSource::Usb;backend.power.voltage_is_battery=false;ui.refresh();
     require(std::string(lv_label_get_text(ui.control("power_header")))=="~55%","valid USB BAT-node estimate stays visible");
     require(std::string(lv_label_get_text(ui.control("power_usb_badge")))=="USB","separate USB badge state");
     require(!lv_obj_has_flag(ui.control("power_header"),LV_OBJ_FLAG_HIDDEN)&&!lv_obj_has_flag(ui.control("power_usb_badge"),LV_OBJ_FLAG_HIDDEN),"both indicators remain on bare finder");
     click(ui,"finder");pump(4100);ui.refresh();
     require(hidden()&&!lv_obj_has_flag(ui.control("power_header"),LV_OBJ_FLAG_HIDDEN)&&!lv_obj_has_flag(ui.control("power_usb_badge"),LV_OBJ_FLAG_HIDDEN),"both indicators survive panel timeout");
     backend.power.charging_active=true;ui.refresh();
     require(std::string(lv_label_get_text(ui.control("power_usb_badge")))=="USB","USB badge independent of charging state");
     backend.power.charging_active=false;
     backend.power.source=PowerSource::Battery;backend.power.voltage_is_battery=true;ui.refresh();
     require(!lv_obj_has_flag(ui.control("power_header"),LV_OBJ_FLAG_HIDDEN)&&lv_obj_has_flag(ui.control("power_usb_badge"),LV_OBJ_FLAG_HIDDEN),"percentage persists while USB badge hides after removal");
    backend.extra_status="Запись на SD";backend.busy=true;ui.refresh();pump(60);
    const auto frozen=pixels;
    pump(3000);ui.refresh();pump(60);
    require(pixels==frozen&&!ui.control("capture_loader"),"no animated stripe while recording");
    require(!lv_obj_has_flag(ui.control("status"),LV_OBJ_FLAG_HIDDEN),"recording remains visible during slow SD");
    screenshot("build/ui_writing.bmp");
    backend.busy=false;backend.extra_status="Сохранено";ui.refresh();pump(50);
    require(std::string(lv_label_get_text(ui.control("status")))=="Сохранено","recording clears on completion");
    pump(950);ui.refresh();pump(50);
    require(lv_obj_has_flag(ui.control("status"),LV_OBJ_FLAG_HIDDEN),"saved clears without input");
    screenshot("build/ui_after_capture.bmp");
    backend.extra_status.clear();
     backend.power.available=false;ui.refresh();require(std::string(lv_label_get_text(ui.control("power_header")))=="--%","stale header cleared");
    ui.show(UiScreen::Power);pump(20);
    require(std::string(lv_label_get_text(ui.control("power_bat"))).find("нет данных")!=std::string::npos,"lost telemetry clears old voltage");
    screenshot("build/ui_power_unknown.bmp");backend.power.control_error=true;ui.refresh();pump(20);
    require(std::string(lv_label_get_text(ui.control("power_charge")))=="Запрет заряда не проверен","unverified charge inhibit explicit");
    require(std::string(lv_label_get_text(ui.control("power_note"))).find("Отключите USB")!=std::string::npos,"charge control failure requests USB disconnect");
    screenshot("build/ui_power_control_error.bmp");ui.show(UiScreen::Viewfinder);pump(20);
     require(std::string(lv_label_get_text(ui.control("power_header")))=="--%","control failure invalidates estimate");
    backend.power=power_demo_status(2);require(backend.power.battery_warning==BatteryWarning::Low,"demo qualifies sustained low via monitor");
    ui.show(UiScreen::Power);ui.refresh();pump(20);
    require(std::string(lv_label_get_text(ui.control("power_note"))).find("Низкое напряжение")!=std::string::npos,"low voltage advisory visible");
    screenshot("build/ui_power_low.bmp");
    ui.show(UiScreen::Viewfinder);ui.refresh();pump(20);
    require(lv_obj_get_style_text_color(ui.control("power_header"),LV_PART_MAIN).full==lv_color_hex(0xFFB84D).full,"low header highlighted");
    backend.extra_status="Ошибка записи";ui.refresh();pump(20);
    const std::string capture_error=lv_label_get_text(ui.control("status"));
    // LV_LABEL_LONG_DOT owns a mutable display buffer and may abbreviate it.
    // Check the visible error, rather than demanding its unabridged source.
    std::cout<<"POWER advisory capture status: "<<capture_error<<'\n';
    require(capture_error.find("Ошибка")==0,"battery advisory preserves capture status");backend.extra_status.clear();
    screenshot("build/ui_power_low_header.bmp");
    backend.power=power_demo_status(1);ui.refresh();
    require(lv_obj_get_style_text_color(ui.control("power_header"),LV_PART_MAIN).full==lv_color_hex(0xF8EDF2).full,"normal header clears warning color");
     require(std::string(lv_label_get_text(ui.control("power_header")))=="~65%","approximate battery header from monitor");
    screenshot("build/ui_power_percent_header.bmp");
    ui.show(UiScreen::Power);ui.refresh();pump(20);
     require(std::string(lv_label_get_text(ui.control("power_bat"))).find("~65%")!=std::string::npos,"power page shows estimate with voltage");
    require(std::string(lv_label_get_text(ui.control("power_note"))).find("Оценка по напряжению")!=std::string::npos,"percentage has explicit estimate note");
    screenshot("build/ui_power_percent.bmp");
    backend.power.battery_percent=100;ui.show(UiScreen::Viewfinder);ui.refresh();pump(20);
    require(std::string(lv_label_get_text(ui.control("power_header")))=="~100%","full estimate remains approximate");
    auto* percent_label=ui.control("power_header");lv_obj_update_layout(percent_label);lv_point_t percent_size{};
    lv_txt_get_size(&percent_size,lv_label_get_text(percent_label),lv_obj_get_style_text_font(percent_label,LV_PART_MAIN),0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
    std::cout<<"POWER percent header width: "<<percent_size.x<<" / "<<lv_obj_get_width(percent_label)<<'\n';
    require(percent_size.x<=lv_obj_get_width(percent_label),"100 percent fits header");
    screenshot("build/ui_power_percent_full.bmp");
      backend.power.source=PowerSource::Usb;backend.power.voltage_is_battery=false;ui.refresh();
       require(std::string(lv_label_get_text(ui.control("power_header")))=="~100%","USB estimate uses fresh BAT-node voltage");
       require(std::string(lv_label_get_text(ui.control("power_usb_badge")))=="USB","USB badge remains distinct from estimate");
       lv_obj_get_coords(ui.control("power_header"),&percent_chip_area);lv_obj_get_coords(ui.control("power_usb_badge"),&usb_chip_area);
      lv_obj_update_layout(ui.control("power_header"));lv_point_t full_percent_size{};
      lv_txt_get_size(&full_percent_size,lv_label_get_text(ui.control("power_header")),lv_obj_get_style_text_font(ui.control("power_header"),LV_PART_MAIN),0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
      require(full_percent_size.x<=lv_obj_get_width(ui.control("power_header")),"100 percent fits its chip beside USB");
      require(percent_chip_area.x2<usb_chip_area.x1&&usb_chip_area.x2<240,"100 percent and USB chips do not overlap or exceed screen");
       ui.show(UiScreen::Power);ui.refresh();
      require(std::string(lv_label_get_text(ui.control("power_bat"))).find("Вход BAT: ")!=std::string::npos,"power page shows USB BAT voltage without cell estimate");
      backend.power=power_demo_status(1);backend.power.available=false;ui.show(UiScreen::Viewfinder);ui.refresh();
     require(std::string(lv_label_get_text(ui.control("power_header")))=="--%","stale telemetry clears estimate");
     backend.power=power_demo_status(1);backend.power.adc_valid=false;ui.show(UiScreen::Viewfinder);ui.refresh();
     require(std::string(lv_label_get_text(ui.control("power_header")))=="--%","nonfresh ADC suppresses remembered percentage");
    ui.show(UiScreen::Power);backend.power=power_demo_status(6);ui.refresh();pump(20);
    require(std::string(lv_label_get_text(ui.control("power_charge")))==power_charge_text(ChargeState::Fault),"fault outranks hold");
    require(std::string(lv_label_get_text(ui.control("power_note"))).find("Ошибка зарядника")!=std::string::npos,"fault note outranks profile notice");
    backend.power.battery_percent_valid=true;backend.power.battery_percent=55;
    backend.power.source=PowerSource::Battery;backend.power.voltage_is_battery=true;backend.power.usb_voltage_valid=false;ui.refresh();
    require(std::string(lv_label_get_text(ui.control("power_bat"))).find('%')==std::string::npos,"current fault suppresses stale percentage");
    ui.show(UiScreen::Viewfinder);ui.refresh();
     require(std::string(lv_label_get_text(ui.control("power_header")))=="--%","current fault invalidates estimate");
    ui.show(UiScreen::Power);ui.refresh();
    screenshot("build/ui_power_fault.bmp");
    backend.power=power_demo_status(4);ui.refresh();pump(20);
    require(std::string(lv_label_get_text(ui.control("power_charge"))).find("Ток: 250 мА")!=std::string::npos,"valid measured charging current shown");
    screenshot("build/ui_power_charging.bmp");backend.power.charge_current_valid=false;ui.refresh();
    require(std::string(lv_label_get_text(ui.control("power_charge"))).find("Ток:")==std::string::npos,"invalid current cleared");
    backend.power=power_demo_status(2);ui.refresh();backend.power={};ui.refresh();
    require(std::string(lv_label_get_text(ui.control("power_note")))=="Измерения недоступны.","stale telemetry clears low advisory");
    require(lv_obj_get_style_text_color(ui.control("power_bat"),LV_PART_MAIN).full==lv_color_hex(0x251D26).full,"stale telemetry clears low color");
    backend.power=power_demo_status(3);backend.power.bat_mv=3864;
    ui.show(UiScreen::Power);click(ui,"charge");
    require(ui.screen()==UiScreen::Charge,"charge page navigation");
    require(backend.charge_starts==0&&!backend.power.charge_test_active,"opening charge page never starts charging");
    require(std::string(lv_label_get_text(ui.control("charge_bat"))).find("Вход BAT")==0,"USB charge voltage is controller BAT node");
    require(std::string(lv_label_get_text(ui.control("charge_current"))).find("128")==std::string::npos,"configured limit is never measured current");
    require(std::string(lv_label_get_text(ui.control("charge_time"))).find("128")!=std::string::npos,"profile limit separately labelled");
    for(const char* id:{"charge_toggle","charge_back"}) {
        lv_area_t area;lv_obj_get_coords(ui.control(id),&area);
        require(area.y1>=194&&area.y2<240&&lv_obj_get_height(ui.control(id))>=40,"charge buttons stay within screen");
    }
    screenshot("build/ui_charge_ready.bmp");click(ui,"charge_toggle");
    require(backend.charge_starts==1&&backend.power.charge_test_active,"explicit start invokes backend once");
    backend.power.charge=ChargeState::Charging;backend.power.adc_valid=true;backend.power.charge_current_valid=true;backend.power.charge_ma=100;
    backend.power.charge_test_remaining_ms=119001;ui.refresh();pump(20);
    require(std::string(lv_label_get_text(ui.control("charge_current"))).find("100 мА")!=std::string::npos,"actual current shown separately from128mA limit");
    require(std::string(lv_label_get_text(ui.control("charge_time"))).find("02:00")!=std::string::npos,"remaining seconds round up");
    backend.power.charge_test_remaining_ms=1799999;ui.refresh();pump(20);
    require(std::string(lv_label_get_text(ui.control("charge_time"))).find("30:00")!=std::string::npos,"long charge countdown minutes");
    backend.power.charge_test_remaining_ms=1001;ui.refresh();pump(20);
    require(std::string(lv_label_get_text(ui.control("charge_time"))).find("00:02")!=std::string::npos,"final partial second rounds up");
    screenshot("build/ui_charge_running.bmp");click(ui,"charge_back");
    require(ui.screen()==UiScreen::Power&&backend.power.charge_test_active&&backend.charge_stops==0,"leaving charge screen does not extend or stop backend trial");
    click(ui,"charge");require(backend.charge_starts==1,"reopening active trial never restarts timeout");
    const auto hold_charge_button=[&] {
        lv_area_t area;lv_obj_get_coords(ui.control("charge_toggle"),&area);
        mouse_x=(area.x1+area.x2)/2;mouse_y=(area.y1+area.y2)/2;pressed=true;pump(60);
    };
    const auto starts_before_expiry=backend.charge_starts,stops_before_expiry=backend.charge_stops;
    hold_charge_button();backend.power.charge_test_active=false;backend.power.charge_test_result=ChargeTestResult::Expired;backend.power.charge=ChargeState::Held;ui.refresh();
    pressed=false;pump(60);
    require(backend.charge_starts==starts_before_expiry&&backend.charge_stops==stops_before_expiry,"held Stop release after expiry cannot start a new trial");
    hold_charge_button();backend.power.charge_test_active=true;backend.power.charge_test_result=ChargeTestResult::Running;backend.power.charge=ChargeState::Charging;ui.refresh();
    pressed=false;pump(60);
    require(backend.charge_starts==starts_before_expiry&&backend.charge_stops==stops_before_expiry,"held Start release after external start cannot stop the trial");
    backend.power.charge_current_valid=false;ui.refresh();
    require(std::string(lv_label_get_text(ui.control("charge_current"))).find("100")==std::string::npos,"stale current disappears");
    click(ui,"charge_toggle");require(backend.charge_stops==1&&!backend.power.charge_test_active,"stop invokes backend once");
    backend.refuse_charge=true;click(ui,"charge_toggle");
    require(!backend.power.charge_test_active,"declined start cannot mark active");
    require(std::string(lv_label_get_text(ui.control("charge_note"))).find("отклонено")!=std::string::npos,"declined action visible");
    screenshot("build/ui_charge_declined.bmp");
    backend.power.charge_test_result=ChargeTestResult::Expired;backend.power.charge=ChargeState::Held;ui.refresh();
    require(std::string(lv_label_get_text(ui.control("charge_note"))).find(charge_test_result_text(ChargeTestResult::Expired))==0,"expired backend result supersedes prior declined action");
    const auto attempts=backend.charge_starts;ui.refresh();require(backend.charge_starts==attempts,"expired refresh never auto starts");
    screenshot("build/ui_charge_expired.bmp");backend.power.charge_test_result=ChargeTestResult::Completed;backend.power.charge=ChargeState::Complete;ui.refresh();
    require(std::string(lv_label_get_text(ui.control("charge_phase")))==power_charge_text(ChargeState::Complete),"completion is charger status");
    require(std::string(lv_label_get_text(ui.control("charge_note"))).find("не полный заряд")!=std::string::npos,"trial completion is not100percent");
    screenshot("build/ui_charge_completed.bmp");backend.power.control_error=true;ui.refresh();
    require(std::string(lv_label_get_text(ui.control("charge_note"))).find("Отключите USB")==0,"failed charge hold requests USBoff withoutJSTchanges");
    screenshot("build/ui_charge_control_error.bmp");backend.refuse_charge=false;
    backend.power=power_demo_status(1);backend.power.automatic_charge_enabled=true;
      backend.power.usb_charge_state=UsbChargeState::Waiting;ui.show(UiScreen::Settings);click(ui,"power");
     require(std::string(lv_label_get_text(ui.control("charge_bat"))).find("~65%")!=std::string::npos,"unified battery percentage");
    screenshot("build/ui_usb_charge_battery.bmp");
    backend.power=power_demo_status(3);backend.power.bat_mv=3984;backend.power.automatic_charge_enabled=true;
    ui.refresh();pump(30);
    require(std::string(lv_label_get_text(ui.control("charge_source"))).find("5.00")!=std::string::npos,"USB voltage on same page");
    require(std::string(lv_label_get_text(ui.control("charge_bat"))).find('%')==std::string::npos,"USB clears battery estimate");
    backend.power.usb_charge_state=UsbChargeState::Waiting;ui.show(UiScreen::Settings);click(ui,"power");
    require(ui.screen()==UiScreen::Charge&&!ui.control("charge"),"one automatic power screen");
    require(backend.usb_charge_resumes==0&&backend.usb_charge_pauses==0,"opening automatic page never controls charging");
    require(std::string(lv_label_get_text(lv_obj_get_child(lv_obj_get_parent(ui.control("charge_source")),0)))=="Питание","normal charge page title");
      require(std::string(lv_label_get_text(ui.control("charge_phase")))=="Ожидает USB","waiting state visible");
      require(lv_obj_has_state(ui.control("charge_toggle"),LV_STATE_DISABLED),"noUSB control disabled");
    screenshot("build/ui_usb_charge_waiting.bmp");
      backend.power.usb_charge_state=UsbChargeState::Preparing;ui.refresh();
    require(std::string(lv_label_get_text(ui.control("charge_phase")))=="Проверка питания","preparing state visible");
      backend.power.usb_charge_state=UsbChargeState::Charging;backend.power.charging_active=true;backend.power.charge=ChargeState::Charging;
    backend.power.charge_current_valid=true;backend.power.charge_ma=100;ui.refresh();pump(20);
    require(std::string(lv_label_get_text(ui.control("charge_time"))).find("128 мА / 4.096 В")!=std::string::npos,"automatic profile not time countdown");
    require(std::string(lv_label_get_text(ui.control("charge_current"))).find("100 мА")!=std::string::npos,"automatic measured current distinct from configured128mA");
      require(std::string(lv_label_get_text(ui.control("charge_note"))).find("BOOT")!=std::string::npos,"screenoff charging instruction");
    screenshot("build/ui_usb_charge_running.bmp");
    for(int i=0;i<3;++i) {
        click(ui,"charge_back");require(ui.screen()==UiScreen::Settings,"back goes directly to settings");
        click(ui,"power");
        require(backend.power.charging_active&&backend.usb_charge_pauses==0&&backend.usb_charge_resumes==0,"navigation preserves USB charging");
    }
     click(ui,"charge_toggle");require(backend.usb_charge_pauses==1&&!backend.power.charging_active,"normal charge pause invoked");
     require(std::string(lv_label_get_text(ui.control("charge_phase")))=="Заряд на паузе","paused state visible");
     ui.show(UiScreen::Viewfinder);ui.refresh();
     require(!lv_obj_has_flag(ui.control("power_usb_badge"),LV_OBJ_FLAG_HIDDEN)&&std::string(lv_label_get_text(ui.control("power_usb_badge")))=="USB","USB badge persists while charging is paused");
     ui.show(UiScreen::Charge);ui.refresh();
     screenshot("build/ui_usb_charge_paused.bmp");
    click(ui,"charge_back");click(ui,"power");
    require(!backend.power.charging_active&&backend.usb_charge_pauses==1&&backend.usb_charge_resumes==0,"navigation preserves pause");
    backend.refuse_charge=true;click(ui,"charge_toggle");
    require(backend.usb_charge_resumes==1&&!backend.power.charging_active,"declined resume stays paused");
    require(std::string(lv_label_get_text(ui.control("charge_note"))).find("отклонено")!=std::string::npos,"declined normal resume visible");
    backend.refuse_charge=false;click(ui,"charge_toggle");require(backend.usb_charge_resumes==2&&backend.power.charging_active,"explicit normal resume invoked");
     hold_charge_button();backend.power.usb_charge_state=UsbChargeState::Complete;backend.power.charging_active=false;backend.power.charge=ChargeState::Held;ui.refresh();pressed=false;pump(60);
    require(backend.usb_charge_pauses==1&&backend.usb_charge_resumes==2,"held pause release after completion never restarts automatic charge");
    require(std::string(lv_label_get_text(ui.control("charge_phase"))).find("4.096")!=std::string::npos,"completion names configured target");
     require(std::string(lv_label_get_text(ui.control("charge_note"))).find("не 100%")!=std::string::npos,"limited target completion not100percent");
     ui.show(UiScreen::Viewfinder);ui.refresh();
     require(std::string(lv_label_get_text(ui.control("power_header")))=="Аккумулятор заряжен","verified USB completion replaces percentage");
     require(!lv_obj_has_flag(ui.control("power_usb_badge"),LV_OBJ_FLAG_HIDDEN),"completion keeps USB badge");
     lv_obj_update_layout(ui.control("power_header"));lv_point_t completion_size{};
     lv_txt_get_size(&completion_size,lv_label_get_text(ui.control("power_header")),lv_obj_get_style_text_font(ui.control("power_header"),LV_PART_MAIN),0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
     require(completion_size.x<=lv_obj_get_width(ui.control("power_header")),"completion message fits header chip");
     screenshot("build/ui_usb_charge_completed.bmp");
     const auto completed_power=backend.power;
     backend.power.control_error=true;ui.refresh();
     require(std::string(lv_label_get_text(ui.control("power_header")))=="--%","control error suppresses completion message");
     backend.power=completed_power;
      backend.power.source=PowerSource::Battery;backend.power.voltage_is_battery=true;backend.power.usb_voltage_valid=false;backend.power.bat_mv=3840;backend.power.battery_percent=55;ui.refresh();
      require(std::string(lv_label_get_text(ui.control("power_header")))=="~55%","battery estimate returns after USB removal");
     require(lv_obj_has_flag(ui.control("power_usb_badge"),LV_OBJ_FLAG_HIDDEN),"USB badge disappears on unplug even if completion is still latched");
     backend.power=completed_power;ui.show(UiScreen::Charge);ui.refresh();
     backend.power.usb_charge_state=UsbChargeState::Fault;ui.refresh();
    require(std::string(lv_label_get_text(ui.control("charge_phase")))=="Ошибка зарядки","latched normal fault visible even with verified hold");
    screenshot("build/ui_usb_charge_fault.bmp");
    backend.power.usb_charge_state=UsbChargeState::TimedOut;ui.refresh();
    require(std::string(lv_label_get_text(ui.control("charge_phase")))=="Истекло время заряда","normal timeout distinct from completed");
    ui.show(UiScreen::Power);pump(20);ui.refresh();pump(20);
    require(std::string(lv_label_get_text(ui.control("power_charge")))=="Истекло время заряда","power page retains normal timeout");
    require(std::string(lv_label_get_text(ui.control("power_note"))).find("Автоповтора нет")!=std::string::npos,"power page retains latched policy fault notice");
    ui.show(UiScreen::Viewfinder);ui.refresh();
     require(std::string(lv_label_get_text(ui.control("power_header")))=="--%","latched charge fault invalidates percentage");
     require(std::string(lv_label_get_text(ui.control("power_usb_badge")))=="USB"&&!lv_obj_has_flag(ui.control("power_usb_badge"),LV_OBJ_FLAG_HIDDEN),"latched charge fault retains USB badge");
    ui.show(UiScreen::Charge);pump(20);
    backend.power.usb_charge_state=UsbChargeState::Paused;backend.power.charge_current_valid=false;ui.refresh();
    require(std::string(lv_label_get_text(ui.control("charge_current"))).find("100 мА")==std::string::npos,"paused stale current cleared");
    backend.power.charge_test_active=true;backend.power.charge_test_remaining_ms=120000;ui.refresh();pump(20);ui.refresh();
    require(std::string(lv_label_get_text(ui.control("charge_time"))).find("02:00")!=std::string::npos,"explicit diagnostic takes priority over automatic capability");
    const auto diagnostic_stops=backend.charge_stops,automatic_pauses=backend.usb_charge_pauses;
    click(ui,"charge_toggle");
    require(backend.charge_stops==diagnostic_stops+1&&backend.usb_charge_pauses==automatic_pauses,"active diagnostic uses diagnostic stop API");
    backend.power={};ui.show(UiScreen::Viewfinder);pump(20);
    std::cout<<"PASS power UI: unknown, USB/BAT distinction, charge hold, live refresh and touch bounds\n";
}

static int power_demo(bool snapshots) {
    TestBackend backend;DeviceUi ui(backend);ui.create();
    SDL_Window* window=nullptr;SDL_Renderer* renderer=nullptr;SDL_Texture* texture=nullptr;
    const char* names[]{"", "1 battery", "2 sustained low", "3 USB hold", "4 charging", "5 complete", "6 fault", "7 no data", "8 control error"};
    if(!snapshots) {
        window=SDL_CreateWindow("US6:MYLO — SYNTHETIC POWER DEMO | keys 1–8, Esc to close",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,720,720,SDL_WINDOW_SHOWN);
        if(!window) throw std::runtime_error(SDL_GetError());
        renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);if(!renderer) throw std::runtime_error(SDL_GetError());
        texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGB565,SDL_TEXTUREACCESS_STREAMING,240,240);if(!texture) throw std::runtime_error(SDL_GetError());
        live_renderer=renderer;live_texture=texture;
    }
    const auto select=[&](unsigned scenario) {
        backend.power=power_demo_status(scenario);ui.show(UiScreen::Power);
        auto* root=lv_obj_get_parent(ui.control("power_source"));
        lv_label_set_text(lv_obj_get_child(root,0),"СИМУЛЯЦИЯ ПИТАНИЯ");
        ui.refresh();pump(20);
        std::cout<<"SYNTHETIC "<<names[scenario]<<"; no hardware measurements or charger changes\n";
    };
    if(snapshots) {
        for(unsigned scenario=1;scenario<=8;++scenario) {
            select(scenario);const auto name="build/ui_power_demo_"+std::to_string(scenario)+".bmp";screenshot(name.c_str());
        }
    } else {
        std::cout<<"SYNTHETIC power demo: 1 battery, 2 low, 3 USB hold, 4 charging, 5 complete, 6 fault, 7 missing, 8 control error; Esc closes\n";
        select(1);bool running=true;auto previous=SDL_GetTicks();
        while(running) {
            SDL_Event event;
            while(SDL_PollEvent(&event)) {
                if(event.type==SDL_QUIT) running=false;
                if(event.type==SDL_KEYDOWN&&!event.key.repeat) {
                    const auto key=event.key.keysym.sym;if(key==SDLK_ESCAPE) running=false;
                    if(key>=SDLK_1&&key<=SDLK_8) select(static_cast<unsigned>(key-SDLK_0));
                }
            }
            const auto now=SDL_GetTicks();lv_tick_inc(now-previous);previous=now;
            ui.refresh();lv_timer_handler();present_frame();SDL_Delay(5);
        }
    }
    live_texture=nullptr;live_renderer=nullptr;
    if(texture)SDL_DestroyTexture(texture);if(renderer)SDL_DestroyRenderer(renderer);if(window)SDL_DestroyWindow(window);
    return 0;
}

static void presentation_test() {
    // A software SDL surface verifies that synchronous LVGL refresh presents
    // immediately, without an outer event-loop iteration (busy overlay path).
    auto* surface=SDL_CreateRGBSurfaceWithFormat(0,240,240,16,SDL_PIXELFORMAT_RGB565);
    require(surface,"presentation test surface");
    auto* renderer=SDL_CreateSoftwareRenderer(surface); require(renderer,"presentation test renderer");
    auto* texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGB565,SDL_TEXTUREACCESS_STREAMING,240,240);
    require(texture,"presentation test texture");
    live_renderer=renderer; live_texture=texture;
    auto* panel=lv_obj_create(lv_scr_act()); lv_obj_remove_style_all(panel);
    lv_obj_set_pos(panel,0,0); lv_obj_set_size(panel,240,240);
    lv_obj_set_style_bg_color(panel,lv_color_hex(0xf8edf2),0); lv_obj_set_style_bg_opa(panel,LV_OPA_COVER,0);
    lv_refr_now(nullptr);
    const auto presented=static_cast<uint16_t*>(surface->pixels)[120*(surface->pitch/2)+120];
    const bool visible=presented==lv_color_hex(0xf8edf2).full;
    live_texture=nullptr; live_renderer=nullptr;
    SDL_DestroyTexture(texture); SDL_DestroyRenderer(renderer); SDL_FreeSurface(surface); lv_obj_del(panel);
    require(visible,"synchronous LVGL refresh reaches SDL before event loop");
    std::cout<<"PASS synchronous busy-frame presentation to SDL software surface\n";
}
static void loader_tests() {
    const auto initial=lv_anim_count_running();
    auto* parent=lv_obj_create(lv_scr_act()); lv_obj_remove_style_all(parent); lv_obj_set_size(parent,240,240);
    for(bool large:{false,true}) {
        auto* loader=create_loader(parent,large); lv_obj_set_pos(loader,10,20); pump(100);
        require(lv_obj_get_width(loader)==(large?204:44),"loader width");
        require(lv_obj_get_height(loader)==(large?154:22),"loader height");
        lv_refr_now(nullptr); const auto first=pixels;
        pump(1600); lv_refr_now(nullptr); require(pixels!=first,"loader changes rendered pixels");
        auto* state=static_cast<loader_detail::State*>(lv_obj_get_user_data(loader));
        require(state->phase>350&&state->phase<650,"loader consumes cigar through cycle");
        pump(2300); require(state->phase<150,"loader replaces cigar on repeat");
        lv_obj_del(loader); pump(50);
        require(lv_anim_count_running()==initial,"loader deletes animation with object");
    }
    for(int n=0;n<8;++n) create_loader(parent,(n%2)==0);
    lv_obj_del(parent); pump(100);
    require(lv_anim_count_running()==initial,"parent deletion cancels all loader animations");
    std::cout<<"PASS loaders: changing framebuffer, cycle reset, bounds and deletion lifecycle\n";
}
static void identity_screen(DeviceUi& ui,int mode) {
    ui.show(mode==4?UiScreen::Viewfinder:UiScreen::Settings);
    if(mode==1||mode==4) return;
    if(mode==2) {
        auto* overlay=lv_obj_create(lv_scr_act()); lv_obj_remove_style_all(overlay);
        lv_obj_set_pos(overlay,0,0); lv_obj_set_size(overlay,240,240);
        lv_obj_set_style_bg_color(overlay,lv_color_hex(0xf8edf2),0);
        lv_obj_set_style_bg_opa(overlay,LV_OPA_COVER,0);
        lv_obj_clear_flag(overlay,LV_OBJ_FLAG_SCROLLABLE);
        auto* title=lv_label_create(overlay); lv_label_set_text(title,"US6:MYLO"); lv_obj_set_pos(title,8,8);
        auto* loader=create_loader(overlay,true); lv_obj_set_pos(loader,18,36);
        auto* text=lv_label_create(overlay); lv_label_set_text(text,"Читаем карту");
        lv_obj_set_width(text,224); lv_obj_set_style_text_align(text,LV_TEXT_ALIGN_CENTER,0); lv_obj_set_pos(text,8,202);
    } else {
        auto* loader=create_loader(lv_scr_act(),false); lv_obj_set_pos(loader,190,168);
        auto* text=lv_label_create(lv_scr_act()); lv_label_set_text(text,"Сохраняем настройки"); lv_obj_set_pos(text,6,172);
    }
}
static void identity_sequence(DeviceUi& ui,int mode,const char* prefix) {
    identity_screen(ui,mode); pump(20);
    for(int index=0;index<40;++index) {
        char filename[96];
        std::snprintf(filename,sizeof(filename),"build/identity_%s_frame_%02d.bmp",prefix,index);
        screenshot(filename); pump(96);
    }
}
static int identity_preview(bool snapshots) {
    TestBackend backend; DeviceUi ui(backend); ui.create();
    if(snapshots) {
        identity_screen(ui,1); pump(100); screenshot("build/identity_menu.bmp");
        identity_screen(ui,4); pump(100); screenshot("build/identity_viewfinder.bmp");
        identity_screen(ui,2); pump(100); screenshot("build/identity_large_start.bmp");
        pump(1600); screenshot("build/identity_large_middle.bmp");
        pump(1600); screenshot("build/identity_large_end.bmp");
        pump(700); screenshot("build/identity_large_repeat.bmp");
        identity_screen(ui,3); pump(100); screenshot("build/identity_small_start.bmp");
        pump(1600); screenshot("build/identity_small_middle.bmp");
        pump(1600); screenshot("build/identity_small_end.bmp");
        identity_sequence(ui,2,"large"); identity_sequence(ui,3,"small");
        std::cout<<"PASS identity snapshots: build/identity_*.bmp\n"; return 0;
    }
    identity_screen(ui,1);
    std::cout<<"Identity preview: 1 menu, 2 full-screen loader, 3 small loader, 4 viewfinder; mouse navigates, Space shutter, Esc exits. Loader screens are demonstrations.\n";
    auto* window=SDL_CreateWindow("US6:MYLO | 1 Menu  2 Cat  3 Cigar  4 Camera",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,720,720,SDL_WINDOW_SHOWN);
    if(!window) throw std::runtime_error(SDL_GetError());
    auto* renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE); if(!renderer) throw std::runtime_error(SDL_GetError());
    auto* texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGB565,SDL_TEXTUREACCESS_STREAMING,240,240); if(!texture) throw std::runtime_error(SDL_GetError());
    live_renderer=renderer; live_texture=texture;
    bool running=true; uint32_t previous=SDL_GetTicks(); int mode=1;
    while(running) {
        SDL_Event event;
        while(SDL_PollEvent(&event)) {
            if(event.type==SDL_QUIT) running=false;
            if(event.type==SDL_KEYDOWN&&!event.key.repeat) {
                auto key=event.key.keysym.sym;
                if(key==SDLK_ESCAPE) running=false;
                if(key>=SDLK_1&&key<=SDLK_4) { pressed=false; mode=int(key-SDLK_0); identity_screen(ui,mode); }
                if(key==SDLK_SPACE&&(mode==1||mode==4)) ui.shutter();
            }
            if(mode==1||mode==4) {
                if(event.type==SDL_MOUSEBUTTONDOWN||event.type==SDL_MOUSEBUTTONUP) pressed=event.type==SDL_MOUSEBUTTONDOWN;
                if(event.type==SDL_MOUSEMOTION||event.type==SDL_MOUSEBUTTONDOWN||event.type==SDL_MOUSEBUTTONUP) {
                    int x,y; SDL_GetMouseState(&x,&y); mouse_x=x/3; mouse_y=y/3;
                }
            }
        }
        const auto now=SDL_GetTicks(); lv_tick_inc(now-previous); previous=now;
        if(mode==1||mode==4) ui.refresh();
        lv_timer_handler(); SDL_UpdateTexture(texture,nullptr,pixels.data(),480);
        SDL_RenderClear(renderer); SDL_RenderCopy(renderer,texture,nullptr,nullptr); SDL_RenderPresent(renderer); SDL_Delay(5);
    }
    live_texture=nullptr; live_renderer=nullptr; SDL_DestroyTexture(texture); SDL_DestroyRenderer(renderer); SDL_DestroyWindow(window); return 0;
}

static unsigned startup_frame(const char* path,std::array<uint16_t,240*240>& frame){
    std::ifstream f(std::filesystem::u8path(path),std::ios::binary|std::ios::ate);
    if(!f||f.tellg()!=static_cast<std::streamoff>(splash::size))return 0;
    std::vector<std::uint8_t> bytes(splash::size);
    f.seekg(0);
    if(!f.read(reinterpret_cast<char*>(bytes.data()),bytes.size()))return 0;
    return splash::decode(bytes.data(),bytes.size(),frame.data(),frame.size());
}
int main(int argc,char** argv){try {
if(argc==4&&std::string(argv[1])=="--check-splash"){
    auto ms=startup_frame(argv[2],pixels);
    if(!ms){std::cout<<"Factory fallback\n";return 2;}
    auto* surface=SDL_CreateRGBSurfaceFrom(pixels.data(),240,240,16,480,0xf800,0x07e0,0x001f,0);
    if(!surface||SDL_SaveBMP(surface,argv[3]))throw std::runtime_error(SDL_GetError());
    SDL_FreeSurface(surface);std::cout<<"MYS1 "<<ms<<" ms\n";return 0;
}
const bool tests=argc>1&&std::string(argv[1])=="--self-test";
const bool transfer_only=argc>1&&std::string(argv[1])=="--transfer-test";
const bool date_only=argc>1&&std::string(argv[1])=="--date-test";
const bool menu_present_only=argc>1&&std::string(argv[1])=="--menu-present-test";
const bool snapshot=argc==4&&std::string(argv[1])=="--snapshot";
const bool identity=argc>1&&std::string(argv[1])=="--identity-preview";
const bool identity_snapshots=argc>1&&std::string(argv[1])=="--identity-snapshot";
const bool power_demo_live=argc>1&&std::string(argv[1])=="--power-demo";
const bool power_demo_snapshots=argc>1&&std::string(argv[1])=="--power-demo-snapshot";
SDL_SetMainReady();
if(SDL_Init((tests||transfer_only||date_only||menu_present_only||snapshot||identity_snapshots||power_demo_snapshots)?0:SDL_INIT_VIDEO)!=0)throw std::runtime_error(SDL_GetError());
lv_init(); static std::array<lv_color_t,240*20> buffer;
static std::array<lv_color_t,240*240> full_a,full_b;
static lv_disp_draw_buf_t draw;
if(menu_present_only)lv_disp_draw_buf_init(&draw,full_a.data(),full_b.data(),full_a.size());
else lv_disp_draw_buf_init(&draw,buffer.data(),nullptr,buffer.size());
static lv_disp_drv_t display;lv_disp_drv_init(&display);display.hor_res=240;display.ver_res=240;display.flush_cb=flush;display.draw_buf=&draw;
display.full_refresh=menu_present_only;lv_disp_drv_register(&display);static lv_indev_drv_t input;lv_indev_drv_init(&input);input.type=LV_INDEV_TYPE_POINTER;input.read_cb=pointer;lv_indev_drv_register(&input);
if(identity||identity_snapshots) return identity_preview(identity_snapshots);
if(power_demo_live||power_demo_snapshots) return power_demo(power_demo_snapshots);
if(menu_present_only){TestBackend backend;DeviceUi ui(backend);ui.create();menu_present_recovery_test(ui,backend);return 0;}
if(date_only){TestBackend backend;backend.s.date_stamp=true;DeviceUi ui(backend);ui.create();date_free_ui_test(ui,backend);return 0;}
if(transfer_only){TestBackend backend;DeviceUi ui(backend);ui.create();transfer_ui_test(ui,backend);return 0;}
if(tests) { presentation_test(); loader_tests(); }
if(tests){TestBackend backend;DeviceUi ui(backend);ui.create();power_ui_test(ui,backend);pump(100);const auto before_busy=lv_anim_count_running();backend.busy=true;ui.refresh();pump(50);require(!ui.control("capture_loader")&&!lv_obj_has_flag(ui.control("status"),LV_OBJ_FLAG_HIDDEN),"capture has static feedback");ui.shutter();require(backend.captures==0,"busy capture blocks second shutter");backend.busy=false;ui.refresh();pump(50);require(!ui.control("capture_loader"),"completed capture removes small loader");backend.busy=true;ui.refresh();ui.show(UiScreen::Settings);pump(50);require(!ui.control("capture_loader")&&lv_anim_count_running()==before_busy,"screen switch destroys capture loader");backend.busy=false;ui.show(UiScreen::Viewfinder);pump(100);backend.extra_status="Готово / батарея: нет данных. Очень длинное сообщение об ошибке карты памяти и дополнительных подробностях.";ui.refresh();pump(30);require(ui.control("status"),"status semantic control");lv_area_t status_area;lv_obj_get_coords(ui.control("status"),&status_area);require(status_area.y1>=108&&status_area.y2<146,"long status stays above navigation");screenshot("build/ui_long_status.bmp");backend.focus=true;ui.refresh();pump(30);lv_obj_get_coords(ui.control("status"),&status_area);lv_area_t unfocused_area;lv_obj_get_coords(ui.control("unfocused"),&unfocused_area);require(status_area.y1>=108&&status_area.y2<unfocused_area.y1,"focus error status stays above unfocused button");screenshot("build/ui_focus_failed.bmp");backend.focus=false;backend.extra_status.clear();ui.refresh();pump(30);screenshot("build/ui_viewfinder.bmp");click(ui,"finder");click(ui,"filters");require(ui.screen()==UiScreen::Filters,"filter navigation");click(ui,"next_filter");screenshot("build/ui_filter.bmp");click(ui,"filter_done");require(backend.s.filter==FilterId::WarmMemory,"filter persistence");click(ui,"finder");click(ui,"filters");click(ui,"next_filter");click(ui,"back");require(backend.last_filter==backend.s.filter,"cancel filter rolls back preview");click(ui,"finder");click(ui,"filters");click(ui,"next_filter");backend.fail_save=true;click(ui,"filter_done");require(backend.last_filter==backend.s.filter,"failed filter commit rolls back");backend.fail_save=false;click(ui,"back");click(ui,"finder");click(ui,"settings");click(ui,"mute");require(backend.s.muted,"mute persistence");backend.fail_save=true;click(ui,"mute");require(backend.s.muted,"failed mute stays persisted value");require(std::string(lv_label_get_text(lv_obj_get_child(ui.control("mute"),0)))=="Звук: выкл","failed mute label rolls back");backend.fail_save=false;click(ui,"mute");screenshot("build/ui_settings.bmp");click(ui,"back");ui.shutter();require(backend.captures==1,"shutter");click(ui,"finder");click(ui,"gallery");click(ui,"photo:1");for(const char* id:{"rotate","edit","copy"})require(!ui.control(id),"camera photo has no edit action");click(ui,"delete");click(ui,"keep");require(backend.deletes==0,"cancel delete");click(ui,"delete");click(ui,"confirm_delete");require(backend.deletes==1,"confirm delete");ui.shutter();click(ui,"finder");click(ui,"settings");
    transfer_ui_test(ui,backend);
    require(!ui.control("clock")&&!ui.control("local_clock"),"camera has no clock UI");
    screenshot("build/ui_menu.bmp");
    backend.demo_finder=true;
    backend.power.available=true;backend.power.source=PowerSource::Usb;
    backend.power.adc_valid=true;backend.power.battery_voltage_valid=true;
    backend.power.battery_percent_valid=true;backend.power.battery_percent=72;
    backend.power.charge=ChargeState::Held;backend.power.control_error=false;
    for(unsigned seconds:{2u,3u,5u,10u,15u,30u}){
        click(ui,"timer");require(ui.screen()==UiScreen::Timer,"timer menu");
        screenshot("build/ui_timer.bmp");
        click(ui,("delay:"+std::to_string(seconds)).c_str());
        int prior=backend.captures;
        ui.shutter();pump(seconds*1000-1);ui.refresh();
        require(backend.captures==prior,"no early capture");
        screenshot("build/ui_countdown.bmp");
        if(seconds==3){
            ui.shutter();pump(4000);ui.refresh();
            require(backend.captures==prior,"IO17 cancels");
        }else{
            pump(1);ui.refresh();pump(500);ui.refresh();
            require(backend.captures==prior+1,"one delayed capture");
        }
        ui.shutter();require(backend.captures==prior+(seconds==3?1:2),"one-shot reset");
        click(ui,"finder");click(ui,"settings");
    }
    click(ui,"timer");click(ui,"delay:5");
    int prior=backend.captures;
    ui.shutter();ui.cancel_timer();pump(5100);ui.refresh();
    require(backend.captures==prior,"sleep cancels timer");
    screenshot("build/ui_m01_finder.bmp");
    click(ui,"finder");screenshot("build/ui_m01_panel.bmp");
    click(ui,"settings");click(ui,"timer");click(ui,"delay:0");
    require(!backend.clock&&!backend.s.date_stamp,"timer preserves clock");
    std::cout<<"PASS six timer delays, cancel, once and reset\n";
    backend.captures=1;backend.focus=true;ui.refresh();click(ui,"unfocused");require(backend.captures==2&&!backend.focus,"explicit unfocused shot");std::cout<<"PASS LVGL pointer input: navigation, persistence, capture, preview, delete confirmation, transfer lock\n";return 0;}
if(argc<3){std::cerr<<"Usage: mylo_simulator <card-directory> <source.jpg>\n       mylo_simulator --self-test\n";return 2;}
#ifndef MYLO_UI_TEST_ONLY
auto backend=create_backend(argv[snapshot?2:1],argv[snapshot?3:2]); DeviceUi ui(*backend);ui.create();
if(snapshot) { pump(100); screenshot("build/ui_real_viewfinder.bmp"); click(ui,"finder"); screenshot("build/ui_real_panel.bmp");ui.shutter(); click(ui,"finder");click(ui,"filters"); click(ui,"next_filter"); screenshot("build/ui_real_filter.bmp"); click(ui,"filter_done"); click(ui,"finder");click(ui,"gallery"); auto photos=backend->photos(); require(!photos.empty(),"snapshot capture"); for(int k=0;k<6;k++){ui.refresh();pump(60);} screenshot("build/ui_real_gallery.bmp"); click(ui,"latest"); screenshot("build/ui_real_full.bmp"); click(ui,"photo_area");click(ui,"gallery"); click(ui,("photo:"+std::to_string(photos.front().id)).c_str()); screenshot("build/ui_real_photo.bmp"); ui.shutter(); click(ui,"finder");click(ui,"settings"); const auto muted=backend->settings().muted; click(ui,"mute"); require(backend->settings().muted!=muted,"real snapshot settings save"); screenshot("build/ui_real_settings.bmp"); click(ui,"transfer"); click(ui,"wifi"); require(ui.control("transfer_qr"),"real snapshot gallery QR"); screenshot("build/ui_real_transfer.bmp"); click(ui,"stop_transfer"); require(!backend->transfer_active(),"real snapshot transfer stopped"); std::cout<<"PASS actual backend snapshots\n"; return 0; }
SDL_Window* window=SDL_CreateWindow("US6:MYLO — simulator (Space: shutter)",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,720,720,SDL_WINDOW_SHOWN);if(!window)throw std::runtime_error(SDL_GetError());SDL_Renderer* renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);if(!renderer)throw std::runtime_error(SDL_GetError());SDL_Texture* texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGB565,SDL_TEXTUREACCESS_STREAMING,240,240);if(!texture)throw std::runtime_error(SDL_GetError());
const char* custom=std::getenv("MYLO_SPLASH");
std::array<uint16_t,240*240> artwork{};
unsigned duration=startup_frame(custom?custom:"mylo.mys",artwork);
lv_obj_t* cover=nullptr;
if(!duration){
    duration=750;
    cover=lv_obj_create(lv_layer_top());lv_obj_remove_style_all(cover);
    lv_obj_set_size(cover,240,240);lv_obj_set_style_bg_color(cover,lv_color_hex(0xf8edf2),0);
    lv_obj_set_style_bg_opa(cover,LV_OPA_COVER,0);
    auto* cat=create_loader(cover,true);lv_obj_set_pos(cat,18,24);
    auto* title=lv_label_create(cover);lv_label_set_text(title,"US6:MYLO");
    lv_obj_align(title,LV_ALIGN_BOTTOM_MID,0,-28);
}
bool running=true,showing=true;
uint32_t previous=SDL_GetTicks(),start=previous;
while(running){
    SDL_Event event;
    while(SDL_PollEvent(&event)){
        if(event.type==SDL_QUIT)running=false;
        if(event.type==SDL_MOUSEBUTTONDOWN||event.type==SDL_MOUSEBUTTONUP){
            pressed=event.type==SDL_MOUSEBUTTONDOWN;
            if(pressed&&showing)duration=0;
        }
        if(event.type==SDL_MOUSEMOTION||event.type==SDL_MOUSEBUTTONDOWN||event.type==SDL_MOUSEBUTTONUP){
            int x,y;SDL_GetMouseState(&x,&y);mouse_x=x/3;mouse_y=y/3;
        }
        if(event.type==SDL_KEYDOWN&&event.key.keysym.sym==SDLK_SPACE&&!event.key.repeat){
            duration=0;ui.shutter();
        }
    }
    const uint32_t now=SDL_GetTicks();lv_tick_inc(now-previous);previous=now;
    if(showing&&now-start>=duration){
        if(cover){lv_obj_del(cover);cover=nullptr;}
        showing=false;live_renderer=renderer;live_texture=texture;
    }
    ui.refresh();lv_timer_handler();
    SDL_UpdateTexture(texture,nullptr,showing&&!cover?artwork.data():pixels.data(),480);
    SDL_RenderClear(renderer);SDL_RenderCopy(renderer,texture,nullptr,nullptr);
    SDL_RenderPresent(renderer);SDL_Delay(5);
}
live_texture=nullptr;live_renderer=nullptr;
SDL_DestroyTexture(texture);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(window);return 0;
return 0;
#endif
return 2;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
