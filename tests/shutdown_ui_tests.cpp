// Production DeviceUi with real LVGL 8.3, full 240x240 RGB565 framebuffer,
// real pointer press/release, and a synthetic backend. No device I/O.
#include "mylo/device_ui.hpp"
#include "mylo/power_policy.hpp"
#include "mylo/boot_button.hpp"
#include "mylo/shutter_button.hpp"
#include "mylo/wake_ui_state.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
using namespace mylo;
constexpr unsigned side=240,N=side*side;
static std::array<lv_color_t,N> a,b;
static std::array<uint16_t,N> panel;
static unsigned invalid=0, failures=0;
static bool pressed=false;
static lv_point_t finger{};
static lv_indev_t* input=nullptr;
static void check(bool result,const char* name) {
    std::printf("%s %s\n",result?"PASS":"FAIL",name);
    failures+=!result;
}
static void flush(lv_disp_drv_t* d,const lv_area_t* area,lv_color_t* p) {
    if(!lv_disp_flush_is_last(d)||p!=d->draw_buf->buf_act||
       area->x1!=0||area->y1!=0||area->x2!=239||area->y2!=239)++invalid;
    else for(unsigned i=0;i<N;++i)panel[i]=p[i].full;
    lv_disp_flush_ready(d);
}
static void pointer(lv_indev_drv_t*,lv_indev_data_t* d) {
    d->point=finger;d->state=pressed?LV_INDEV_STATE_PRESSED:LV_INDEV_STATE_RELEASED;
}
static void sample(int x,int y,bool down,unsigned dt=20) {
    finger={lv_coord_t(x),lv_coord_t(y)};pressed=down;
    lv_tick_inc(dt);lv_indev_read_timer_cb(input->driver->read_timer);
}
static lv_area_t bounds(lv_obj_t* o) {
    lv_obj_update_layout(o);lv_area_t p{};lv_obj_get_coords(o,&p);return p;
}
static bool tap(DeviceUi& ui,const char* id) {
    auto* o=ui.control(id);if(!o)return false;
    const auto p=bounds(o);
    const int x=(p.x1+p.x2)/2,y=(p.y1+p.y2)/2;
    sample(x,y,true);sample(x,y,false);return true;
}
static bool overlap(lv_area_t a,lv_area_t b) {
    return a.x1<=b.x2&&a.x2>=b.x1&&a.y1<=b.y2&&a.y2>=b.y1;
}
static void capture_frame(const char* name) {
    lv_refr_now(nullptr);
    std::ofstream out(name,std::ios::binary);
    out<<"P6\n240 240\n255\n";
    for(auto raw:panel) {
        lv_color_t c{};c.full=raw;
        const unsigned r=LV_COLOR_GET_R(c),g=LV_COLOR_GET_G(c),b=LV_COLOR_GET_B(c);
        const char rgb[]{char((r*255+15)/31),char((g*255+31)/63),char((b*255+15)/31)};
        out.write(rgb,3);
    }
    if(!out)std::abort();
}
static PowerStatus healthy(PowerSource source) {
    PowerStatus p{};p.available=true;p.adc_valid=true;p.charge_inhibited=true;
    p.source=source;p.usb_voltage_valid=source==PowerSource::Usb;
    p.voltage_is_battery=p.battery_voltage_valid=source==PowerSource::Battery;
    p.battery_percent_valid=true;p.battery_percent=60;
    return p;
}
struct Backend:UiBackend {
    unsigned captures=0, saves=0;
    std::string message="Готово";
    PowerStatus power=healthy(PowerSource::Battery);
    Settings settings()override{return {};}
    bool save_settings(const Settings&)override{++saves;return true;}
    void capture()override{++captures;}
    StorageInfo storage_info()override{return {StorageState::Ready,1163000000,4000000000};}
    std::vector<UiPhoto> photos(uint32_t,size_t)override{return {};}
    UiFrame preview(uint32_t,const Settings&)override{return {};}
    bool save_copy(uint32_t,const Settings&)override{return false;}
    bool remove_photo(uint32_t)override{return false;}
    bool start_transfer(bool)override{return false;}
    void stop_transfer()override{}
    std::string status()override{return message;}
    bool set_datetime(const std::string&)override{return false;}
    bool date_time_valid()override{return false;}
    PowerStatus power_status()override{return power;}
};
template<class T> static auto take(T& x,int)->decltype(x.take_shutdown_request()){return x.take_shutdown_request();}
template<class T> static bool take(T&,long){return false;}
template<class T> static auto request(T& x,int)->decltype(x.request_shutdown(),void()){x.request_shutdown();}
template<class T> static void request(T&,long){}
template<class T> static auto refuse(T& x,int)->decltype(x.show_shutdown_refusal(),void()){x.show_shutdown_refusal();}
template<class T> static void refuse(T&,long){}
static unsigned woke=0;
static void wake_display(const char*){++woke;}
static idle::Output policy_output(const PowerStatus& p,unsigned work=0,bool allowed=true,bool updating=false) {
    idle::Inputs in{};in.power=p;in.user=true;in.work=work;
    in.sleepReady=allowed;in.updateActive=updating;
    in.bootHold=allowed&&!updating&&!work;
    idle::Policy policy;idle::RuntimeAdapter executor;
    idle::RuntimeState runtime;runtime.sleepReady=allowed;
    return executor.apply(policy.update(70,in).action,runtime).output;
}
int main(int argc,char** argv) {
    lv_init();
    static lv_disp_draw_buf_t buffers;lv_disp_draw_buf_init(&buffers,a.data(),b.data(),N);
    static lv_disp_drv_t d;lv_disp_drv_init(&d);d.hor_res=side;d.ver_res=side;
    d.draw_buf=&buffers;d.full_refresh=1;d.flush_cb=flush;lv_disp_drv_register(&d);
    static lv_indev_drv_t id;lv_indev_drv_init(&id);id.type=LV_INDEV_TYPE_POINTER;
    id.read_cb=pointer;input=lv_indev_drv_register(&id);lv_indev_read_timer_cb(id.read_timer);
    Backend backend;DeviceUi ui(backend);ui.create();
    const bool opened=tap(ui,"finder")&&tap(ui,"settings")&&ui.screen()==UiScreen::Settings;
    check(opened,"real touch opens menu from viewfinder");
    const auto* name=argc>1?argv[1]:"menu-after.ppm";
    capture_frame(name);
    auto* button=ui.control("shutdown");
    check(button!=nullptr&&ui.control("firmware_version")==nullptr,"shutdown replaces menu build label");
    if(button) {
        const auto p=bounds(button);
        check(p.x1==125&&p.y1==194&&p.x2==234&&p.y2==235,"original footer slot is a 110x42 target");
        bool isolated=true;
        for(auto* n:{"mute","timer","power","transfer","back"}) {
            auto* other=ui.control(n);isolated=isolated&&other&&!overlap(p,bounds(other));
        }
        check(isolated,"other menu buttons do not overlap shutdown");
        auto* label=lv_obj_get_child(button,0);
        const auto l=bounds(label);
        check(std::string(lv_label_get_text(label))=="Выключить"&&l.x1>=p.x1&&l.x2<=p.x2&&
              l.y1>=p.y1&&l.y2<=p.y2&&l.y2-l.y1+1==lv_obj_get_style_text_font(label,LV_PART_MAIN)->line_height,
              "Russian label fits button on one line");
        const int x=(p.x1+p.x2)/2,y=(p.y1+p.y2)/2;
        const auto rest=panel;
        sample(x,y,true);capture_frame("menu-pressed.ppm");
        check(lv_obj_has_state(button,LV_STATE_PRESSED)&&panel!=rest&&!take(backend,0),
              "pressed appearance without request until release");
        sample(x,y,false);
        check(take(backend,0)&&!take(backend,0),"one short tap enqueues one request");
        tap(ui,"shutdown");tap(ui,"shutdown");
        check(take(backend,0)&&!take(backend,0),"two taps before loop consumption coalesce");
        sample(x-25,y,true);sample(x+25,y,true);sample(x+25,y,false);
        check(!take(backend,0),"swipe within button is rejected");
        sample(x,y,true);sample(x,p.y1-27,true);sample(x,y,true);sample(x,y,false);
        check(!take(backend,0),"drag out and return is rejected");
        sample(p.x1-20,y,true);sample(x,y,true);sample(x,y,false);
        check(!take(backend,0)&&ui.screen()==UiScreen::Settings,"drag from Back cannot activate either action");
        sample(p.x1-5,y,true);sample(x,y,true);sample(x,y,false);
        check(!take(backend,0)&&ui.screen()==UiScreen::Settings,"gesture starting in menu gap cannot arm shutdown");
        sample(x,y,true);sample(x,y,true,1000);sample(x,y,false);
        check(!take(backend,0),"long press is not a short tap");
        sample(x,y,true);sample(x+3,y-2,true);sample(x+3,y-2,false);
        check(take(backend,0)&&!take(backend,0),"small finger jitter still yields one tap");
        check(backend.captures==0&&backend.saves==0&&ui.screen()==UiScreen::Settings,
              "LVGL only sends request, no capture, settings write or screen transition");
    }
    backend.message="Сон недоступен: устройство занято";
    refuse(ui,0);
    auto* notice=ui.control("shutdown_notice");
    check(notice&&!lv_obj_has_flag(notice,LV_OBJ_FLAG_HIDDEN)&&
          std::string(lv_label_get_text(notice))==backend.message,"sleep refusal shows the existing readable status");
    if(notice) {
        capture_frame("menu-refused.ppm");
        lv_tick_inc(2501);ui.refresh();
        check(lv_obj_has_flag(notice,LV_OBJ_FLAG_HIDDEN),"refusal notice expires without reissuing request");
    }
    check(tap(ui,"power")&&ui.screen()==UiScreen::Power,"power page remains reachable");
    capture_frame("power-version.ppm");
    auto* version=ui.control("firmware_version");
    check(version&&std::string(lv_label_get_text(version)).find("MYLO 1.2")!=std::string::npos,"firmware version shown on power page");
    if(version) {
        const auto p=bounds(version);
        check(p.x1>=0&&p.x2<240&&p.y1>=0&&p.y2<28&&!overlap(p,bounds(ui.control("power_source"))),
              "version is in 240x240 safe top row");
        check(!overlap(p,bounds(lv_obj_get_child(lv_scr_act(),0))),"version rectangle does not overlap power title");
    }
    backend.power.automatic_charge_enabled=true;
    ui.show(UiScreen::Settings);
    check(tap(ui,"power")&&ui.screen()==UiScreen::Charge&&ui.control("firmware_version")&&
          !lv_obj_has_flag(ui.control("firmware_version"),LV_OBJ_FLAG_HIDDEN),
          "version remains reachable via normal auto-charge Power route");
    if(auto* ver=ui.control("firmware_version")){
        check(!overlap(bounds(ver),bounds(lv_obj_get_child(lv_scr_act(),0))),"version does not overlap charge title");
    }
    check(invalid==0,"valid real LVGL full 240x240 frames");
    const auto battery=healthy(PowerSource::Battery),usb=healthy(PowerSource::Usb);
    check(policy_output(battery)==idle::Output::RequestDeepSleep,"battery goes through existing sleep executor");
    check(policy_output(usb)==idle::Output::BlankDisplay,"USB only blanks with supervision");
    check(policy_output(battery,idle::Capture)==idle::Output::None,"capture blocks request");
    check(policy_output(battery,idle::SdWrite)==idle::Output::None,"pending SD work blocks request");
    check(policy_output(usb,idle::Usb)==idle::Output::None&&policy_output(usb,idle::Wifi)==idle::Output::None,"USB and Wi-Fi transfers block request");
    check(policy_output(battery,idle::Audio)==idle::Output::None,"audio work blocks request");
    check(policy_output(battery,0,false)==idle::Output::None&&policy_output(battery,0,true,true)==idle::Output::None,"live sleep interlock and update block request");
    auto stale=battery;stale.adc_valid=false;
    check(policy_output(stale)==idle::Output::None,"stale ADC after enqueue cannot sleep");
    auto fault=usb;fault.control_error=true;
    check(policy_output(fault)==idle::Output::None,"unverified USB cannot blank");
    request(backend,0);const auto pending=take(backend,0);
    check(pending&&policy_output(stale)==idle::Output::None&&!take(backend,0),
          "rejection consumes request, no delayed execution after state improves");
    idle::Policy policy;idle::RuntimeAdapter exec;
    idle::RuntimeState state;state.displayDark=true;
    const auto first=exec.apply(idle::Action::Sleep,state);
    const auto repeated=exec.apply(idle::Action::Sleep,state);
    idle::handle_sleep_return(policy,exec,500,true,wake_display,"synthetic");
    check(first.output==idle::Output::RequestDeepSleep&&repeated.output==idle::Output::None&&
          woke==1&&!exec.sleep_pending()&&policy.inactivity_ms(500)==0,
          "failed sleep clears pending, restores display and resets timer");
    BootButton boot;boot.begin(0,true,true);
    check(boot.tick(100,true,true)==BootButtonEvent::None&&boot.tick(110,false,true)==BootButtonEvent::None&&
          boot.tick(145,false,true)==BootButtonEvent::None,"BOOT wake consumes original physical press");
    boot.tick(200,true,true);boot.tick(235,true,true);boot.tick(2235,true,true);
    boot.tick(2245,false,true);
    const auto physical=boot.tick(2280,false,true);
    if(physical==BootButtonEvent::SleepRequested)request(backend,0);
    check(physical==BootButtonEvent::SleepRequested&&take(backend,0)&&!take(backend,0),"BOOT handoff uses the same one-shot request");
    ShutterButton shutter;shutter.begin(0,true,true);
    check(shutter.tick(90,true,false)==ShutterButtonEvent::None&&shutter.tick(91,false,false)==ShutterButtonEvent::None&&
          shutter.tick(126,false,false)==ShutterButtonEvent::None,"PHOTO wake release never captures");
    shutter.tick(200,true,false);
    check(shutter.tick(235,true,false)==ShutterButtonEvent::Capture,"separate next PHOTO remains available");
    return failures?1:0;
}
