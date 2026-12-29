// Board wiring/initialization follows LILYGO d2d6d361 (GPL-3.0).
#include <Arduino.h>
#include "mylo/photo_reservation.hpp"
#include <Arduino_GFX_Library.h>
#include <Wire.h>
#include <SPI.h>
#include <SD.h>
#include <vfs_api.h>
#include <ff.h>
#include <diskio.h>
#include <USB.h>
#ifndef MYLO_USB_CDC_ONLY
#define MYLO_USB_CDC_ONLY 0
#endif
#if MYLO_USB_CDC_ONLY && !MYLO_DIAGNOSTICS
#error "CDC-only interface isolation is diagnostic-only"
#endif
#if !MYLO_USB_CDC_ONLY
#include <USBMSC.h>
#endif
#include <tusb.h>
#include <mbedtls/sha256.h>
#include <mbedtls/base64.h>
#include "direct_wire.hpp"
#include <WiFi.h>
#include <WebServer.h>
#include <cJSON.h>
#include "mylo/shoot_date.hpp"
#include "mylo/sound_theme.hpp"
#include "mylo/charge_sound.hpp"
#include <Preferences.h>
#include <JPEGDEC.h>
#include <esp_camera.h>
#include <esp_heap_caps.h>
#include <esp_crc.h>
#include <esp_ota_ops.h>
#include <driver/i2s.h>
#include <algorithm>
#include <atomic>
#include <ctime>
#include <sys/time.h>
#include "board_pins.h"
#include "display_orientation.h"
#include "column_fix.hpp"
#include "mylo/photo_revision.hpp"
#include "mylo/album_name.hpp"
#include "mylo/capture_write.hpp"
#include "mylo/edit_view.hpp"
#include "board_audio.h"
#include "board_wifi.h"
#include "board_power.h"
#include "board_usb.h"
#include "board_diagnostics.h"
#include "board_sleep.h"
#include "mylo/power_policy.hpp"
#include "mylo/wake_ui_state.hpp"
#include "mylo/idle_trace.hpp"
#include "mylo/console_handoff.hpp"
#include "af/ESP32_OV5640_AF.h"
#include "mylo/capture.hpp"
#include "mylo/device_ui.hpp"
#include "mylo/lcd_trace.hpp"
#include "mylo/gallery_index.hpp"
#include "mylo/images.hpp"
#include "mylo/transfer.hpp"
#include "mylo/jpeg_frame.hpp"
#include "mylo/boot_button.hpp"
#include "mylo/shutter_button.hpp"
#include "photo_delete_board.hpp"
#include "mylo/retained_source.hpp"
#ifndef MYLO_ORDINARY_PRODUCT_PROFILE
#define MYLO_ORDINARY_PRODUCT_PROFILE 0
#endif
#ifndef MYLO_ORDINARY_TEST_PROFILE
#define MYLO_ORDINARY_TEST_PROFILE 0
#endif
#ifndef MYLO_ORDINARY_CID_COMPAT_PROFILE
#define MYLO_ORDINARY_CID_COMPAT_PROFILE 0
#endif
#ifndef MYLO_ORDINARY_HWTEST_PROFILE
#define MYLO_ORDINARY_HWTEST_PROFILE 0
#endif
#if MYLO_ORDINARY_REGISTERED_PROFILE && (!MYLO_ORDINARY_CID_COMPAT_PROFILE || !MYLO_ORDINARY_HWTEST_PROFILE)
#error "Registered-only profile requires the isolated disposable CID-compatible test"
#endif
#if MYLO_ORDINARY_CID_COMPAT_PROFILE && !MYLO_ORDINARY_HWTEST_PROFILE
#error "CID compatibility requires disposable fixture diagnostic profile"
#endif
#if MYLO_ORDINARY_HWTEST_PROFILE && !MYLO_ORDINARY_TEST_PROFILE
#error "Hardware test requires the isolated ordinary driver profile"
#endif
#if MYLO_ORDINARY_PRODUCT_PROFILE
#if MYLO_ORDINARY_TEST_PROFILE || MYLO_ORDINARY_HWTEST_PROFILE || MYLO_ORDINARY_CID_COMPAT_PROFILE || MYLO_ORDINARY_REGISTERED_PROFILE
#error "Product and disposable profiles cannot coexist"
#endif
#if !MYLO_DIAGNOSTICS || !MYLO_USB_CDC_ONLY
#error "Product development lane currently requires exact CDC diagnostics"
#endif
#include "photo_delete_ordinary_sdk.hpp"
#include "photo_delete_product_probe.hpp"
#endif
#if MYLO_ORDINARY_TEST_PROFILE
#if !MYLO_DIAGNOSTICS || !MYLO_USB_CDC_ONLY
#error "Ordinary physical driver test profile is isolated CDC diagnostics only"
#endif
#include "photo_delete_ordinary_sdk.hpp"
#if MYLO_ORDINARY_HWTEST_PROFILE
#include "photo_delete_hwtest.hpp"
#endif
#endif
#ifndef MYLO_DIAGNOSTICS
#define MYLO_DIAGNOSTICS 0
#endif
#if MYLO_DIAGNOSTICS
#include "af/vcm_trace.hpp"
#endif
#ifndef MYLO_AF_QSXGA_AB
#define MYLO_AF_QSXGA_AB 0
#endif
#if MYLO_AF_QSXGA_AB && !MYLO_DIAGNOSTICS
#error "QSXGA AF comparison is diagnostic-only"
#endif
#ifndef MYLO_IDLE_POLICY
#define MYLO_IDLE_POLICY 0
#endif
#ifndef MYLO_HAS_UPDATER
#define MYLO_HAS_UPDATER 0
#endif
#if MYLO_IDLE_POLICY && MYLO_HAS_UPDATER && !defined(MYLO_UPDATE_ACTIVE)
#error "MYLO_IDLE_POLICY requires a real MYLO_UPDATE_ACTIVE() provider when updater is present"
#endif
#ifndef MYLO_UPDATE_ACTIVE
#define MYLO_UPDATE_ACTIVE() false
#endif

using namespace mylo;
SemaphoreHandle_t bus_mutex;
struct BusLock { BusLock(){ xSemaphoreTake(bus_mutex, portMAX_DELAY); } ~BusLock(){xSemaphoreGive(bus_mutex);} };
namespace sdboard {
using namespace mylo::delete_board;
using Scene=volume_lifecycle::Scene;
using Root=volume_lifecycle::Root;
using Surface=delete_dispatch::Surface;
struct Signals {
    TaskHandle_t owner=nullptr;
    bool invalidateCatalogue=false;
    bool onWorker(){return owner&&xTaskGetCurrentTaskHandle()==owner;}
    uint64_t seconds(){return uint64_t(esp_timer_get_time())/1000000;}
    std::string token(){uint8_t b[16];esp_fill_random(b,sizeof b);return revision::hex(b,sizeof b);}
    void catalogueChanged();
    void storageUncertain();
} signals;
#if MYLO_ORDINARY_PRODUCT_PROFILE
struct ProductHooks {
    bool onWorker()const{return signals.onWorker();}
    // Probe only until ProductNv matches existing permit + current CID/source.
    bool ordinaryAcceptance()const{return onWorker();}
    bool sacrificialFactoryAcceptance()const{return false;}
    bool internalWritesAllowed()const{return onWorker()&&product_sd::Nv::writesAllowed();}
    template<class F> bool withBus(F f){if(!onWorker()||!bus_mutex)return false;BusLock lock;return f();}
    void yield(){taskYIELD();}
} productHooks;
using OrdinaryDriver=ordinary_delete::SdkDriver<ProductHooks,true,true>;
using OrdinaryNvs=ordinary_delete::NvsRecord<product_sd::Nv>;
using OrdinaryAuthority=ordinary_delete::Authority<OrdinaryDriver,OrdinaryNvs>;
using OrdinaryBackend=ordinary_delete::Backend<OrdinaryDriver,OrdinaryNvs,product_sd::Nv>;
static OrdinaryDriver ordinaryDriver(productHooks);
static OrdinaryNvs ordinaryNvs;
static OrdinaryAuthority ordinaryAuthority(ordinaryDriver,ordinaryNvs);
static OrdinaryBackend backend(ordinaryAuthority);
using Services=BoardServices<OrdinaryBackend,Signals>;
#elif MYLO_ORDINARY_TEST_PROFILE
// This isolated profile links the experimental ordinary driver and common
// backend, but does NOT grant physical admission. No wire setter, no stored
// setting, no factory provisioning or charge change. These immutable volatile
// zeros keep the real integration reachable in the ELF for static verification;
// any later hardware authorization requires a separately reviewed test image.
#if !MYLO_ORDINARY_HWTEST_PROFILE
static const volatile uint32_t ordinaryHardwareAcceptance=0;
static const volatile uint32_t ordinaryFactoryAcceptance=0;
#endif
struct OrdinaryHooks {
#if MYLO_ORDINARY_HWTEST_PROFILE
    bool factoryGesture=false;
#endif
    bool onWorker()const{return signals.owner&&xTaskGetCurrentTaskHandle()==signals.owner;}
    bool ordinaryAcceptance()const{
#if MYLO_ORDINARY_HWTEST_PROFILE
        // The authorized TEST profile may probe, not claim product proof.
        // Boot additionally requires exact fixture marker+ID and stored CID.
        return onWorker();
#else
        return onWorker()&&ordinaryHardwareAcceptance==0x4f524431u;
#endif
    }
    bool sacrificialFactoryAcceptance()const{
#if MYLO_ORDINARY_HWTEST_PROFILE
#if MYLO_ORDINARY_REGISTERED_PROFILE
        return false;
#else
        return ordinaryAcceptance()&&factoryGesture;
#endif
#else
        return ordinaryAcceptance()&&ordinaryFactoryAcceptance==0x54455354u;
#endif
    }
#if MYLO_ORDINARY_REGISTERED_PROFILE
    bool internalWritesAllowed()const{return onWorker()&&hwtest::TestNv::writesAllowed();}
#endif
    template<class F> bool withBus(F f){if(!onWorker()||!bus_mutex)return false;BusLock lock;return f();}
    void yield(){taskYIELD();}
} ordinaryHooks;
#if MYLO_ORDINARY_HWTEST_PROFILE
using OrdinaryDriver=ordinary_delete::SdkDriver<OrdinaryHooks,false,MYLO_ORDINARY_REGISTERED_PROFILE>;
using OrdinaryNvs=ordinary_delete::NvsRecord<hwtest::TestNv>;
using OrdinaryBackend=ordinary_delete::Backend<OrdinaryDriver,OrdinaryNvs,hwtest::TestNv>;
#else
using OrdinaryDriver=ordinary_delete::SdkDriver<OrdinaryHooks>;
using OrdinaryNvs=ordinary_delete::NvsRecord<>;
using OrdinaryBackend=ordinary_delete::Backend<OrdinaryDriver,OrdinaryNvs>;
#endif
using OrdinaryAuthority=ordinary_delete::Authority<OrdinaryDriver,OrdinaryNvs>;
static OrdinaryDriver ordinaryDriver(ordinaryHooks);
static OrdinaryNvs ordinaryNvs;
static OrdinaryAuthority ordinaryAuthority(ordinaryDriver,ordinaryNvs);
static OrdinaryBackend backend(ordinaryAuthority);
using Services=BoardServices<OrdinaryBackend,Signals>;
#else
// Stock gift/diagnostic product still has no physical mutation authority.
static DeniedBackend backend;
using Services=BoardServices<DeniedBackend,Signals>;
#endif
static Services service(backend,signals);
static bool readOnlySettings(){
#if MYLO_ORDINARY_PRODUCT_PROFILE
    return !product_sd::Nv::writesAllowed();
#else
    return bool(MYLO_ORDINARY_HWTEST_PROFILE);
#endif
}
using Lease=Services::Lease;
std::atomic<bool> raw_permitted{false};
uint64_t ap_epoch=0;
std::atomic<uint32_t> ap_events{0};
uint32_t ap_seen=0;
// The Wi-Fi event task only records boundaries; never enters the storage worker.
static void wifiEvent(WiFiEvent_t event){
    if(event==ARDUINO_EVENT_WIFI_AP_START||event==ARDUINO_EVENT_WIFI_AP_STOP)
        ap_events.fetch_add(1,std::memory_order_relaxed);
}
void refreshBoundary(bool live){
    const auto observed=ap_events.load(std::memory_order_relaxed);
    if(observed!=ap_seen){
        ap_seen=observed;service.dispatcher.disconnect(Surface::Http);
        if(live&&ap_epoch<UINT64_MAX)service.dispatcher.select(Surface::Http,++ap_epoch);
    }
    if(!live)service.dispatcher.disconnect(Surface::Http);
}
}
// TinyUSB MODE SENSE: USB export never grants the host write access.
extern "C" bool tud_msc_is_writable_cb(uint8_t) { return false; }
Arduino_DataBus* display_bus = new Arduino_HWSPI(LCD_DC, LCD_CS, LCD_SCLK, LCD_MOSI, -1);
Arduino_GFX* display = new Arduino_ST7789(display_bus, LCD_RST, board::panel_rotation, true,
                                        board::display_edge, board::display_edge);
class DeviceSD : public fs::SDFS {
public:
    DeviceSD() : SDFS(fs::FSImplPtr(new VFSImpl())) {}
    bool close_failed=false;
    const char* sd_failure_stage="not-run";
    bool sd_failure_has_fr=false;
    bool sd_failure_is_policy=false;
    FRESULT sd_failure_code=FR_OK;
    char sd_failure_path[96]{};
    void sd_fail_fatfs_once(const char* stage,FRESULT code,const char* path=""){
        if(strcmp(sd_failure_stage,"not-run")!=0)return;
        sd_failure_stage=stage;sd_failure_has_fr=true;sd_failure_is_policy=(code==FR_OK);sd_failure_code=code;
        snprintf(sd_failure_path,sizeof(sd_failure_path),"%s",path);
    }
    void sd_fail_no_fr_once(const char* stage,const char* path=""){
        if(strcmp(sd_failure_stage,"not-run")!=0)return;
        sd_failure_stage=stage;sd_failure_has_fr=false;sd_failure_is_policy=false;
        snprintf(sd_failure_path,sizeof(sd_failure_path),"%s",path);
    }
    FRESULT result(const char* stage,FRESULT code,const char* path=""){
        if(code!=FR_OK){board::Diagnostics.printf("SD_IO stage=%s fr=%d path=%s\n",stage,int(code),path);sd_fail_fatfs_once(stage,code,path);}
        return code;
    }
    void sd_policy(const char* stage,const char* path,const char* entry=""){
        board::Diagnostics.printf("SD_POLICY stage=%s fr=FR_OK path=%s entry=%s\n",stage,path,entry);
        sd_fail_fatfs_once(stage,FR_OK,entry[0]?entry:path);
    }
    bool erase_marker(const char* path){
        std::string p="0:";p[0]=char('0'+_pdrv);p+=path;
        return result("unlink",f_unlink(p.c_str()))==FR_OK;
    }
    FRESULT stat_file(const char* path){
        std::string name="0:";name[0]=char('0'+_pdrv);name+=path;
        FILINFO info{};
        const auto code=f_stat(name.c_str(),&info);
        if(code!=FR_NO_FILE)result("stat",code,path);
        return code;
    }
    bool clean_parent(const char* folder,bool managedPrivate=false){
        if(managedPrivate&&strcmp(folder,"/"))return false;
        unsigned privateSeen=0,identitySeen=0;
        std::string path="0:";path[0]=char('0'+_pdrv);path+=folder;
        FF_DIR dir{};
        const auto opened=f_opendir(&dir,path.c_str());
        if(result("opendir",opened,folder)!=FR_OK)return false;
        FILINFO item{};bool ok=true;
        for(unsigned i=0;;++i){
            const auto read=f_readdir(&dir,&item);
            if(result("readdir",read,folder)!=FR_OK){ok=false;break;}
            if(!item.fname[0])break;
            const bool allowed=shot::parent_entry_allowed(item.fname,item.altname,bool(item.fattrib&AM_DIR),managedPrivate);
            const bool identity=managedPrivate&&(shot::identity_name(item.fname)||shot::identity_name(item.altname));
            const bool badIdentity=identity&&(strcmp(item.fname,"MYLO.ID")||(item.fattrib&AM_DIR)||++identitySeen!=1);
            if(!allowed||badIdentity||(shot::private_name(item.fname)&&++privateSeen!=1)){
                sd_policy("parent-residue",folder,item.fname);ok=false;break;
            }
            if(i%128==127)delay(1);
        }
        const auto closed=f_closedir(&dir);
        if(result("closedir",closed,folder)!=FR_OK){close_failed=true;return false;}
        if(ok&&managedPrivate&&(privateSeen!=1||identitySeen!=1)){sd_policy("private-root-changed",folder);return false;}
        return ok;
    }
    template<class Consumer> bool read_checked(const std::string& path,size_t limit,Consumer consume){
        std::string drive="0:";drive[0]=char('0'+_pdrv);
        std::unique_ptr<FIL> file(new(std::nothrow) FIL{});
        if(!file||result("open-read",f_open(file.get(),(drive+path).c_str(),FA_READ))!=FR_OK)return false;
        size_t left=f_size(file.get());
        bool ok=left&&left<=limit;
        std::unique_ptr<uint8_t[]> buffer(new(std::nothrow) uint8_t[std::min<size_t>(left,4096)]);
        while(ok&&left){
            UINT part=std::min<size_t>(4096,left),n=0;
            ok=buffer&&result("read",f_read(file.get(),buffer.get(),part,&n))==FR_OK&&n==part&&consume(buffer.get(),n);
            left-=part;
            if(left&&left%65536<4096)delay(1);
        }
        if(result("close-read",f_close(file.get()))!=FR_OK){close_failed=true;return false;}
        return ok;
    }
    FRESULT open_album(FF_DIR* dir){
        char path[]="0:/DCIM/100MYLO";
        path[0]=char('0'+_pdrv);
        return f_opendir(dir,path);
    }
    bool create_new(const char* path,const uint8_t* bytes,size_t n){
        if(!bytes||!n)return false;
        std::unique_ptr<FIL> file(new(std::nothrow) FIL{});
        std::string name="0:";name[0]=char('0'+_pdrv);name+=path;
        if(!file||result("open",f_open(file.get(),name.c_str(),FA_CREATE_NEW|FA_WRITE))!=FR_OK)return false;
        size_t pos=0;
        while(pos<n){
            UINT part=std::min<size_t>(4096,n-pos),written=0;
            if(result("write",f_write(file.get(),bytes+pos,part,&written))!=FR_OK)break;
            if(written!=part){
                board::Diagnostics.printf("SD_IO stage=write-short code=NA path=%s requested=%u written=%u\n",path,part,written);
                sd_fail_no_fr_once("write-short",path);
                break;
            }
            pos+=written;
            if(pos%65536==0)delay(1);
        }
        const bool ok=pos==n&&result("sync",f_sync(file.get()))==FR_OK;
        if(result("close",f_close(file.get()))!=FR_OK){close_failed=true;return false;}
        return ok;
    }
    bool publish_new(const char* from,const char* to){
        std::string drive="0:";drive[0]=char('0'+_pdrv);
        return result("rename",f_rename((drive+from).c_str(),(drive+to).c_str()))==FR_OK;
    }
    unsigned drive_id()const{return _pdrv;}
    bool clean_root(){
        // The private namespace stays inaccessible unless the independently
        // qualified managed writer owns the already reconciled mount.
        const bool managedPrivate=sdboard::service.state()==volume_lifecycle::Boot::ManagedReady;
        const auto private_dir=stat_file("/.MYLO");
        if(managedPrivate){
            if(private_dir!=FR_OK||!sdboard::service.allowManagedRoot()){
                sd_policy("private-root-changed","/","/.MYLO");return false;
            }
        }else if(private_dir!=FR_NO_FILE){
            sd_policy("private-state","/","/.MYLO");return false;
        }
        const auto staged_id=stat_file("/MYLO.ID.NEW");
        if(staged_id==FR_OK){sd_policy("staged-identity","/","/MYLO.ID.NEW");return false;}
        if(staged_id!=FR_NO_FILE)return false;
        if(!clean_parent("/",managedPrivate))return false;
        if(managedPrivate){
            // Exact source is cached from the verified allocator binding. Do
            // not recreate, normalize or accept a changed identity in managed mode.
            const auto source=sdboard::service.managedCaptureSource();
            if(source==medium::Id{})return false;
            const auto expected=revision::hex(source.data(),source.size());
            size_t pos=0;
            const bool exact=read_checked("/MYLO.ID",expected.size(),[&](const uint8_t* b,size_t n){
                if(n>expected.size()-pos||memcmp(expected.data()+pos,b,n)!=0)return false;
                pos+=n;return true;
            });
            if(!exact||pos!=expected.size()||!sdboard::service.allowManagedRoot()){
                sd_policy("managed-identity-changed","/","/MYLO.ID");return false;
            }
        }
        return true;
    }
    bool read_blocks(uint8_t* dst,uint32_t lba,uint32_t count){
        // FAT is detached but its registered disk driver still owns the SPI bus.
        const auto code=disk_read(_pdrv,dst,lba,count);
        if(code!=RES_OK){
            char path[48];snprintf(path,sizeof(path),"LBA=%lu count=%lu",(unsigned long)lba,(unsigned long)count);
            board::Diagnostics.printf("SD_IO stage=disk-read code=%d path=%s\n",int(code),path);
            sd_fail_no_fr_once("disk-read",path);
        }
        return code==RES_OK;
    }
    StorageInfo space() {
        char drive[]{char('0'+_pdrv), ':', 0};
        FATFS* fs=nullptr;
        DWORD available=0;
        const auto code=f_getfree(drive,&available,&fs);
        if(code!=FR_OK){result("getfree",code,drive);return {};}
        if(!fs || fs->n_fatent<=2 || available>fs->n_fatent-2){
            sd_policy("getfree-invalid-metadata",drive);return {};
        }
        const uint64_t cluster=uint64_t(fs->csize)*sectorSize();
        return {StorageState::Ready,cluster*available,cluster*(fs->n_fatent-2)};
    }
    bool detach_fat() {
        char drive[]{char('0'+_pdrv), ':', 0};
        const auto code=f_mount(nullptr, drive, 0);
        if(result("unmount",code,drive)!=FR_OK)return false;
        _impl->mountpoint(nullptr); // raw card remains initialized; camera VFS detached
        return true;
    }
} card;
#if !MYLO_USB_CDC_ONLY
USBMSC msc;
#endif
static const IPAddress gallery_ap_ip(192,168,4,1);
WebServer server(gallery_ap_ip,80);
enum class Transfer { None, Wifi, Usb, Pc };
std::atomic<Transfer> transfer_mode{Transfer::None};
std::atomic<bool> host_ejected{false};
bool usb_publish_pending=false; // LVGL thread only
std::atomic<uint32_t> msc_reads{0},msc_errors{0},msc_last_lba{0},msc_writes{0};
std::atomic<uint32_t> msc_calls{0},msc_first_ms{0},msc_last_ms{0},msc_sd_us{0};
std::atomic<uint32_t> msc_publish_ms{0};
std::uint32_t usb_sector_count=0;
// Keep SPI transactions on the same core as the display and SD filesystem.
// The USB task only copies completed data; the worker never owns a USB pointer.
namespace {
struct ReadRequest { uint32_t lba, count; };
QueueHandle_t read_requests=nullptr,read_results=nullptr;
alignas(4) uint8_t sector_buffer[4096];
std::atomic<bool> read_timeout{false};
shot::ReaderGate readers;
void read_worker(void*) {
    ReadRequest req;
    while(xQueueReceive(read_requests,&req,portMAX_DELAY)==pdTRUE){
        bool ok=true;
        {
            BusLock lock;
            const auto start=micros();
            ok=sdboard::raw_permitted.load()&&transfer_mode==Transfer::Usb&&
                card.read_blocks(sector_buffer,req.lba,req.count);
            msc_sd_us+=micros()-start;
            if(ok)msc_reads+=req.count;
        }
        readers.pending=false;
        xQueueSend(read_results,&ok,0);
    }
    vTaskDelete(nullptr);
}
bool start_reader(){
    read_requests=xQueueCreate(1,sizeof(ReadRequest));
    read_results=xQueueCreate(1,sizeof(bool));
    return read_requests&&read_results&&
        xTaskCreatePinnedToCore(read_worker,"sd_export",4096,nullptr,3,nullptr,xPortGetCoreID())==pdPASS;
}
}
bool mounted=false, camera_initialized=false;
bool sd_ok = false, camera_ok = false, autofocus_ok = false;
OV5640 autofocus;
camera_fb_t* held_frame = nullptr;
CaptureController capture_controller;
std::uint64_t capture_unfocused_operation=0;
std::uint64_t capture_af_operation=0;
std::uint32_t capture_af_polled=0;
AfStage capture_af_stage=AfStage::Idle;
int capture_af_status=-1;
#if MYLO_AF_QSXGA_AB
struct AfQsxgaAbState {
    std::uint64_t operation=0;
    bool preparing=false;
    std::uint32_t started=0,focus_tick=0;
    unsigned frames=0;
    QsxgaSettle settle{};
} af_ab;
#endif
std::string message = "Запуск";
std::uint32_t last_tick = 0;
std::uint32_t button_presses=0,button_releases=0;
std::uint32_t boot_presses=0,boot_releases=0;
BootButton boot_button;
ShutterButton shutter_button;
bool display_dark=false;
bool touch_wake_guard=false;
bool display_loss_wait=false;
mylo::idle::ChargeDarkState idle_charge_dark;
mylo::idle::Policy idle_policy;
mylo::idle::RuntimeAdapter idle_runtime;
mylo::idle::TraceRing<64> idle_trace;
bool idle_touch_seen=false;
mylo::idle::WakeUiState wake_ui_state;
mylo::idle::TraceRecord idle_trace_last{};
bool idle_trace_have_last=false;
std::uint32_t idle_trace_summary=0;
mylo::idle::TraceExport<64> idle_export;
bool capture_power_work=false,transfer_power_work=false;
struct PowerWorkGuard {
    bool needed,ok,retained=false;
    explicit PowerWorkGuard(bool use=true):needed(use),ok(!use||board::power_begin_work()){}
    ~PowerWorkGuard(){if(needed&&ok&&!retained){
        HW_LCD(const auto t=lcdtrace::now();)
        board::power_end_work();
        HW_LCD(if(lcdtrace::r.kind&&!lcdtrace::r.ready&&lcdtrace::r.inSpace)lcdtrace::r.release+=lcdtrace::now()-t;)
    }}
    void retain(){retained=true;}
};
std::uint32_t display_loss_since=0;
board::SleepWake sleep_wake;
static Image decoded;
#if MYLO_DIAGNOSTICS
bool diagnostic_focus_active=false;
AfStage diagnostic_focus_stage=AfStage::Idle;
std::uint32_t diagnostic_focus_started=0, diagnostic_focus_polled=0;
int diagnostic_focus_before=-1, diagnostic_focus_last=-1;
unsigned diagnostic_frame_width=0, diagnostic_frame_height=0;
unsigned diagnostic_preview_width=0, diagnostic_preview_height=0;
std::size_t diagnostic_jpeg_bytes=0;
#endif
static int jpeg_callback(JPEGDRAW* draw) {
    if (!draw || !draw->pPixels) return 0;
    for (int y = 0; y < draw->iHeight; ++y)
        for (int x = 0; x < draw->iWidth; ++x) {
            int dx = draw->x+x, dy = draw->y+y;
            if (dx >= 0 && dy >= 0 && dx < decoded.width && dy < decoded.height)
                decoded.pixels[dy*decoded.width+dx] = draw->pPixels[y*draw->iWidth+x];
        }
    return 1;
}
Image decode_small(const std::uint8_t* bytes, std::size_t size, int max_edge=640,size_t byte_limit=2*1024*1024,int* orientation=nullptr) {
    HW_LCD(uint32_t ignored=0; lcdtrace::Span decodeTime{lcdtrace::current?lcdtrace::current->decode:ignored};)
    static JPEGDEC decoder; // JPEGDEC embeds >8KB tables; never place on loop-task stack.
    if (size > byte_limit || !decoder.openRAM(const_cast<std::uint8_t*>(bytes), size, jpeg_callback)) return {};
    if(orientation)*orientation=decoder.getOrientation();
    int scale = 0, divisor = 1;
    const int edge=std::max(decoder.getWidth(),decoder.getHeight());
    if(edge>max_edge){scale=JPEG_SCALE_HALF;divisor=2;}
    if((edge+divisor-1)/divisor>max_edge){scale=JPEG_SCALE_QUARTER;divisor=4;}
    if((edge+divisor-1)/divisor>max_edge){scale=JPEG_SCALE_EIGHTH;divisor=8;}
    decoded = {};
    decoded.width = (decoder.getWidth()+divisor-1)/divisor;
    decoded.height = (decoder.getHeight()+divisor-1)/divisor;
    if (decoded.width > 640 || decoded.height > 640) {decoder.close(); return {};}
    decoded.pixels.resize(decoded.width*decoded.height);
    decoder.setPixelType(RGB565_LITTLE_ENDIAN);
    const bool success=decoder.decode(0,0,scale);
    decoder.close();
    if (!success) {decoded={}; return {};}
    return std::move(decoded);
}
UiFrame fit_frame(Image image, int width=200, int height=120) {
    if (image.pixels.empty()) return {};
    float ratio=std::min(float(width)/image.width,float(height)/image.height);
    UiFrame result; result.width=std::max(1,int(image.width*ratio)); result.height=std::max(1,int(image.height*ratio));
    result.pixels.resize(result.width*result.height);
    for(int y=0;y<result.height;++y) for(int x=0;x<result.width;++x)
        result.pixels[y*result.width+x]=image.pixels[(y*image.height/result.height)*image.width+x*image.width/result.width];
    return result;
}
String photo_path(std::uint32_t id) { char path[48]; snprintf(path,sizeof(path),"/DCIM/100MYLO/MYLO_%06lu.JPG",(unsigned long)id); return path; }
std::uint32_t parse_number(String name) {
    name=name.substring(name.lastIndexOf('/')+1); name.toUpperCase();
    if(name.endsWith(".TMP"))name.remove(name.length()-4);
    auto reference=parse_photo_filename(name.c_str());return reference?reference->number:0;
}
#include "photo_revision.inc"
// Called under the SD lock. Never substitute the processing date for a missing record.
std::optional<CivilDate> read_shoot_date(uint32_t id) {
    auto record=card.open(photo_path(id)+".date");
    char bytes[10];
    if(!record || record.size()!=10 || record.readBytes(bytes,10)!=10)return {};
    return parse_shoot_date(std::string(bytes,10));
}
bool measure_gallery=false;
// Only the loop task owns the camera frame and SD. The worker borrows a
// read-only JPEG until join(), including on failed original writes.
struct BandJob {
    const uint8_t* src=nullptr;
    size_t len=0,capacity=0,n=0;
    uint8_t* dest=nullptr;
    bands::Stats stats;
    uint32_t elapsed=0;
    SemaphoreHandle_t done=nullptr;
    void run(){
        if(!dest||!src||!len)return;
        uint32_t t=millis();
        n=bands::correct(src,len,dest,capacity,stats,[](){delay(1);},[](void* start){return uint32_t(millis()-*static_cast<uint32_t*>(start))<3500;},&t);
        elapsed=millis()-t;
    }
    void start(const camera_fb_t& frame){
        if(!frame.buf||!frame.len||frame.len>SIZE_MAX-262144)return;
        src=frame.buf;len=frame.len;capacity=len+262144;
        dest=static_cast<uint8_t*>(ps_malloc(capacity));
        if(!dest)return;
        done=xSemaphoreCreateBinary();
        if(!done)return;
        if(xTaskCreatePinnedToCore([](void* arg){
            auto* job=static_cast<BandJob*>(arg);
            job->run();
            xSemaphoreGive(job->done);
            vTaskDelete(nullptr);
        },"bands",6144,this,1,nullptr,1-xPortGetCoreID())!=pdPASS){
            vSemaphoreDelete(done);done=nullptr;
        }
    }
    bool join(TickType_t wait){
        if(!done)return true; // No worker started. Optional correction skipped.
        if(xSemaphoreTake(done,wait)!=pdTRUE)return false;
        vSemaphoreDelete(done);done=nullptr;return true;
    }
};
BandJob capture_job;
bool quarantined=false;
// A page of rendered previews only. Never use these pixels to save an edit.
struct GalleryEntry { uint32_t id=0; FilterId filter{}; std::uint32_t generation=0; UiFrame frame; };
GalleryEntry recent[6];
GalleryIndex gallery_index;
unsigned next_preview=0;
#include "grid.inc"
Image read_image(std::uint32_t id,const uint8_t* corrected=nullptr,size_t length=0,bool thumbnail=false,bool stagedCapture=false) {
    const auto start=millis();
    if (!sd_ok || transfer_mode!=Transfer::None) return {};
    sdboard::Lease readLease(sdboard::service,sdboard::Scene::Local);
    if(!readLease)return {};
    std::unique_ptr<uint8_t,decltype(&free)> bytes(nullptr,free);
    if(!corrected){
        HW_LCD(uint32_t ignored=0; lcdtrace::Span readTime{lcdtrace::current?lcdtrace::current->read:ignored};)
        BusLock lock;auto source=photo_path(id);
        if(stagedCapture)source+=".TMP";
        File input=card.open(source);
        if(!input||!(length=input.size())||length>2*1024*1024)return {};
        bytes.reset(static_cast<uint8_t*>(ps_malloc(length)));
        if(!bytes){message="Мало памяти";return {};}
        if(input.read(bytes.get(),length)!=length)return {};
        corrected=bytes.get();
    }
    const auto loaded=millis();
    auto small=decode_small(corrected,length,thumbnail?320:640);
    const auto decoded_at=millis();
    if(thumbnail && !small.pixels.empty()){
        // Sample the rotated coordinates directly, avoiding a full PSRAM transpose.
        const float ratio=std::min(240.f/small.height,240.f/small.width);
        Image out;
        out.width=std::max(1,int(small.height*ratio));
        out.height=std::max(1,int(small.width*ratio));
        out.pixels.resize(out.width*out.height);
        for(int y=0;y<out.height;++y)for(int x=0;x<out.width;++x)
            out.pixels[y*out.width+x]=small.pixels[(x*small.height/out.width)*small.width+small.width-1-y*small.width/out.height];
        const auto done=millis();
        board::Diagnostics.printf("GALLERY id=%u read=%u decode=%u rotate=%u bytes=%u crc=%08x\n",unsigned(id),unsigned(loaded-start),unsigned(decoded_at-loaded),unsigned(done-decoded_at),unsigned(length),measure_gallery?unsigned(esp_crc32_le(0,corrected,length)):0);
        return out;
    }
    auto upright=rotate_counterclockwise(small);
    if(!upright)return {};
    const auto rotated_at=millis();
    board::Diagnostics.printf("GALLERY id=%lu upright=%dx%d rotation=270 read=%u decode=%u rotate=%u bytes=%u crc=%08x\n",(unsigned long)id,upright.image.width,upright.image.height,unsigned(loaded-start),unsigned(decoded_at-loaded),unsigned(rotated_at-decoded_at),unsigned(length),measure_gallery?unsigned(esp_crc32_le(0,corrected,length)):0);
    return std::move(upright.image);
}
bool camera_begin() {
    camera_config_t cfg{};
    cfg.ledc_channel=LEDC_CHANNEL_0; cfg.ledc_timer=LEDC_TIMER_0;
    cfg.pin_d0=Y2_GPIO_NUM; cfg.pin_d1=Y3_GPIO_NUM; cfg.pin_d2=Y4_GPIO_NUM; cfg.pin_d3=Y5_GPIO_NUM;
    cfg.pin_d4=Y6_GPIO_NUM; cfg.pin_d5=Y7_GPIO_NUM; cfg.pin_d6=Y8_GPIO_NUM; cfg.pin_d7=Y9_GPIO_NUM;
    cfg.pin_xclk=XCLK_GPIO_NUM; cfg.pin_pclk=PCLK_GPIO_NUM; cfg.pin_vsync=VSYNC_GPIO_NUM; cfg.pin_href=HREF_GPIO_NUM;
    cfg.pin_sccb_sda=SIOD_GPIO_NUM; cfg.pin_sccb_scl=SIOC_GPIO_NUM; cfg.pin_pwdn=PWDN_GPIO_NUM; cfg.pin_reset=RESET_GPIO_NUM;
    cfg.xclk_freq_hz=20000000; cfg.pixel_format=PIXFORMAT_JPEG; cfg.frame_size=FRAMESIZE_QSXGA;
    cfg.jpeg_quality=12; cfg.fb_count=1; cfg.fb_location=CAMERA_FB_IN_PSRAM; cfg.grab_mode=CAMERA_GRAB_WHEN_EMPTY;
    if(esp_camera_init(&cfg)!=ESP_OK) return false;
    auto* sensor=esp_camera_sensor_get();
    if(!sensor || sensor->id.PID!=OV5640_PID) {esp_camera_deinit();return false;}
    sensor->set_vflip(sensor,1); sensor->set_hmirror(sensor,0);
    // As in LILYGO's AF example, initialize focus after preview timing is configured.
    if(sensor->set_framesize(sensor,FRAMESIZE_QVGA)!=0){esp_camera_deinit();return false;}
    autofocus_ok=autofocus.start(sensor) && autofocus.focusInit()==0;
    return true;
}
#if MYLO_DIAGNOSTICS
int diagnostic_af_status() {
    auto* sensor=camera_ok?esp_camera_sensor_get():nullptr;
    return sensor?sensor->get_reg(sensor,OV5640_CMD_FW_STATUS,0xff):-1;
}
void diagnostic_af_registers() {
    auto* sensor=camera_ok?esp_camera_sensor_get():nullptr;
    if(!sensor)return;
    board::Diagnostics.printf("AF_REGS reset=0x%02x reset2=0x%02x clock=0x%02x clock2=0x%02x cmd=0x%02x ack=0x%02x init_after_preview=1\n",
        sensor->get_reg(sensor,0x3000,0xff),sensor->get_reg(sensor,0x3001,0xff),
        sensor->get_reg(sensor,0x3004,0xff),sensor->get_reg(sensor,0x3005,0xff),
        sensor->get_reg(sensor,OV5640_CMD_MAIN,0xff),sensor->get_reg(sensor,OV5640_CMD_ACK,0xff));
}
void diagnostic_af_observation(const char* tag) {
    const auto& o=autofocus.observation();
    board::Diagnostics.printf("%s stage=%d status=0x%02x ack=%d main=0x%02x busy_seen=%d params_valid=%d params=%d,%d,%d,%d,%d result4_live=%d single_qualified=%d failure=%s\n",
        tag,int(o.stage),o.status,o.ack,o.command,o.busy_seen,o.params_valid,
        o.params[0],o.params[1],o.params[2],o.params[3],o.params[4],o.live_result4,autofocus.singleQualified(),o.failure);
}
void diagnostic_af_vcm(const char* phase) {
    const auto started=millis();
    auto* sensor=camera_ok?esp_camera_sensor_get():nullptr;
    const auto sample=read_af_vcm(sensor);
    board::Diagnostics.printf("AF_VCM phase=%s op=%llu ms=%lu read_ms=%lu attempted=%d reg3602=%d reg3603=%d api_valid=%d reason=%s commanded_dac=%d pair_atomic=0 position_measured=0\n",
        phase,(unsigned long long)capture_controller.operation(),(unsigned long)started,
        (unsigned long)(millis()-started),sample.attempted,sample.low,sample.high,
        sample.valid(),sample.reason(),sample.commanded_dac());
}
void diagnostic_exposure_registers(const char* phase) {
    auto* sensor=camera_ok?esp_camera_sensor_get():nullptr;
    if(!sensor)return;
    const auto read=[&](int addr){return sensor->get_reg(sensor,addr,0xff);};
    board::Diagnostics.printf("AEC_AGC phase=%s ctrl=0x%02x manual=0x%02x exp=0x%02x%02x%02x gain=0x%02x%02x max60=0x%02x%02x max50=0x%02x%02x hts=0x%02x%02x vts=0x%02x%02x pll=0x%02x%02x%02x%02x root=0x%02x\n",
        phase,read(0x3a00),read(0x3503),read(0x3500),read(0x3501),read(0x3502),
        read(0x350a),read(0x350b),read(0x3a02),read(0x3a03),read(0x3a14),read(0x3a15),
        read(0x380c),read(0x380d),read(0x380e),read(0x380f),read(0x3034),read(0x3035),read(0x3036),read(0x3037),read(0x3108));
}
void diagnostic_focus_start() {
    if(!camera_ok || !autofocus_ok || diagnostic_focus_active ||
       transfer_mode!=Transfer::None || capture_controller.state()!=CaptureState::Preview){
        board::Diagnostics.println("AF_PROBE rejected camera/AF unavailable or busy");return;
    }
    diagnostic_focus_before=diagnostic_af_status();
    if(diagnostic_focus_before<0){board::Diagnostics.println("AF_PROBE read_error before command");return;}
    const auto result=autofocus.Focus_Test();
    board::Diagnostics.printf("AF_PROBE start before=0x%02x command_rc=%u no_sd_required=1\n",diagnostic_focus_before,result);
    diagnostic_af_registers();
    if(result!=0){
        diagnostic_af_observation("AF_PROBE command_failed");
        if(!autofocus.releaseFocus())autofocus_ok=false;
        return;
    }
    diagnostic_focus_active=true;diagnostic_focus_stage=AfStage::Idle;
    diagnostic_focus_last=-1;diagnostic_focus_started=millis();diagnostic_focus_polled=diagnostic_focus_started;
    message="Проверка фокуса";
}
void diagnostic_focus_tick(std::uint32_t now) {
    if(!diagnostic_focus_active || std::uint32_t(now-diagnostic_focus_polled)<25)return;
    diagnostic_focus_polled=now;
    const auto result=autofocus.pollFocus();
    const auto& o=autofocus.observation();
    const auto elapsed=std::uint32_t(now-diagnostic_focus_started);
    if(o.status!=diagnostic_focus_last||o.stage!=diagnostic_focus_stage){
        board::Diagnostics.printf("AF_PROBE status=0x%02x elapsed_ms=%lu\n",o.status,(unsigned long)elapsed);
        diagnostic_af_observation("AF_PROBE protocol");
        diagnostic_focus_last=o.status;diagnostic_focus_stage=o.stage;
    }
    if(result==AfPoll::Qualified){
        board::Diagnostics.printf("AF_PROBE completed status=0x%02x busy_seen=%d elapsed_ms=%lu single_qualified=1 result4=%d\n",o.status,o.busy_seen,(unsigned long)elapsed,o.params[4]);
        diagnostic_focus_active=false;message="Фокус завершён: проверьте резкость";
        // Keep the completed single-focus position; next actual shot releases it.
    }else if(result==AfPoll::Failed||elapsed>=6000){
        diagnostic_af_observation("AF_PROBE failed");
        diagnostic_focus_active=false;message="Фокус не подтверждён";
        if(!autofocus.releaseFocus())autofocus_ok=false;
    }
}
#endif
void release_frame(bool uncertain_mode=false) {
    if(quarantined)return;
#if MYLO_AF_QSXGA_AB
    af_ab={};
#endif
    if(held_frame) {esp_camera_fb_return(held_frame);held_frame=nullptr;}
    if(!camera_ok)return;
    auto* sensor=esp_camera_sensor_get();
    if(!sensor){camera_ok=false;return;}
    // Exact single-AF blob: acknowledged 08/idle, return preview, 12 rezone.
    if(autofocus_ok){
#if MYLO_DIAGNOSTICS
        const bool pending=autofocus.releasePending();
#endif
        const bool released=autofocus.releaseFocus();
#if MYLO_DIAGNOSTICS
        if(pending){
            diagnostic_af_observation(released?"AF_CAPTURE release_verified":"AF_CAPTURE release_incomplete");
            diagnostic_af_vcm(released?"release_verified":"release_incomplete");
        }
#endif
        if(!released){
            autofocus_ok=false;
            board::Diagnostics.println("AF_CAPTURE release_unverified; AF disabled until restart");
        }
    }
    if(uncertain_mode||sensor->status.framesize!=FRAMESIZE_QVGA){
        if(sensor->set_framesize(sensor,FRAMESIZE_QVGA)!=0){camera_ok=false;return;}
        if(autofocus_ok&&!autofocus.relaunchZones()){
            autofocus_ok=false;
            board::Diagnostics.println("AF_CAPTURE preview_rezone_unverified; AF disabled until restart");
        }
#if MYLO_DIAGNOSTICS
        board::Diagnostics.printf("AF_CAPTURE preview_restored rezone_ok=%d status=0x%02x\n",autofocus_ok,diagnostic_af_status());
        diagnostic_af_observation("AF_CAPTURE preview_rezone");
#endif
    }
}
#if MYLO_AF_QSXGA_AB
void af_ab_abort(std::uint64_t operation,const char* reason,bool uncertain_mode=true) {
    board::Diagnostics.printf("AF_AB phase=abort op=%llu reason=%s resolution=QSXGA\n",(unsigned long long)operation,reason);
    capture_af_operation=0;
    capture_controller.focus_result(operation,false);
    release_frame(uncertain_mode);
}
void af_ab_begin(std::uint64_t operation) {
    af_ab={};capture_af_operation=0;
    auto* sensor=camera_ok?esp_camera_sensor_get():nullptr;
    if(!sensor||!autofocus_ok||quarantined||held_frame||sensor->status.framesize!=FRAMESIZE_QVGA){
        af_ab_abort(operation,"preview_not_ready",false);return;
    }
    if(autofocus.releasePending()&&!autofocus.releaseFocus()){
        autofocus_ok=false;af_ab_abort(operation,"prior_release_unverified",false);return;
    }
    af_ab.operation=operation;af_ab.preparing=true;af_ab.started=millis();
    diagnostic_af_vcm("before_qsxga");
    diagnostic_exposure_registers("before_qsxga");
    if(std::uint32_t(millis()-af_ab.started)>=5000){af_ab_abort(operation,"prepare_timeout_before_mode",false);return;}
    const bool configured=sensor->set_framesize(sensor,FRAMESIZE_QSXGA)==0&&sensor->status.framesize==FRAMESIZE_QSXGA;
    board::Diagnostics.printf("AF_AB phase=configure_before_af op=%llu configured=%d resolution=QSXGA\n",(unsigned long long)operation,configured);
    if(!configured){af_ab_abort(operation,"configure_failed");return;}
    if(std::uint32_t(millis()-af_ab.started)>=5000){af_ab_abort(operation,"prepare_timeout_after_mode");return;}
    diagnostic_af_vcm("after_qsxga");
    diagnostic_exposure_registers("after_qsxga");
}
void af_ab_clock_tick(std::uint32_t now) {
    // The original 3000 ms AF timeout starts with the single AF command.
    // QSXGA preparation has its independent existing settle bound (6 frames/5 s).
    if(capture_controller.state()==CaptureState::Focusing&&!af_ab.preparing&&af_ab.operation&&
       capture_af_operation==af_ab.operation&&capture_controller.operation()==af_ab.operation){
        const auto elapsed=std::uint32_t(now-af_ab.focus_tick);
        af_ab.focus_tick=now;capture_controller.tick(elapsed);
    }
}
void af_ab_tick() {
    if(!af_ab.preparing)return;
    const auto operation=af_ab.operation;
    if(capture_controller.state()!=CaptureState::Focusing||capture_controller.operation()!=operation){
        release_frame(true);return;
    }
    const auto time_ok=[](){return std::uint32_t(millis()-af_ab.started)<5000;};
    auto* sensor=camera_ok?esp_camera_sensor_get():nullptr;
    if(!sensor||!autofocus_ok||quarantined||sensor->status.framesize!=FRAMESIZE_QSXGA||!time_ok()){
        af_ab_abort(operation,"prepare_state_or_timeout");return;
    }
    // One frame per loop; stale preview metadata cannot qualify real QSXGA.
    auto* frame=esp_camera_fb_get();
    if(!frame){af_ab_abort(operation,"prepare_frame_missing");return;}
    const auto size=jpeg_dimensions(frame->buf,frame->len);
    const bool valid=frame->format==PIXFORMAT_JPEG&&size.matches(resolution[FRAMESIZE_QSXGA].width,resolution[FRAMESIZE_QSXGA].height);
    const auto action=af_ab.settle.observe(valid);
    esp_camera_fb_return(frame);
    board::Diagnostics.printf("AF_AB phase=prepare_frame op=%llu attempt=%u actual=%ux%u valid=%d consecutive=%u action=%d elapsed_ms=%lu\n",
        (unsigned long long)operation,++af_ab.frames,size.width,size.height,valid,af_ab.settle.accepted(),int(action),(unsigned long)(millis()-af_ab.started));
    if(!time_ok()||action==FrameAction::Fail){af_ab_abort(operation,"prepare_settle_failed");return;}
    if(action!=FrameAction::Take)return;
    const bool rezoned=autofocus.relaunchZones();
    board::Diagnostics.printf("AF_AB phase=rezone_qsxga op=%llu ok=%d\n",(unsigned long long)operation,rezoned);
    if(!rezoned||!time_ok()||sensor->status.framesize!=FRAMESIZE_QSXGA){af_ab_abort(operation,"qsxga_rezone_unverified");return;}
    diagnostic_exposure_registers("pre_af_qsxga");
    const int before=autofocus.getFWStatus();
    diagnostic_af_vcm("before_af");
    if(!time_ok()){af_ab_abort(operation,"prepare_timeout_before_trigger");return;}
    const auto rc=autofocus.Focus_Test();
    const int after=autofocus.getFWStatus();
    board::Diagnostics.printf("AF_CAPTURE focus_cmd before=0x%02x rc=0x%02x after=0x%02x resolution=QSXGA\n",before,rc,after);
    if(rc!=0){diagnostic_af_observation("AF_AB start_failed");af_ab_abort(operation,"trigger_failed");return;}
    af_ab.preparing=false;
    capture_af_operation=operation;capture_af_polled=millis();af_ab.focus_tick=capture_af_polled;
    capture_af_stage=AfStage::Idle;capture_af_status=-1;
}
#endif
void success_tone(const Settings& settings) {
    (void)board::audio_play_success(settings.volume,settings.muted);
}
#include "recipe_store.inc"
static bool start_gallery_ap(const char* password){
    if(!board::wifi_start_access_point(password))return false;
    if(WiFi.getMode()==WIFI_AP&&WiFi.softAPIP()==gallery_ap_ip)return true;
    board::wifi_stop_access_point();
    return false;
}
static std::string gallery_home_url(){
    return std::string("http://")+gallery_ap_ip.toString().c_str()+"/";
}
class BoardBackend : public UiBackend {
    Settings value_;
    std::string wifi_payload_, gallery_url_;
public:
    void begin() {recipes::load();Preferences prefs; prefs.begin("mylo",sdboard::readOnlySettings());
        const String stored=prefs.getString("settings","");value_=decode_settings(stored.c_str());
        std::uint8_t sound[8];const size_t sound_size=prefs.getBytesLength("sound");
        ShutterTheme theme;
        if(stored.indexOf("\nshutter_sound=")<0&&sound_size==sizeof sound&&prefs.getBytes("sound",sound,sizeof sound)==sizeof sound&&read_theme(reinterpret_cast<const char*>(sound),sizeof sound,theme)){value_.shutter_sound=theme.id;}
        board::audio_set_theme(value_.shutter_sound);
        if(value_.wifi_password.empty()){char password[13];for(int i=0;i<12;++i)password[i]="ABCDEFGHJKLMNPQRSTUVWXYZ23456789"[esp_random()%32];password[12]=0;value_.wifi_password=password;value_.wifi_join_qr_pending=true;if(!sdboard::readOnlySettings()){auto encoded=encode_settings(value_);prefs.putString("settings",encoded.c_str());}}
        prefs.end();}
    Settings settings() override{return value_;}
    bool save_settings(const Settings& s) override {
        if(sdboard::readOnlySettings())return false;
        const auto candidate=normalize_settings(s); Preferences prefs;
        if(!prefs.begin("mylo",false)) return false;
        auto encoded=encode_settings(candidate);bool ok=prefs.putString("settings",encoded.c_str())==encoded.size();prefs.end();
        if(ok){const bool sound_changed=value_.volume!=candidate.volume || value_.muted!=candidate.muted;
            value_=candidate;board::audio_set_theme(value_.shutter_sound);ledcWrite(2,value_.brightness*255/100);
            if(sound_changed){
                board::Diagnostics.printf("SOUND muted=%d volume=%u\n",value_.muted,unsigned(value_.volume));
                success_tone(value_);
            }}return ok;
    }
    bool provision_wifi_password() {
        if(sdboard::readOnlySettings())return false;
        auto candidate=value_;char password[13];for(int i=0;i<12;++i)password[i]="ABCDEFGHJKLMNPQRSTUVWXYZ23456789"[esp_random()%32];password[12]=0;candidate.wifi_password=password;candidate.wifi_join_qr_pending=true;
        Preferences prefs;if(!prefs.begin("mylo",false))return false;auto encoded=encode_settings(candidate);const bool ok=prefs.putString("settings",encoded.c_str())==encoded.size();prefs.end();if(ok)value_=candidate;return ok;
    }
    bool acknowledge_wifi_join_qr() override {
        if(!value_.wifi_join_qr_pending)return true;
        auto candidate=value_;candidate.wifi_join_qr_pending=false;
        if(sdboard::readOnlySettings()){value_=candidate;return true;}
        Preferences prefs;if(!prefs.begin("mylo",false))return false;
        const auto encoded=encode_settings(candidate);const bool ok=prefs.putString("settings",encoded.c_str())==encoded.size();prefs.end();
        if(ok)value_=candidate;
        return ok;
    }
    bool change_wifi_password() override {
        if(transfer_mode!=Transfer::Wifi||sdboard::ap_epoch==UINT64_MAX||!provision_wifi_password())return false;
        const auto password=value_.wifi_password;
        sdboard::service.dispatcher.disconnect(sdboard::Surface::Http);
        server.stop();board::wifi_stop_access_point();
        if(!start_gallery_ap(password.c_str())){stop_transfer();message="Пароль сохранён; Wi-Fi не запустился";return false;}
        sdboard::ap_seen=sdboard::ap_events.load(std::memory_order_relaxed);
        sdboard::service.dispatcher.select(sdboard::Surface::Http,++sdboard::ap_epoch);
        wifi_payload_=std::string("WIFI:T:WPA;S:US6-MYLO;P:")+password+";;";
        gallery_url_=gallery_home_url();server.begin();
        message="Пароль изменён. Подключитесь по QR";return true;
    }
    void capture() override {
        if(MYLO_ORDINARY_HWTEST_PROFILE){message="SD TEST: capture disabled";return;}
        grid::cancel();grid::cache.clear();
        if(display_dark){message="Сначала включите экран кнопкой BOOT";return;}
        if(board::power_charge_test_active()){message="Сначала остановите проверку заряда";return;}
#if MYLO_DIAGNOSTICS
        if(diagnostic_focus_active){message="Идёт проверка фокуса";return;}
#endif
        if(transfer_mode!=Transfer::None){message="Сначала завершите передачу";return;}
        if(quarantined){message="Обработка занята";return;}
        if(!camera_ok){message="Камера недоступна";return;}
        if(!sd_ok){message=mounted?"Проверьте SD на ПК":"Нет карты SD: снимок не сохранён";return;}
        if(!capture_power_work){if(!board::power_begin_work()){message="Зарядку не удалось приостановить";return;}capture_power_work=true;}
        if(capture_controller.state()==CaptureState::Error || capture_controller.state()==CaptureState::FocusFailed) capture_controller.cancel();
        if(capture_controller.state()==CaptureState::Preview)capture_unfocused_operation=0;
        capture_controller.press();capture_controller.release();
    }
    bool focus_failed() override {return capture_controller.state()==CaptureState::FocusFailed;}
    bool capture_busy() const override {
        const auto state=capture_controller.state();
        return quarantined || state==CaptureState::Focusing || state==CaptureState::Capturing || state==CaptureState::Saving;
    }
    void capture_unfocused() override {if(MYLO_ORDINARY_HWTEST_PROFILE)return;if(!quarantined&&camera_ok&&sd_ok&&!display_dark&&transfer_mode==Transfer::None&&!board::power_charge_test_active()&&capture_controller.state()==CaptureState::FocusFailed){
        if(!capture_power_work){if(!board::power_begin_work())return;capture_power_work=true;}
        capture_unfocused_operation=capture_controller.operation();capture_controller.accept_unfocused();}}
    bool set_datetime(const std::string&) override {return false;}
    bool date_time_valid() override {return false;}
    bool has_shoot_date(uint32_t id) override {
        if(!id||!sd_ok||transfer_mode!=Transfer::None)return false;
        sdboard::Lease readLease(sdboard::service,sdboard::Scene::Local);if(!readLease)return false;
        BusLock lock;
        return read_shoot_date(id).has_value();
    }
    uint64_t gallery_revision() const override {return grid::revision();}
    bool gallery_loop_driven() const override {return true;}
    void cancel_tile() override {grid::cancel();}
    TileResult grid_tile(uint32_t id,uint16_t* pixels,bool lookup) override {
        return grid::step(id,pixels,lookup);
    }
    void warm_page(uint32_t older,uint32_t newer) override {grid::warm(older,newer);}
    StorageInfo gallery_space() override {
        if(!grid::revision())return storage_info();
        if(grid::space.state!=StorageState::Ready)grid::space=storage_info();
        return grid::space;
    }
    StorageInfo storage_info() override {
        if(!sd_ok)return {mounted?StorageState::Blocked:StorageState::Missing};
        if(transfer_mode!=Transfer::None)return {StorageState::Busy};
        sdboard::Lease readLease(sdboard::service,sdboard::Scene::Local);
        if(!readLease)return {StorageState::Busy};
        HW_LCD(lcdtrace::Storage storage;auto& rec=lcdtrace::r; const auto begin=lcdtrace::now();)
        PowerWorkGuard work;
        HW_LCD(const auto acquired=lcdtrace::now();
               if(!rec.guards++)rec.guardAt=begin-rec.click;
               rec.guard+=acquired-begin;)
        if(!work.ok)return {StorageState::Busy};
        HW_LCD(const auto request=lcdtrace::now();rec.lockAt=request-rec.click;)
        BusLock lock;
        HW_LCD(rec.sdWait+=lcdtrace::now()-request;)
        const auto t=millis();
        HW_LCD(const auto query=lcdtrace::now();)
        auto info=card.space();
        HW_LCD(rec.space+=lcdtrace::now()-query;)
        board::Diagnostics.printf("SD_SPACE ms=%lu\n",(unsigned long)(millis()-t));
        return info;
    }
    std::vector<UiPhoto> photos(std::uint32_t before=1000000,std::size_t limit=3) override {
        std::vector<UiPhoto> result;if(!sd_ok || transfer_mode!=Transfer::None)return result;
        sdboard::Lease readLease(sdboard::service,sdboard::Scene::Local);if(!readLease)return result;
        const auto t=millis();
        if(!gallery_index.ready()){
            PowerWorkGuard work;if(!work.ok)return result;
            BusLock lock;
            FF_DIR dir{};
            const char* album_path="/DCIM/100MYLO";
            const auto opened=card.open_album(&dir);
            if(card.result("gallery-opendir",opened,album_path)!=FR_OK)return result;
            gallery_index.begin();
            FILINFO entry{};
            unsigned scanned=0;
            while(true){
                const auto read=f_readdir(&dir,&entry);
                if(card.result("gallery-readdir",read,album_path)!=FR_OK){
                    const auto closed=f_closedir(&dir);
                    card.result("gallery-closedir",closed,album_path);
                    message="Ошибка чтения SD";return result;
                }
                if(!entry.fname[0])break;
                if(++scanned%128==0)delay(1);
                if(entry.fattrib&AM_DIR)continue;
                const auto ref=parse_photo_filename(entry.fname);
                if(ref && !ref->edit)gallery_index.mark(ref->number);
            }
            const auto closed=f_closedir(&dir);
            if(card.result("gallery-closedir",closed,album_path)!=FR_OK){message="Ошибка чтения SD";return result;}
            gallery_index.finish();
        }
        gallery_index.page(before,limit,[&](uint32_t id){
            result.push_back({id,std::string("Фото ")+std::to_string(id)});
        });
        board::Diagnostics.printf("SD_LIST ms=%lu count=%u newest=%u\n",(unsigned long)(millis()-t),unsigned(result.size()),result.empty()?0:unsigned(result.front().id));
        return result;
    }
    bool has_edit(std::uint32_t id) override {
        if(!sd_ok||transfer_mode!=Transfer::None)return false;
        sdboard::Lease readLease(sdboard::service,sdboard::Scene::Local);if(!readLease)return false;
        BusLock lock;
        CardFiles files;
        revision::Transaction<CardFiles> tx(files,id);
        return revision::edit_candidate(tx)&&!files.fault;
    }
    UiFrame edit_frame(std::uint32_t id) override {
        if(!id||id>999999||!sd_ok||transfer_mode!=Transfer::None)return {};
        sdboard::Lease readLease(sdboard::service,sdboard::Scene::Local);if(!readLease)return {};
        PowerWorkGuard work;if(!work.ok)return {};
        std::unique_ptr<uint8_t,decltype(&free)> bytes(nullptr,free);
        size_t n=0;
        bool raw=false;
        {
            BusLock lock;
            CardFiles files;
            revision::Transaction<CardFiles> tx(files,id);
            File file=card.open(tx.jpg.c_str());
            if(!file||!(n=file.size())||n>16*1024*1024)return {};
            bytes.reset(static_cast<uint8_t*>(ps_malloc(n)));
            if(!bytes||file.read(bytes.get(),n)!=n)return {};
            file.close();
            if(!revision::verify_edit(tx,bytes.get(),n,raw)||files.fault){
                message="Копия недоступна";return {};
            }
        }
        int orientation=0;
        auto img=decode_small(bytes.get(),n,240,16*1024*1024,&orientation);
        bytes.reset();
        if(img.pixels.empty())return {};
        if(orientation==2||orientation==4||orientation==5||orientation==7)
            for(int y=0;y<img.height;++y)
                std::reverse(img.pixels.begin()+y*img.width,img.pixels.begin()+(y+1)*img.width);
        constexpr unsigned turns[]={0,0,0,2,2,3,1,1,3};
        auto result=rotate_quarters(std::move(img),orientation>=1&&orientation<=8?turns[orientation]:(raw?3u:0u));
        return result?fit_frame(std::move(result.image),240,240):UiFrame{};
    }
    UiFrame preview(std::uint32_t id,const Settings& s) override {
        HW_LCD(lcdtrace::Preview tracePreview{!id};)
        const auto started=millis();
        const bool thumbnail=id && !s.shakal;
        if(thumbnail && sd_ok && transfer_mode==Transfer::None && !measure_gallery){
            for(const auto& entry:recent)if(entry.id==id && entry.filter==s.filter && entry.generation==recipe_generation()){
                UiFrame hit=entry.frame;
                HW_LCD(if(lcdtrace::current)lcdtrace::current->hit=true;)
                board::Diagnostics.printf("PHOTO_PREVIEW id=%u total_ms=%u cached=1\n",unsigned(id),unsigned(millis()-started));
                return hit;
            }
        }
        PowerWorkGuard work(id!=0);if(!work.ok)return {};
        Image image;
        if(!id){
            if(!camera_ok||transfer_mode!=Transfer::None||capture_busy())return {};
            auto* frame=esp_camera_fb_get();if(!frame)return {};
            // A frame queued before the QSXGA -> QVGA switch can still arrive.
            // Keep the previous preview until a complete QVGA JPEG is available.
            const auto actual=jpeg_dimensions(frame->buf,frame->len);
            if(frame->format!=PIXFORMAT_JPEG||!actual.matches(320,240)){
                esp_camera_fb_return(frame);return {};
            }
#if MYLO_DIAGNOSTICS
            diagnostic_frame_width=actual.width;diagnostic_frame_height=actual.height;diagnostic_jpeg_bytes=frame->len;
#endif
            image=decode_small(frame->buf,frame->len);esp_camera_fb_return(frame);
            auto rotated=rotate_counterclockwise(image);
            if(!rotated){message="Не удалось повернуть кадр";return {};}
            image=std::move(rotated.image);
        }else image=read_image(id,nullptr,0,thumbnail);
        Effects effects;effects.filter=s.filter;effects.shakal=static_cast<Shakal>(s.shakal);
        auto filtered=apply_effects(image,effects);if(!filtered){message="Не удалось обработать";return {};}
        auto fitted=thumbnail?UiFrame{std::move(filtered.image.pixels),filtered.image.width,filtered.image.height}:
            fit_frame(std::move(filtered.image),240,240);
        if(thumbnail && !fitted.pixels.empty() && !measure_gallery)
            recent[next_preview++%6]={id,s.filter,recipe_generation(),fitted};
#if MYLO_DIAGNOSTICS
        if(!id){diagnostic_preview_width=fitted.width;diagnostic_preview_height=fitted.height;}
#endif
        if(id)board::Diagnostics.printf("PHOTO_PREVIEW id=%u total_ms=%u size=%dx%d\n",unsigned(id),unsigned(millis()-started),fitted.width,fitted.height);
        return fitted;
    }
    bool save_copy(std::uint32_t id,const Settings& s) override {
        message="Запись копии недоступна";return false;
    }
    UiFrame preview_rotated(std::uint32_t id,const Settings& s,unsigned turns) override {
        if(!turns || !id)return preview(id,s);
        // Rotate first so any spatial effects remain upright.
        auto source=preview(id,Settings{});
        auto rotated=rotate_quarters({source.width,source.height,std::move(source.pixels)},turns);
        if(!rotated)return {};
        Effects effects;effects.filter=s.filter;effects.shakal=static_cast<Shakal>(s.shakal);
        auto result=apply_effects(rotated.image,effects);
        return result?fit_frame(std::move(result.image),240,240):UiFrame{};
    }
    bool save_copy_rotated(std::uint32_t id,const Settings& s,unsigned turns) override {
        message="Запись копии недоступна";return false;
    }
    bool save_effects(shot::CaptureWrite<CardFiles>& tx,std::uint32_t id,const Settings& s,const uint8_t* corrected,size_t length,unsigned turns=0) {
        PowerWorkGuard work;if(!work.ok)return false;
        if(!id||!sd_ok||transfer_mode!=Transfer::None||!sdboard::service.live())return false;
        const bool bands_applied=corrected!=nullptr;
        auto image=read_image(id,corrected,length,false,true);
        if(turns){
            auto rotated=rotate_quarters(std::move(image),turns);
            if(!rotated){message="Ошибка поворота";return false;}
            image=std::move(rotated.image);
        }
        Effects effects;effects.filter=s.filter;effects.shakal=static_cast<Shakal>(s.shakal);
        auto filtered=apply_effects(image,effects);if(!filtered)return false;
        const int quality[]{90,60,30,10};auto encoded=encode_jpeg(filtered.image,quality[s.shakal],true);if(!encoded)return false;
        BusLock lock;
        return sdboard::service.live()&&tx.copy(encoded.bytes.data(),encoded.bytes.size(),revision::recipe(effects,turns,bands_applied));
    }
    bool can_remove_photo() const override {return false;}
    bool remove_photo(std::uint32_t) override {
        message="Удаление недоступно";return false;
    }
    bool start_transfer(bool usb) override;
    bool start_pc() override;
    void stop_transfer() override;
    bool transfer_active() const override {return transfer_mode!=Transfer::None;}
    std::string transfer_url() const override {return transfer_mode==Transfer::Wifi?gallery_url_:std::string{};}
    std::string wifi_qr_payload() const override {return transfer_mode==Transfer::Wifi?wifi_payload_:std::string{};}
    std::string status() override{return message;}
    UiFrame live_frame() override {
        return preview(0,value_);
    }
    PowerStatus power_status() override {return board::power_status();}
    bool pause_usb_charge() override {
        board::Diagnostics.println("USB_CHARGE request=pause source=touch");
        return board::power_pause_usb_charge();
    }
    bool resume_usb_charge() override {
        board::Diagnostics.println("USB_CHARGE request=resume source=touch");
        return board::power_resume_usb_charge();
    }
    bool start_charge_test() override {
        if(transfer_mode!=Transfer::None||capture_busy()||held_frame||board::wifi_scan_active()||board::audio_busy()) {
            message="Проверка заряда: устройство занято";return false;
        }
#if MYLO_DIAGNOSTICS
        if(diagnostic_focus_active)return false;
#endif
        const bool ok=board::power_start_charge_test();message=ok?"Проверка заряда: до 30 минут":"Запуск заряда отклонён";return ok;
    }
    bool stop_charge_test() override {
        const bool ok=board::power_stop_charge_test();message=ok?"Заряд остановлен":"Отключите USB: заряд не проверен";return ok;
    }
} backend;
DeviceUi device_ui(backend);

const char* sleep_block_reason() {
    if(transfer_mode!=Transfer::None)return "transfer_active";
    if(board::wifi_scan_active())return "wifi_scan";
    const auto state=capture_controller.state();
    if(held_frame||state==CaptureState::Focusing||state==CaptureState::Capturing||state==CaptureState::Saving)
        return "capture_active";
    if(board::audio_busy())return "audio_active";
#if MYLO_DIAGNOSTICS
    if(diagnostic_focus_active)return "focus_probe";
#endif
    const auto power=board::power_status();
    if(!power.available||!power.adc_valid||power.control_error||(!power.charge_inhibited&&!power.charging_active)||
       power.source==PowerSource::Unknown||(power.faults_valid&&power.fault_current))return "power_unverified";
    return nullptr;
}
void drain_sleep_log() {
    const auto power=board::power_status();
    if(power.available&&power.source==PowerSource::Usb&&board::usb_link_attached())
        board::Diagnostics.tick();
}
bool pc_file_active();
bool drain_for_sleep(){
    readers.revoked=true;
    const auto started=millis();
    do {
        if(readers.idle()&&!read_timeout&&!card.close_failed&&!pc_file_active()&&
           !quarantined&&!capture_job.done&&transfer_mode==Transfer::None&&
           (!read_requests||!uxQueueMessagesWaiting(read_requests))&&
           (!read_results||!uxQueueMessagesWaiting(read_results))&&
            sdboard::service.canDetach(true)&&xSemaphoreTake(bus_mutex,0)==pdTRUE){
            xSemaphoreGive(bus_mutex);return true;
        }
        delay(1);
    }while(millis()-started<750);
    sd_ok=false;
    return false;
}
void request_boot_sleep() {
    grid::cancel();
    if(board::power_charge_test_active()&&!board::power_stop_charge_test()) {
        message="Отключите USB: сон отменён";return;
    }
    const auto blocked=sleep_block_reason();
    if(blocked || !boot_button.released() || !shutter_button.released() ||
       digitalRead(0)==LOW || digitalRead(KEY1)==LOW ||
       !mylo::idle::can_deep_sleep(board::power_status()) || !board::power_verify_sleep_hold()) {
        board::Diagnostics.printf("BOOT_SLEEP rejected reason=%s\n",blocked?blocked:"power_or_button");
        message="Сон не выполнен: устройство занято";return;
    }
    if(!board::sleep_arm_boot()) {
        board::Diagnostics.println("BOOT_SLEEP rejected reason=wakeup_config");
        message="Не удалось настроить пробуждение";return;
    }
    if(!board::audio_prepare_sleep()) {
        board::sleep_cancel_boot();board::audio_begin();
        board::Diagnostics.println("BOOT_SLEEP rejected reason=audio_shutdown");
        message="Не удалось остановить звук";return;
    }
    if(!mylo::idle::can_deep_sleep(board::power_status()) || !board::power_verify_sleep_hold()) {
        board::sleep_cancel_boot();board::audio_begin();
        board::Diagnostics.println("BOOT_SLEEP rejected reason=hold_changed");
        message="Проверка питания: сон отменён";return;
    }
    // All rejections above leave display/camera/storage available. Past this
    // point an unexpected driver failure restarts instead of leaving dead UI.
    board::Diagnostics.println("BOOT_SLEEP preparing ext1_gpio=0,17 released=1 hold_verified=1 charge_profile_changed=0");
    if(WiFi.getMode()!=WIFI_OFF&&!WiFi.mode(WIFI_OFF)) {
        board::sleep_cancel_boot();board::audio_begin();message="Не удалось выключить Wi-Fi";return;
    }
    server.stop();
#if !MYLO_USB_CDC_ONLY
    msc.mediaPresent(false);
#endif
    if(!drain_for_sleep()){
        board::sleep_cancel_boot();board::audio_begin();
        message="SD занята, сон отменён";return;
    }
    bool camera_stopped=true;
    if(camera_initialized)camera_stopped=esp_camera_deinit()==ESP_OK;
    camera_ok=false;autofocus_ok=false;
    if(!camera_stopped) {
        board::sleep_cancel_boot();board::Diagnostics.println("BOOT_SLEEP abort_restart reason=camera_deinit");
        board::sleep_note_abort(board::SleepAbort::CameraDeinit);
        drain_sleep_log();ESP.restart();return;
    }
    digitalWrite(PWDN_GPIO_NUM,HIGH);pinMode(PWDN_GPIO_NUM,OUTPUT);
    grid::invalidate(true);
    sdboard::raw_permitted=false;sdboard::service.detach();
    {BusLock lock;if(mounted)card.end();mounted=sd_ok=false;ledcWrite(2,0);display->displayOff();}
    ledcDetachPin(LCD_BL);digitalWrite(LCD_BL,LOW);pinMode(LCD_BL,OUTPUT);
    board::Diagnostics.printf("BOOT_SLEEP enter ext1_gpio=0,17 clock_valid=%d date_needs_setting=%d\n",false,false);
    // Bounded queue drain only; never wait for a disconnected USB host.
    for(unsigned i=0;i<4;++i)drain_sleep_log();
    if(const auto reason=board::sleep_enter(false,false);
       reason!=board::SleepAbort::None) {
        board::sleep_cancel_boot();
        board::Diagnostics.printf("BOOT_SLEEP abort_restart reason=%s\n",
            reason==board::SleepAbort::WakeButtonHeld?"wake_button_held":
            reason==board::SleepAbort::PowerChanged?"power_changed_at_entry":"pin_hold");
        board::sleep_note_abort(reason);
        drain_sleep_log();ESP.restart();
    }
}

void wake_charge_display(const char* reason) {
    if(!display_dark)return;
    display_dark=false;display_loss_wait=false;touch_wake_guard=true;
    idle_charge_dark.clear();
    {BusLock lock;display->displayOn();ledcWrite(2,backend.settings().brightness*255/100);}
    device_ui.show(wake_ui_state.wake(reason));device_ui.refresh();
    lv_obj_invalidate(lv_scr_act());
    board::Diagnostics.printf("DISPLAY_POWER dark=0 supervised=1 reason=%s\n",reason);
#if MYLO_SLEEP_R9_TRACE
    board::sleep_trace_display(reason,idle_touch_seen);
#endif
}
void idle_sleep_wake(const char* reason) { wake_charge_display(reason); }
std::uint8_t idle_trace_reason(const char* reason) {
    if(!reason)return 0;
    if(!strcmp(reason,"transfer_active"))return 1;
    if(!strcmp(reason,"wifi_scan"))return 2;
    if(!strcmp(reason,"capture_active"))return 3;
    if(!strcmp(reason,"audio_active"))return 4;
    if(!strcmp(reason,"focus_probe"))return 5;
    if(!strcmp(reason,"power_unverified"))return 6;
    return 255;
}
void idle_trace_record(std::uint32_t now,const PowerStatus& power,const mylo::idle::Inputs& in,
                       mylo::idle::Action action,mylo::idle::Output output,const char* reason) {
    mylo::idle::TraceRecord record{};record.at=now;record.idle_ms=idle_policy.inactivity_ms(now);
    record.work=static_cast<std::uint16_t>(in.work);record.source=static_cast<std::uint8_t>(power.source);
    record.flags=static_cast<std::uint8_t>((power.available?1:0)|(power.adc_valid?2:0)|
        (power.charge_inhibited?4:0)|(power.control_error?8:0)|(in.user?16:0)|
        (in.bootHold?32:0)|(in.dark?64:0)|(in.sleepReady?128:0));
    record.input=idle_touch_seen?4:0;
    record.supply=(power.voltage_is_battery?1:0)|(power.battery_voltage_valid?2:0)|
        (power.charging_active?4:0)|(power.usb_voltage_valid?8:0)|
        (power.faults_valid && power.fault_current?16:0)|(power.charge==ChargeState::Fault?32:0)|
        (power.usb_charge_state==UsbChargeState::Fault?64:0)|(power.usb_charge_state==UsbChargeState::TimedOut?128:0);
    record.action=static_cast<std::uint8_t>(action);record.output=static_cast<std::uint8_t>(output);
    record.reason=idle_trace_reason(reason);
    const bool changed=!idle_trace_have_last||record.work!=idle_trace_last.work||record.source!=idle_trace_last.source||
        record.supply!=idle_trace_last.supply||record.flags!=idle_trace_last.flags||record.input!=idle_trace_last.input||record.action!=idle_trace_last.action||
        record.output!=idle_trace_last.output||record.reason!=idle_trace_last.reason;
    if(changed || std::uint32_t(now-idle_trace_summary)>=30000) {
        idle_trace.push(record);idle_trace_last=record;idle_trace_have_last=true;idle_trace_summary=now;
    }
}
void request_display_off_or_sleep() {
    const auto power=board::power_status();
    if(power.available&&power.source==PowerSource::Usb) {
        const auto blocked=sleep_block_reason();
        if(blocked){message="Экран не погашен: устройство занято";return;}
        wake_ui_state.begin(device_ui.screen());
        display_dark=true;display_loss_wait=false;
        idle_charge_dark.begin();
        {BusLock lock;ledcWrite(2,0);display->displayOff();}
        board::Diagnostics.printf("DISPLAY_POWER dark=1 supervised=1 deep_sleep=0 charge_active=%d\n",power.charging_active);
        return;
    }
    request_boot_sleep();
}
void charge_display_tick(std::uint32_t now,const PowerStatus& power) {
#if MYLO_IDLE_POLICY
    if(!idle_charge_dark.active())return;
#endif
    if(!display_dark)return;
    if(power.control_error||(power.faults_valid&&power.fault_current)||
       power.usb_charge_state==UsbChargeState::Fault||power.usb_charge_state==UsbChargeState::TimedOut) {
        wake_charge_display("power_error");return;
    }
    if(power.available&&power.source==PowerSource::Usb){display_loss_wait=false;return;}
    if(!idle_charge_dark.active()){display_loss_wait=false;return;}
    if(!display_loss_wait){display_loss_wait=true;display_loss_since=now;}
    if(power.available&&power.source==PowerSource::Battery&&power.adc_valid&&power.charge_inhibited&&!power.charging_active) {
        request_boot_sleep();
        // Successful deep sleep does not return. A rejected preparation must
        // leave a visible interface, rather than an awake dark battery drain.
        wake_charge_display("battery_sleep_rejected");return;
    }
    if(std::uint32_t(now-display_loss_since)>=5000)wake_charge_display("source_unverified");
}

bool BoardBackend::start_transfer(bool usb) {
#if MYLO_USB_CDC_ONLY
    if(usb){message="USB-диск отключён.\nИспользуйте ПК по USB.";return false;}
#endif
    grid::invalidate(usb);
    if(quarantined||readers.revoked)return false;
    if(board::power_charge_test_active()){message="Сначала остановите проверку заряда";return false;}
    if(transfer_mode!=Transfer::None){message="Передача уже запущена";return false;}
    if(board::wifi_scan_active()){message="Дождитесь проверки Wi-Fi";return false;}
    if(usb && !sd_ok){message="USB недоступен: нет карты SD";return false;}
    PowerWorkGuard work;if(!work.ok){message="Зарядку не удалось приостановить";return false;}
    capture_controller.cancel();release_frame();
    if(usb) {
        if(!usb_sector_count||!sdboard::service.enter(sdboard::Scene::Msc,true)){message="USB: карта не готова";return false;}
        BusLock lock;if(!card.detach_fat()){sdboard::service.detach();sd_ok=false;message="USB: не удалось отключить карту";return false;}
        sdboard::raw_permitted=sdboard::service.rawAllowed();
        host_ejected=false;transfer_mode=Transfer::Usb;usb_publish_pending=true;transfer_power_work=true;work.retain();
        message="USB: только чтение.\nСкопируйте фотографии,\nзатем извлеките диск\nна компьютере.";return true;
    }
    if(value_.wifi_password.empty())return false;
    if(sdboard::ap_epoch==UINT64_MAX||!sdboard::service.enter(sdboard::Scene::Wifi,true)){message="Передача недоступна";return false;}
    if(!start_gallery_ap(value_.wifi_password.c_str())){sdboard::service.exit(true);message="Не удалось включить Wi-Fi";return false;}
    ++sdboard::ap_epoch;
    sdboard::ap_seen=sdboard::ap_events.load(std::memory_order_relaxed);
    transfer_mode=Transfer::Wifi;
    sdboard::service.dispatcher.select(sdboard::Surface::Http,sdboard::ap_epoch);
    wifi_payload_=std::string("WIFI:T:WPA;S:US6-MYLO;P:")+value_.wifi_password+";;";
    gallery_url_=gallery_home_url();
    message=sd_ok?"Сканируйте QR на экране":"Wi-Fi готов / нет карты SD";
    server.begin();transfer_power_work=true;work.retain();return true;
}
#include "web_gallery.inc"
#include "pc_session.inc"
void sdboard::Signals::catalogueChanged(){invalidateCatalogue=true;}
void sdboard::Signals::storageUncertain(){sd_ok=false;invalidateCatalogue=true;}
bool pc_file_active(){return bool(pc::source);}
void BoardBackend::stop_transfer() {
    if(transfer_mode==Transfer::Pc){
        pc::stop();
        const bool closed=sdboard::service.exit(true);
        if(!closed){sd_ok=false;sdboard::service.detach();}
        transfer_mode=Transfer::None;message=closed?"Передача завершена":"Проверьте SD";
        if(transfer_power_work){transfer_power_work=false;board::power_end_work();}
        return;
    }
#if !MYLO_USB_CDC_ONLY
    if(transfer_mode==Transfer::Usb) {
        if(!host_ejected){message="Сначала извлеките диск на ПК";return;}
        sdboard::raw_permitted=false;msc.mediaPresent(false);delay(100);ESP.restart();
    }
#endif
    wifi_payload_.clear();gallery_url_.clear();
    sdboard::service.dispatcher.disconnect(sdboard::Surface::Http);
    server.stop();board::wifi_stop_access_point();
    if(transfer_mode==Transfer::Wifi&&!sdboard::service.exit(true)){sd_ok=false;sdboard::service.detach();}
    transfer_mode=Transfer::None;message="Передача завершена";
    if(transfer_power_work){transfer_power_work=false;board::power_end_work();}
}
void setup_web() {
    const char* headers[]={"If-Match","Host","Origin","Sec-Fetch-Site","Content-Type","X-MYLO-Session"};
    server.collectHeaders(headers,sizeof headers/sizeof headers[0]);
    server.on("/photo",HTTP_GET,[]{
        if(!allow_gallery_request())return;
        if(!sd_ok){server.send(503,"text/plain; charset=utf-8","Нет карты SD");return;}
        sdboard::Lease readLease(sdboard::service,sdboard::Scene::Wifi);
        if(!readLease){server.send(503,"text/plain; charset=utf-8","SD недоступна");return;}
        String id=server.arg("id");if(id.isEmpty()||id.length()>6){server.send(400);return;}
        for(auto c:id)if(c<'0'||c>'9'){server.send(400);return;}
        auto number=id.toInt();if(number<1||number>999999){server.send(400);return;}
        BusLock lock;File file=card.open(photo_path(number));if(!file){server.send(404);return;}
        const String filename=photo_filename({static_cast<std::uint32_t>(number),0}).c_str();
        server.sendHeader("Content-Disposition","attachment; filename="+filename);server.streamFile(file,"image/jpeg");file.close();
    });
    server.on("/file",HTTP_GET,[]{
        if(!allow_gallery_request())return;
        if(!sd_ok){server.send(503,"text/plain; charset=utf-8","Нет карты SD");return;}
        sdboard::Lease readLease(sdboard::service,sdboard::Scene::Wifi);
        if(!readLease){server.send(503,"text/plain; charset=utf-8","SD недоступна");return;}
        String name=server.arg("name");if(!parse_photo_filename(name.c_str())){server.send(400);return;}
        BusLock lock;File file=card.open("/DCIM/100MYLO/"+name);if(!file){server.send(404);return;}
        server.sendHeader("Content-Disposition","attachment; filename="+name);server.streamFile(file,"image/jpeg");file.close();
    });
    server.on("/copies",HTTP_GET,[]{
        if(!allow_gallery_request())return;
        if(!sd_ok){server.send(503,"text/plain; charset=utf-8","Нет карты SD");return;}
        sdboard::Lease readLease(sdboard::service,sdboard::Scene::Wifi);
        if(!readLease){server.send(503,"text/plain; charset=utf-8","SD недоступна");return;}
        String id=server.arg("id"),after=server.arg("after");
        if(id.isEmpty()||id.length()>6||after.length()>4){server.send(400);return;}
        for(auto c:id)if(c<'0'||c>'9'){server.send(400);return;}
        for(auto c:after)if(c<'0'||c>'9'){server.send(400);return;}
        uint32_t original=id.toInt();if(!original||original>999999){server.send(400);return;}
        uint16_t cursor=after.toInt();String html="<!doctype html><meta charset=utf-8><h1>Копии</h1>";int shown=0;
        BusLock lock;File dir=card.open("/DCIM/100MYLO");
        if(!dir || !dir.isDirectory()){server.send(503,"text/plain; charset=utf-8","Не удалось прочитать карту");return;}
        while(shown<20){uint16_t best=10000;dir.rewindDirectory();
            for(File file=dir.openNextFile();file;file=dir.openNextFile()){
                String name=file.name();name=name.substring(name.lastIndexOf('/')+1);auto ref=parse_photo_filename(name.c_str());
                if(ref&&ref->number==original&&ref->edit>cursor&&ref->edit<best)best=ref->edit;
            }
            if(best==10000)break;String name=photo_filename({original,best}).c_str();
            html+="<p><a href='/file?name="+name+"'>"+name+"</a></p>";cursor=best;++shown;
        }
        if(shown==20)html+="<a href='/copies?id="+id+"&after="+String(cursor)+"'>Дальше</a>";
        server.send(200,"text/html; charset=utf-8",html);
    });
    server.onNotFound(serve_gallery);
}
static bool lcdUnavailable=false;
static bool lcdFaultHold=false;
static uint32_t lcdHoldAttempt=0;
static bool registerFramebuffer(){
    static_assert(LV_COLOR_DEPTH==16 && !LV_COLOR_16_SWAP && sizeof(lv_color_t)==2,"native RGB565 required");
    constexpr uint32_t count=240u*240u;
    constexpr auto caps=MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT;
    auto* a=static_cast<lv_color_t*>(heap_caps_malloc(count*sizeof(lv_color_t),caps));
    if(!a)return false;
    auto* b=static_cast<lv_color_t*>(heap_caps_malloc(count*sizeof(lv_color_t),caps));
    if(!b){heap_caps_free(a);return false;}
    static lv_disp_draw_buf_t draw;
    static lv_disp_drv_t drv;
    lv_disp_draw_buf_init(&draw,a,b,count);
    lv_disp_drv_init(&drv);
    drv.hor_res=drv.ver_res=240;
    drv.draw_buf=&draw;
    drv.full_refresh=1;
    HW_LCD(drv.monitor_cb=[](lv_disp_drv_t*,uint32_t,uint32_t pixels){lcdtrace::fb.monitor(pixels,display_dark);};)
    drv.flush_cb=[](lv_disp_drv_t* d,const lv_area_t* area,lv_color_t* pixels){
        const auto* q=d->draw_buf;
        const bool last=lv_disp_flush_is_last(d);
        const bool valid=last&&d->full_refresh&&!d->direct_mode&&q->size==count&&
            pixels&&pixels==q->buf_act&&(pixels==q->buf1||pixels==q->buf2)&&
            area->x1==0&&area->y1==0&&area->x2==239&&area->y2==239;
        HW_LCD(lcdtrace::fb.flush(valid,pixels==q->buf2);)
        HW_LCD(if(!valid&&lcdtrace::r.kind)++lcdtrace::r.bad;)
        HW_LCD(if(display_dark&&lcdtrace::r.kind)++lcdtrace::r.dark;)
        if(valid&&!display_dark){
            HW_LCD(lcdtrace::tile({0,0,240,240},pixels,true);)
            // Full refresh overwrites this whole slot before its next use.
            const auto origin=board::turn_tile(area->x2,area->y2,pixels,count);
            HW_LCD(const auto request=lcdtrace::now();)
            BusLock lock;
            HW_LCD(const auto acquired=lcdtrace::now();)
            display->draw16bitRGBBitmap(origin.x,origin.y,reinterpret_cast<uint16_t*>(pixels),240,240);
            HW_LCD(lcdtrace::sent(origin.x,origin.y,acquired-request,lcdtrace::now()-acquired,last);)
            HW_LCD(lcdtrace::fb.written(origin.x,origin.y,240,240);)
        }
        lv_disp_flush_ready(d);
    };
    if(lv_disp_drv_register(&drv))return true;
    heap_caps_free(b);heap_caps_free(a);
    return false;
}

#if MYLO_ORDINARY_REGISTERED_PROFILE || MYLO_ORDINARY_PRODUCT_PROFILE
// Keep the verified heap-backed FatFs buffers, and budget nested CP01 attach
// frames on the same serialized worker. No watchdog change.
size_t getArduinoLoopTaskStackSize(){return 16384;}
bool mylo::hwtest::registeredCheckpoint(const char* phase){
    const unsigned hwm=uxTaskGetStackHighWaterMark(nullptr);
    const auto flags=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
    const unsigned free=heap_caps_get_free_size(flags);
    const unsigned largest=heap_caps_get_largest_free_block(flags);
    const bool ok=hwm>=2048&&hwm<=16384&&free>=16384&&largest>=8192;
    board::Diagnostics.printf(MYLO_ORDINARY_PRODUCT_PROFILE?"ORDINARY_PRODUCT phase=%s ms=%lu hwm_bytes=%u heap_free=%u heap_largest=%u ok=%d\n":"ORDINARY_REGISTERED phase=%s ms=%lu hwm_bytes=%u heap_free=%u heap_largest=%u ok=%d\n",phase,(unsigned long)millis(),hwm,free,largest,ok);
    board::Diagnostics.tick(); // Best effort, bounded CDC pump; no wait for host.
    return ok;
}
#endif
void mylo_setup_marker();
void setup() {
    mylo_setup_marker();
    // A verified no-USB timer wake may re-enter deep sleep immediately.
    // Register normal-runtime callbacks only if the probe returns.
    const bool timer_usb_wake=board::sleep_probe_usb();
    sleep_wake=board::sleep_restore();
    sdboard::signals.owner=xTaskGetCurrentTaskHandle();
    WiFi.onEvent(sdboard::wifiEvent);
    display_dark=timer_usb_wake;
    board::Diagnostics.begin(115200);bus_mutex=xSemaphoreCreateMutex();
    grid::invalidate(true);
    pinMode(0,INPUT_PULLUP);
    pinMode(KEY1,INPUT_PULLUP);pinMode(AP1511B_FBC,OUTPUT);digitalWrite(AP1511B_FBC,LOW);
    pinMode(LCD_BL,OUTPUT);ledcSetup(2,20000,8);ledcAttachPin(LCD_BL,2);ledcWrite(2,display_dark?0:160);
    Wire.begin(IIC_SDA,IIC_SCL);board::power_begin();SPI.begin(SPI_SCLK,SPI_MISO,SPI_MOSI);
#if MYLO_SLEEP_R9_TRACE
    board::sleep_trace_after_power(display_dark);
#endif
#if MYLO_ORDINARY_PRODUCT_PROFILE
    product_sd::Nv::freeze();
    bool registeredResources=hwtest::registeredCheckpoint("before_mount");
#elif MYLO_ORDINARY_REGISTERED_PROFILE
    hwtest::TestNv::freezeBootWrites();
    bool registeredResources=hwtest::registeredCheckpoint("before_mount");
#endif
#if MYLO_ORDINARY_CID_COMPAT_PROFILE
    board::Diagnostics.printf("ORDINARY_STACK phase=before_mount hwm_bytes=%u\n",unsigned(uxTaskGetStackHighWaterMark(nullptr)));
#endif
    bool managedProbe=false;
    {
        BusLock lock;
        display->begin();display->fillScreen(BLACK);
#if MYLO_ORDINARY_REGISTERED_PROFILE || MYLO_ORDINARY_PRODUCT_PROFILE
        mounted=registeredResources&&card.begin(SD_CS,SPI,16000000);
#else
        mounted=card.begin(SD_CS,SPI,16000000);
#endif
        if(!mounted){
            sdboard::service.observe(false,sdboard::Root::Error);
#if MYLO_ORDINARY_REGISTERED_PROFILE || MYLO_ORDINARY_PRODUCT_PROFILE
            if(!registeredResources)card.sd_fail_no_fr_once("resource-guard","/ (card.begin skipped)");
            else
#endif
            card.sd_fail_no_fr_once("card-begin","/ (card.begin returned false; FRESULT unavailable)");
            board::Diagnostics.printf("SD blocked: stage=%s fr=NA entry=%s\n",card.sd_failure_stage,card.sd_failure_path);
        }else{
            // Read-only classification before restore_album/mkdir, index and writers.
            const auto state=card.stat_file("/.MYLO");
            if(state==FR_OK){
                sdboard::service.observe(true,sdboard::Root::Private);
                managedProbe=true; // No externally witnessed NVS/SD work while holding SPI.
            }else{
#if MYLO_ORDINARY_TEST_PROFILE || MYLO_ORDINARY_PRODUCT_PROFILE
                // Diagnostic experimental driver is read-only before admission.
                // Never restore/mkdir/capture or format an unenrolled card.
                sdboard::service.observe(true,sdboard::Root::Error);
#else
                const bool legacy=state==FR_NO_FILE&&card.clean_root()&&card.clean_parent("/");
                sdboard::service.observe(true,legacy?sdboard::Root::CleanLegacy:sdboard::Root::Error);
                if(sdboard::service.restoreLegacy())sd_ok=sdboard::service.finishLegacy(restore_album());
#endif
            }
#if MYLO_ORDINARY_TEST_PROFILE
            uint8_t cid[16]{};uint64_t generation=0;
            const bool observed=sd_ordinary_probe_id(card.drive_id(),cid,&generation);
            board::Diagnostics.printf("ORDINARY_TEST profile=1 read_only_probe cid_ok=%d generation=%llu charge_unchanged=1\n",observed,(unsigned long long)generation);
#endif
        }
    }
#if MYLO_ORDINARY_CID_COMPAT_PROFILE
    {
        board::Diagnostics.printf("ORDINARY_STACK phase=after_cid hwm_bytes=%u\n",unsigned(uxTaskGetStackHighWaterMark(nullptr)));
        const auto e=sd_ordinary_compat_evidence();
        board::Diagnostics.printf("ORDINARY_CID_COMPAT mode=%u samples=%u exact=%u crc16=%u crc7_rx=%u crc7_calc=%u end_bit=%u\n",
            e.mode,e.samples,e.exact,e.crc16,e.crc7_rx,e.crc7_calc,e.end_bit);
    }
#endif
#if MYLO_ORDINARY_PRODUCT_PROFILE
    if(mounted){
        product_sd::Probe preflight;ordinary_delete::Observation observed;
        const bool observedOk=registeredResources&&product_sd::probe(sdboard::ordinaryDriver,card.drive_id(),observed,preflight);
        const auto cid=sd_ordinary_compat_evidence();
        const bool cidProof=cid.exact==1&&cid.end_bit==1&&
            ((cid.mode==1&&cid.samples==1&&cid.crc7_rx==cid.crc7_calc)||
             (cid.mode==2&&cid.samples==3&&cid.crc16==57216&&cid.crc7_rx==0&&cid.crc7_calc==46));
        const bool ready=observedOk&&cidProof;
        board::Diagnostics.printf("ORDINARY_PRODUCT CID mode=%u samples=%u exact=%u crc16=%u crc7_rx=%u crc7_calc=%u end_bit=%u\n",
            cid.mode,cid.samples,cid.exact,cid.crc16,cid.crc7_rx,cid.crc7_calc,cid.end_bit);
        nvs_stats_t stats{};const bool statsok=product_sd::Nv::stats(&stats)==ESP_OK;
        const bool admitted=ready&&managedProbe&&preflight.privateRoot&&
            sdboard::ordinaryDriver.sameMedium(observed)&&product_sd::Nv::authorize(preflight)&&
            sdboard::ordinaryDriver.sameMedium(observed);
        if(ready){
            board::Diagnostics.printf("ORDINARY_PRODUCT preflight=1 source_id=%s cid_digest=%s generation=%llu private=%d highest=%u nvs_stats_ok=%d nvs_free=%u nvs_total=%u no_auto_enrollment=1\n",
                revision::hex(preflight.id.data(),preflight.id.size()).c_str(),
                revision::hex(preflight.cid.data(),preflight.cid.size()).c_str(),
                (unsigned long long)preflight.generation,preflight.privateRoot,preflight.highest,statsok,unsigned(stats.free_entries),unsigned(stats.total_entries));
        }else board::Diagnostics.println("ORDINARY_PRODUCT preflight=0 no_auto_enrollment=1");
        // Existing product permit and journal only. Core performs its own
        // checked recovery before any dispatch or ordinary capture.
        sd_ok=admitted&&hwtest::registeredCheckpoint("before_managed_attach")&&
            sdboard::service.beginManaged(card.drive_id())&&hwtest::registeredCheckpoint("after_managed_attach");
        if(!sd_ok){
            product_sd::Nv::revoke();sdboard::service.detach();sd_ordinary_revoke(card.drive_id());
            card.sd_policy("product-admission","/","/.MYLO");
        }
        board::Diagnostics.printf("ORDINARY_PRODUCT matched_existing_permit=%d attach=%d factory=0 no_auto_enrollment=1\n",admitted,sd_ok);
    }
#else
    if(managedProbe){
#if MYLO_ORDINARY_HWTEST_PROFILE
#if MYLO_ORDINARY_REGISTERED_PROFILE
        // Never re-enroll or interpret PHOTO as a factory grant in this image.
        hwtest::Boot<sdboard::OrdinaryDriver,sdboard::OrdinaryAuthority,sdboard::Services> procedure(sdboard::ordinaryDriver,sdboard::ordinaryAuthority,sdboard::service,card.drive_id());
        const auto h=hwtest::TestNv::headroom();
        board::Diagnostics.printf("ORDINARY_REGISTERED profile=1 factory=0 boot_writes=0 nvs_free=%u nvs_total=%u\n",unsigned(h.free),unsigned(h.total));
        const auto result=registeredResources?hwtest::registeredBoot(procedure):hwtest::Stage::Blocked;
#else
        // Hold physical shutter continuously two seconds at a normal cold boot.
        // No GPIO0/BOOT strap, no remote command, no charge transition.
        const auto start=millis();
        while(digitalRead(KEY1)==LOW&&millis()-start<2000)delay(10);
        sdboard::ordinaryHooks.factoryGesture=digitalRead(KEY1)==LOW&&millis()-start>=2000;
        hwtest::Boot<sdboard::OrdinaryDriver,sdboard::OrdinaryAuthority,sdboard::Services> procedure(sdboard::ordinaryDriver,sdboard::ordinaryAuthority,sdboard::service,card.drive_id());
        const auto h=hwtest::TestNv::headroom();
        board::Diagnostics.printf("ORDINARY_HWTEST disposable_only=1 gesture=%d nvs_free=%u nvs_total=%u\n",sdboard::ordinaryHooks.factoryGesture,unsigned(h.free),unsigned(h.total));
        auto result=hwtest::Stage::Blocked;
#if MYLO_ORDINARY_CID_COMPAT_PROFILE
        const auto namespaceState=procedure.namespaceState();
        if(namespaceState==hwtest::NamespaceState::Absent&&!sdboard::ordinaryHooks.factoryGesture){
            board::Diagnostics.printf("ORDINARY_STACK phase=before_fixture hwm_bytes=%u\n",unsigned(uxTaskGetStackHighWaterMark(nullptr)));
            const bool exactFixture=hwtest::virginPreflight(procedure);
            board::Diagnostics.printf("ORDINARY_STACK phase=after_fixture hwm_bytes=%u\n",unsigned(uxTaskGetStackHighWaterMark(nullptr)));
            board::Diagnostics.printf("ORDINARY_CID_COMPAT fixture_preflight=%d namespace=%u no_enrollment=1\n",exactFixture,unsigned(namespaceState));
            // No call to boot(), arm(), provision() or admit() in this branch.
        }else
#endif
        {
#if MYLO_ORDINARY_CID_COMPAT_PROFILE
            board::Diagnostics.printf("ORDINARY_STACK phase=before_authorized_boot hwm_bytes=%u\n",unsigned(uxTaskGetStackHighWaterMark(nullptr)));
#endif
            result=hwtest::boot(procedure,sdboard::ordinaryHooks.factoryGesture);
#if MYLO_ORDINARY_CID_COMPAT_PROFILE
            board::Diagnostics.printf("ORDINARY_STACK phase=after_authorized_boot hwm_bytes=%u\n",unsigned(uxTaskGetStackHighWaterMark(nullptr)));
#endif
        }
        sdboard::ordinaryHooks.factoryGesture=false;
#endif
        sd_ok=result!=hwtest::Stage::Blocked;
        board::Diagnostics.printf("ORDINARY_HWTEST result=%u source_id=%s charge_unchanged=1\n",unsigned(result),hwtest::source);
#else
        sd_ok=sdboard::service.beginManaged(card.drive_id());
#endif
        if(!sd_ok)card.sd_policy("private-state","/","/.MYLO");
    }
#endif
#if MYLO_ORDINARY_TEST_PROFILE
    if(mounted&&!sd_ok){
        // No real acceptance or named partition in this test image; close the
        // physical diskio gate even if backend failed before observing drive.
        sd_ordinary_revoke(card.drive_id());
        board::Diagnostics.printf("ORDINARY_TEST admission=blocked photo_mutations=0\n");
    }
#endif
    if(mounted&&!sd_ok){
            if(strcmp(card.sd_failure_stage,"not-run")==0)card.sd_fail_fatfs_once("startup-policy",FR_OK,"/");
            if(card.sd_failure_is_policy) board::Diagnostics.printf("SD blocked: stage=%s fr=FR_OK entry=%s\n",card.sd_failure_stage,card.sd_failure_path);
            else if(card.sd_failure_has_fr) board::Diagnostics.printf("SD blocked: stage=%s fr=%d entry=%s\n",card.sd_failure_stage,int(card.sd_failure_code),card.sd_failure_path);
            else board::Diagnostics.printf("SD blocked: stage=%s fr=NA entry=%s\n",card.sd_failure_stage,card.sd_failure_path);
    }
    camera_initialized=camera_ok=psramFound()&&camera_begin();
#if MYLO_ORDINARY_REGISTERED_PROFILE || MYLO_ORDINARY_PRODUCT_PROFILE
    registeredResources=hwtest::registeredCheckpoint("after_camera")&&registeredResources;
#endif
    backend.begin();
#if MYLO_ORDINARY_REGISTERED_PROFILE || MYLO_ORDINARY_PRODUCT_PROFILE
    registeredResources=hwtest::registeredCheckpoint("after_backend")&&registeredResources;
#endif
    ledcWrite(2,display_dark?0:backend.settings().brightness*255/100);
    if(display_dark){BusLock lock;display->displayOff();}
    board::audio_begin();
#if !MYLO_USB_CDC_ONLY
    msc.vendorID("US6");msc.productID("MYLO SD");msc.productRevision("0.1");
    msc.onRead([](uint32_t lba,uint32_t offset,void*buffer,uint32_t length)->int32_t{
        shot::ReaderGate::Lease lease(readers);
        if(!lease.ok)return -1;
        msc_last_lba=lba;
        if(!sdboard::raw_permitted.load()||transfer_mode!=Transfer::Usb||offset||!length||length%512||lba>=usb_sector_count||length/512>usb_sector_count-lba){
            ++msc_errors;return -1;
        }
        if(read_timeout||length>sizeof sector_buffer){++msc_errors;return -1;}
        const ReadRequest req{lba,length/512};
        if(++msc_calls==1)msc_first_ms=millis()-msc_publish_ms;
        bool ok=false;
        readers.pending=true;
        if(!xQueueSend(read_requests,&req,0)){
            readers.pending=false;read_timeout=true;++msc_errors;return -1;
        }
        if(!xQueueReceive(read_results,&ok,pdMS_TO_TICKS(500))){
            read_timeout=true;++msc_errors;return -1;
        }
        if(!ok){++msc_errors;return -1;}
        memcpy(buffer,sector_buffer,length);
        msc_last_ms=millis()-msc_publish_ms;
        return length;});
    // USBMSC::begin requires a write handler even for a read-only medium.
    msc.onWrite([](uint32_t,uint32_t,uint8_t*,uint32_t)->int32_t{++msc_writes;return -1;});
    msc.onStartStop([](uint8_t,bool start,bool eject){
        if(eject&&!start&&transfer_mode==Transfer::Usb){msc.mediaPresent(false);host_ejected=true;}
        return true;});
    if(sd_ok&&sdboard::service.state()==mylo::volume_lifecycle::Boot::LegacyReady&&card.sectorSize()==512&&start_reader()){usb_sector_count=card.numSectors();if(!msc.begin(usb_sector_count,512))usb_sector_count=0;}msc.mediaPresent(false);
#endif
    USB.begin();setup_web();
#if MYLO_ORDINARY_REGISTERED_PROFILE || MYLO_ORDINARY_PRODUCT_PROFILE
    registeredResources=hwtest::registeredCheckpoint("after_usb_web")&&registeredResources;
#endif
    lv_init();
    if(!registerFramebuffer()){
        lcdUnavailable=true;
        ledcWrite(2,0);
        // No UI to supervise charging. Retain the work hold until restart.
        lcdHoldAttempt=millis();
        lcdFaultHold=board::power_begin_work();
        board::Diagnostics.printf("LCD_FB init_failed=1 hold=%d disconnect_usb=1\n",lcdFaultHold);
#if MYLO_ORDINARY_PRODUCT_PROFILE
        product_sd::Nv::revoke();sdboard::service.detach();sd_ok=false;
        board::Diagnostics.println("ORDINARY_PRODUCT admission=blocked photo_mutations=0");
#elif MYLO_ORDINARY_REGISTERED_PROFILE
        sdboard::service.detach();sd_ok=false;
        board::Diagnostics.println("ORDINARY_REGISTERED admission=blocked photo_mutations=0");
#endif
        return;
    }
#if MYLO_ORDINARY_REGISTERED_PROFILE || MYLO_ORDINARY_PRODUCT_PROFILE
    registeredResources=hwtest::registeredCheckpoint("after_framebuffer")&&registeredResources;
#endif
    HW_LCD(board::Diagnostics.printf("LCD_FB init=1 psram=2x115200 free=%u largest=%u\n",
        unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)));)
    static lv_indev_drv_t input;lv_indev_drv_init(&input);input.type=LV_INDEV_TYPE_POINTER;
    input.read_cb=[](lv_indev_drv_t*,lv_indev_data_t*data){data->state=LV_INDEV_STATE_RELEASED;Wire.beginTransmission(0x15);Wire.write(0x02);
        const bool received=Wire.endTransmission(false)==0&&Wire.requestFrom(0x15,5)==5;
        pc::note_touch(received);
        if(!received)return;
        uint8_t touches=Wire.read(),xh=Wire.read(),xl=Wire.read(),yh=Wire.read(),yl=Wire.read();
        const int raw_x=((xh&15)<<8)|xl, raw_y=((yh&15)<<8)|yl;
        board::DisplayPoint point{};
        const bool pressed=touches && board::touch_to_display(raw_x,raw_y,point);
        if(touch_wake_guard){if(!touches)touch_wake_guard=false;return;}
        if(display_dark){
            if(!pressed)return;
            // The callback only records input. Policy is updated once in loop().
            idle_touch_seen=true;
            return;
        }
        if(pressed)idle_touch_seen=true;
        if(pressed){data->point.x=point.x;data->point.y=point.y;data->state=LV_INDEV_STATE_PRESSED;}
#if MYLO_DIAGNOSTICS
        static bool was_pressed=false;
        if(pressed!=was_pressed){
            if(pressed)board::Diagnostics.printf("TOUCH down raw=%d,%d screen=%d,%d rotation=%u\n",raw_x,raw_y,point.x,point.y,board::display_rotation);
            else board::Diagnostics.println("TOUCH up");
            was_pressed=pressed;
        }
#endif
    };lv_indev_drv_register(&input);
    message=camera_ok?(sd_ok?"Готово":(mounted?"Проверьте SD на ПК":"Нет карты SD")):"OV5640 не найдена";
    if(sleep_wake.abort_reason!=board::SleepAbort::None)message="Сон отменён: выполнен перезапуск";
    device_ui.create();last_tick=millis();
#if MYLO_ORDINARY_PRODUCT_PROFILE
    registeredResources=hwtest::registeredCheckpoint("after_ui")&&registeredResources;
    if(sd_ok&&camera_ok&&registeredResources&&sdboard::backend.attached()&&
       sdboard::service.state()==mylo::volume_lifecycle::Boot::ManagedReady&&
       sdboard::service.readAllowed(mylo::volume_lifecycle::Scene::Local)&&product_sd::Nv::writesAllowed()){
        board::Diagnostics.println("ORDINARY_PRODUCT admission=ready photo_mutations=1 factory=0 no_auto_enrollment=1");
    }else{
        product_sd::Nv::revoke();sdboard::service.detach();sd_ok=false;
        board::Diagnostics.println("ORDINARY_PRODUCT admission=blocked photo_mutations=0");
    }
#elif MYLO_ORDINARY_REGISTERED_PROFILE
    registeredResources=hwtest::registeredCheckpoint("after_ui")&&registeredResources;
    if(sd_ok&&camera_ok&&registeredResources&&sdboard::backend.attached()&&
       sdboard::service.state()==mylo::volume_lifecycle::Boot::ManagedReady&&
       sdboard::service.readAllowed(mylo::volume_lifecycle::Scene::Local)){
        // No transfer dispatcher runs until setup returns. All boot-time FAT
        // and journal writes were fenced; only the ordinary confirmed workflow
        // may now write this already registered exact disposable fixture.
        hwtest::TestNv::enableOrdinaryOperations();
        board::Diagnostics.println("ORDINARY_REGISTERED admission=ready photo_mutations=1 same_boot_only=1 factory=0");
    }else{
        sdboard::service.detach();sd_ok=false;
        message="SD TEST: boot admission blocked";
        board::Diagnostics.println("ORDINARY_REGISTERED admission=blocked photo_mutations=0");
    }
#endif
    const bool button_wakeup=sleep_wake.button_wakeup;
    boot_button.begin(millis(),digitalRead(0)==LOW,button_wakeup);
    shutter_button.begin(millis(),digitalRead(KEY1)==LOW,button_wakeup);
    board::Diagnostics.printf("BOOT_SLEEP startup reset_reason=%lu wakeup_cause=%lu boot_wakeup=%d foto_wakeup=%d sequence=%lu clock_valid=%d abort_reason=%lu sleep_enabled=1\n",(unsigned long)sleep_wake.reset_reason,(unsigned long)sleep_wake.wakeup_cause,sleep_wake.boot_wakeup,sleep_wake.foto_wakeup,(unsigned long)sleep_wake.sequence,false,(unsigned long)sleep_wake.abort_reason);
    board::Diagnostics.printf("MYLO V1.2 diagnostic=%d PSRAM=%u camera=%d AF=%d SD=%d rotation=%u camera_preview_rotation=270\n",bool(MYLO_DIAGNOSTICS),ESP.getPsramSize(),camera_ok,autofocus_ok,sd_ok,board::display_rotation);
    board::Diagnostics.printf("DISPLAY_POWER dark=%d supervised=1 timer_usb_wake=%d\n",display_dark,timer_usb_wake);
#if MYLO_DIAGNOSTICS
    char elf_sha256[65]{};
    if(esp_ota_get_app_elf_sha256(elf_sha256,sizeof elf_sha256)==int(sizeof elf_sha256))
        board::Diagnostics.printf("BUILD_ID elf_sha256=%s\n",elf_sha256);
#endif
    const auto sd=board::sleep_diagnostics();
    board::Diagnostics.printf("SLEEP_DIAG valid=%d probes=%lu no_usb_sleep=%lu usb=%lu errors=%lu last_exit=%lu\n",sd.valid,(unsigned long)sd.probes,(unsigned long)sd.no_usb_sleep,(unsigned long)sd.usb,(unsigned long)sd.errors,(unsigned long)sd.last_exit);
    if(camera_ok&&!display_dark)board::power_awake_runtime_ready();
}
void loop() {
    if(lcdUnavailable){
        board::power_tick();
        if(!lcdFaultHold&&uint32_t(millis()-lcdHoldAttempt)>=250){
            lcdHoldAttempt=millis();
            lcdFaultHold=board::power_begin_work();
        }
        const auto power=board::power_status();
        board::usb_link_tick(power);
        if((!power.available||power.source==PowerSource::Usb)&&board::usb_link_attached())board::Diagnostics.tick();
        yield();
        return;
    }
    if(quarantined&&capture_job.join(0)){
        free(capture_job.dest);capture_job={};
        quarantined=false;release_frame();
    }
#if MYLO_AF_QSXGA_AB
    uint32_t now=millis(),elapsed=now-last_tick;last_tick=now;lv_tick_inc(elapsed);
    af_ab_clock_tick(now);
#else
    uint32_t now=millis(),elapsed=now-last_tick;last_tick=now;lv_tick_inc(elapsed);capture_controller.tick(elapsed);
#endif
    bool idle_user_activity=false;
    const bool screen_was_dark=display_dark;
    const auto boot_event=boot_button.tick(now,digitalRead(0)==LOW,sleep_block_reason()==nullptr);
    switch(boot_event) {
        case BootButtonEvent::Pressed:++boot_presses;idle_user_activity=true;if(display_dark)wake_charge_display("boot_press");board::Diagnostics.printf("BOOT_INPUT gpio=0 down presses=%lu sleep_enabled=1\n",(unsigned long)boot_presses);break;
        case BootButtonEvent::Released:++boot_releases;board::Diagnostics.printf("BOOT_INPUT gpio=0 up releases=%lu\n",(unsigned long)boot_releases);break;
        case BootButtonEvent::HoldReady:message="Отпустите BOOT для сна";device_ui.show(UiScreen::Viewfinder);board::Diagnostics.println("BOOT_SLEEP hold_ready release_required=1");break;
        case BootButtonEvent::SleepRequested:++boot_releases;backend.request_shutdown();break;
        case BootButtonEvent::Rejected:board::Diagnostics.printf("BOOT_SLEEP rejected reason=%s\n",sleep_block_reason()?sleep_block_reason():"gesture_was_busy");message="Сон недоступен: устройство занято";break;
        default:break;
    }
    const auto shutter_event=shutter_button.tick(now,digitalRead(KEY1)==LOW,screen_was_dark||display_dark);
    switch(shutter_event) {
        case ShutterButtonEvent::WakeDisplay:
        case ShutterButtonEvent::Capture:
            ++button_presses;idle_user_activity=true;
            board::Diagnostics.printf("IO17 down presses=%lu\n",(unsigned long)button_presses);
            if(shutter_event==ShutterButtonEvent::Capture)device_ui.shutter();
#if !MYLO_IDLE_POLICY
            else wake_charge_display("foto_press");
#endif
            break;
        case ShutterButtonEvent::Released:
            ++button_releases;board::Diagnostics.printf("IO17 up releases=%lu\n",(unsigned long)button_releases);
            break;
        default:break;
    }
    board::wifi_scan_tick();
    board::power_tick();
    const auto power=board::power_status();
    pc::note_battery(power);
    static ChargeSound charge_sound;
    if(charge_sound.update(power)) {
        const auto settings=backend.settings();
        const bool queued=board::audio_play_theme(settings.charge_sound,settings.volume,settings.muted);
        if(queued)charge_sound.acknowledge();
        if(queued)board::Diagnostics.printf("CHARGE_SOUND queued=1 theme=%u\n",unsigned(settings.charge_sound));
    }
    static auto previous_screen=device_ui.screen();
    if(previous_screen!=device_ui.screen()){
        if(previous_screen==UiScreen::Charge||device_ui.screen()==UiScreen::Charge)
            board::Diagnostics.printf("POWER_UI %s state=%u active=%d\n",device_ui.screen()==UiScreen::Charge?"open":"back",unsigned(power.usb_charge_state),power.charging_active);
        previous_screen=device_ui.screen();
    }
    board::usb_link_tick(power,pc::progress());
    if(transfer_mode==Transfer::Usb) {
        static uint32_t last_report=0,previous_reads=0;
        const auto reads=msc_reads.load();
        if(reads!=previous_reads){previous_reads=reads;last_report=now;}
        if(now-last_report>=1000) {
            last_report=now;
            if(host_ejected)message="Диск извлечён.\nНажмите Завершить.";
            else {
                char info[192];
                snprintf(info,sizeof info,"USB: только чтение\nПрочитано: %lu КБ\nОшибки: %lu\n%s",
                    (unsigned long)(msc_reads.load()/2),(unsigned long)msc_errors.load(),
                    read_timeout?"Нет ответа от SD":"Извлеките диск на ПК.");
                message=info;
            }
        }
    }
    // Producers only enqueue. Never touch the CDC transport on known battery
    // power or during a logical USB detach; unknown PMU data can still be
    // diagnosed through an otherwise healthy USB connection.
    const bool link_ready=(!power.available || power.source==PowerSource::Usb) && board::usb_link_attached();
    const bool pc_owned=pc::tick(link_ready,board::usb_pc_block_reason(power));
    if(!pc_owned && link_ready)board::Diagnostics.tick();
    idle_export.tick(board::Diagnostics,link_ready && !pc_owned);
    if(transfer_mode==Transfer::Wifi){
        const bool apLive=WiFi.getMode()==WIFI_AP&&WiFi.softAPIP()==gallery_ap_ip;
        sdboard::refreshBoundary(apLive);
        if(apLive){
            sdboard::service.dispatcher.poll();
            server.handleClient();
        }
    }
    // Never re-enter grid or close a retained File from a mutation/lease callback.
    if(sdboard::signals.invalidateCatalogue){
        sdboard::signals.invalidateCatalogue=false;
        grid::invalidate(true);++web_revision;
    }
    if(!pc_owned && link_ready && board::Diagnostics.command_ready()) {
        const int input=board::Diagnostics.read();
        if(input=='m'){
            board::Diagnostics.printf("MSC_TIMING calls=%u sectors=%u first_ms=%u last_ms=%u sd_ms=%u errors=%u eject=%d\n",
                unsigned(msc_calls.load()),unsigned(msc_reads.load()),unsigned(msc_first_ms.load()),unsigned(msc_last_ms.load()),
                unsigned(msc_sd_us.load()/1000),unsigned(msc_errors.load()),int(host_ejected.load()));
            board::usb_link_log_status();
        }
        if(input=='z' && sd_ok && !display_dark && transfer_mode==Transfer::None && !backend.capture_busy()){
            sdboard::Lease verifyLease(sdboard::service,sdboard::Scene::Local);
            const auto page=verifyLease?backend.photos():std::vector<UiPhoto>{};
            PowerWorkGuard work;
            if(work.ok&&!page.empty()){
                const auto id=page.front().id;
                for(unsigned edit=0;edit<2;++edit){
                    BusLock lock;
                    File f=card.open(String("/DCIM/100MYLO/")+photo_filename({id,static_cast<uint16_t>(edit)}).c_str());
                    if(!f||!f.size()||f.size()>2*1024*1024)continue;
                    const auto len=f.size();
                    auto* buf=static_cast<uint8_t*>(ps_malloc(len));
                    if(buf&&f.read(buf,len)==len){
                        const auto crc=esp_crc32_le(0,buf,len);
                        const auto image=decode_small(buf,len,320);
                        board::Diagnostics.printf("VERIFY id=%u edit=%u len=%u crc=%08x decoded=%dx%d\n",unsigned(id),edit,unsigned(len),unsigned(crc),image.width,image.height);
                        if(!edit){
                            BandJob probe;
                            probe.src=buf;probe.len=len;probe.capacity=len+262144;
                            probe.dest=static_cast<uint8_t*>(ps_malloc(probe.capacity));
                            if(probe.dest){
                                probe.run();
                                board::Diagnostics.printf("VERIFY compute_ms=%u useful=%d regenerated=%08x\n",unsigned(probe.elapsed),probe.stats.useful(),unsigned(esp_crc32_le(0,probe.dest,probe.n)));
                                free(probe.dest);
                            }
                        }
                    }
                    free(buf);
                }
            }
        }
        if(input=='k' && sd_ok && !display_dark && transfer_mode==Transfer::None && !backend.capture_busy()){
            const auto page=backend.photos();
            if(!page.empty()){
                measure_gallery=true;
                backend.preview(page.front().id,Settings{});
                measure_gallery=false;
            }
        }
        if(input=='j' && sd_ok && !display_dark && transfer_mode==Transfer::None && !backend.capture_busy()){
            PowerWorkGuard work;
            sdboard::Lease verifyLease(sdboard::service,sdboard::Scene::Local);
            if(work.ok&&verifyLease){
                backend.storage_info();
                backend.photos();
                backend.storage_info();
                backend.photos();
                BusLock lock;
                const auto t=millis();
                File dir=card.open("/DCIM/100MYLO");
                unsigned files=0;
                for(File f=dir.openNextFile();f;f=dir.openNextFile())++files;
                board::Diagnostics.printf("SD_OPEN_ALL ms=%lu files=%u\n",(unsigned long)(millis()-t),files);
            }
        }
        if(MYLO_DIAGNOSTICS || input=='i' || input=='g' || input=='s' || input=='p' || input=='v'){
        switch(input) {
        case 'i':{
            board::Diagnostics.printf("DISPLAY_POWER dark=%d supervised=1 deep_sleep=0\n",display_dark);
            board::Diagnostics.printf("BOOT_INPUT gpio=0 level=%d presses=%lu releases=%lu sleep_enabled=1\n",digitalRead(0),(unsigned long)boot_presses,(unsigned long)boot_releases);
            board::Diagnostics.printf("BOOT_SLEEP startup reset_reason=%lu wakeup_cause=%lu boot_wakeup=%d foto_wakeup=%d sequence=%lu clock_valid=%d abort_reason=%lu\n",(unsigned long)sleep_wake.reset_reason,(unsigned long)sleep_wake.wakeup_cause,sleep_wake.boot_wakeup,sleep_wake.foto_wakeup,(unsigned long)sleep_wake.sequence,false,(unsigned long)sleep_wake.abort_reason);
            board::Diagnostics.printf("PSRAM=%u free=%u camera=%d AF=%d SD=%d state=%d rotation=%u camera_preview_rotation=270\n",ESP.getPsramSize(),ESP.getFreePsram(),camera_ok,autofocus_ok,sd_ok,int(capture_controller.state()),board::display_rotation);
            board::Diagnostics.printf("BOARD diagnostic=%d IO17_presses=%lu IO17_releases=%lu audio_ready=%d audio_busy=%d audio_error=%d\n",bool(MYLO_DIAGNOSTICS),(unsigned long)button_presses,(unsigned long)button_releases,board::audio_ready(),board::audio_busy(),board::audio_last_error());
            board::wifi_log_status();
            board::power_log_status();
#if MYLO_SLEEP_R9_TRACE
            if(input=='i')board::sleep_trace_print();
#endif
            board::usb_link_log_status();
            board::Diagnostics.printf("IDLE_TRACE count=%u dropped=%lu\n",unsigned(idle_trace.size()),(unsigned long)idle_trace.dropped());
            idle_export.start(idle_trace);
            board::Diagnostics.printf("MSC active=%d sectors=%lu read=%lu errors=%lu writes_rejected=%lu last_lba=%lu ejected=%d\n",
                transfer_mode==Transfer::Usb,(unsigned long)usb_sector_count,(unsigned long)msc_reads.load(),
                (unsigned long)msc_errors.load(),(unsigned long)msc_writes.load(),(unsigned long)msc_last_lba.load(),int(host_ejected.load()));
#if MYLO_DIAGNOSTICS
            const auto settings=backend.settings();
            board::Diagnostics.printf("PREVIEW native=%ux%u jpeg_bytes=%u fitted=%ux%u filter=%d shakal=%u date=%d af_status=0x%02x probe_active=%d\n",diagnostic_frame_width,diagnostic_frame_height,unsigned(diagnostic_jpeg_bytes),diagnostic_preview_width,diagnostic_preview_height,int(settings.filter),settings.shakal,settings.date_stamp,diagnostic_af_status(),diagnostic_focus_active);
            diagnostic_af_registers();
#endif
            break;}
        case 'g':if(backend.start_charge_test())device_ui.show(UiScreen::Charge);board::power_log_status();break;
        case 's':if(board::power_charge_test_active()){backend.stop_charge_test();board::power_log_status();break;} [[fallthrough]];
        case 'p':board::Diagnostics.println("USB_CHARGE request=pause source=serial");board::power_pause_usb_charge();board::power_log_status();break;
        case 'v':board::Diagnostics.println("USB_CHARGE request=resume source=serial");board::power_resume_usb_charge();board::power_log_status();break;
#if MYLO_DIAGNOSTICS
        case 'a':diagnostic_focus_start();break;
#endif
        case 'c':backend.capture();break;
        case 'f':backend.capture_unfocused();break;
        case 't':message=board::audio_play_diagnostic()?"Проверка динамика":"Динамик недоступен";break;
        case 'r':digitalWrite(AP1511B_FBC,!digitalRead(AP1511B_FBC));break;
        case 'n':
            if(transfer_mode!=Transfer::None){board::Diagnostics.println("WIFI_SCAN rejected transfer_active");message="Сначала завершите передачу";}
            else message=board::wifi_begin_scan()?"Проверяем Wi-Fi":"Проверка Wi-Fi не запущена";
            break;
        case 'w':backend.start_transfer(false);device_ui.show_transfer();break;
        case 'u':backend.start_transfer(true);device_ui.show_transfer();break;
        case 'x':backend.stop_transfer();if(!backend.transfer_active())device_ui.show(UiScreen::Viewfinder);break;
        }
        board::Diagnostics.println(message.c_str());
        if(input=='i')board::Diagnostics.printf("DIAG_STATUS_END dropped=%lu\n",(unsigned long)board::Diagnostics.dropped());
        }else board::Diagnostics.println("Main commands: i=status, p=pause USB, v=resume USB, g=diagnostic trial, s=stop");
    }
#if MYLO_DIAGNOSTICS
    diagnostic_focus_tick(millis());
#endif
#if MYLO_AF_QSXGA_AB
    af_ab_tick();
    const auto af_poll_now=millis();
    if(capture_controller.state()==CaptureState::Focusing&&autofocus_ok&&
       capture_af_operation==capture_controller.operation()&&
       std::uint32_t(af_poll_now-capture_af_polled)>=25){
        capture_af_polled=af_poll_now;
#else
    if(capture_controller.state()==CaptureState::Focusing&&autofocus_ok&&
       capture_af_operation==capture_controller.operation()&&
       std::uint32_t(now-capture_af_polled)>=25){
        capture_af_polled=now;
#endif
#if MYLO_AF_QSXGA_AB
        auto* af_sensor=camera_ok?esp_camera_sensor_get():nullptr;
        if(!af_sensor||af_ab.operation!=capture_controller.operation()||af_ab.preparing||
           af_sensor->status.framesize!=FRAMESIZE_QSXGA){
            af_ab_abort(capture_controller.operation(),"focus_mode_lost");
        }else{
#endif
        const auto result=autofocus.pollFocus();
#if MYLO_DIAGNOSTICS
        const auto& o=autofocus.observation();
        if(o.stage!=capture_af_stage||o.status!=capture_af_status){
            diagnostic_af_observation("AF_CAPTURE protocol");
            capture_af_stage=o.stage;capture_af_status=o.status;
        }
        if(result==AfPoll::Qualified)diagnostic_af_vcm("qualified");
#if MYLO_AF_QSXGA_AB
        if(result==AfPoll::Qualified)board::Diagnostics.printf("AF_AB phase=qualified op=%llu resolution=QSXGA\n",(unsigned long long)capture_controller.operation());
#endif
#endif
        if(result==AfPoll::Qualified)capture_controller.focus_result(capture_controller.operation(),true);
        else if(result==AfPoll::Failed){
            capture_controller.focus_result(capture_controller.operation(),false);
            release_frame();
        }
#if MYLO_AF_QSXGA_AB
        }
#endif
    }
    auto announce_capture=[](const char* phase) {
        message=phase;
        if(!display_dark&&device_ui.screen()==UiScreen::Viewfinder&&backend.capture_busy()) {
            device_ui.refresh();
            lv_refr_now(nullptr);
        }
    };
    for(const auto command:capture_controller.commands())switch(command.kind){
        case CommandKind::Focus:{
            announce_capture("Держите камеру");
#if MYLO_AF_QSXGA_AB
            af_ab_begin(command.operation);
#else
#if MYLO_DIAGNOSTICS
            const int before=autofocus_ok?autofocus.getFWStatus():-1;
            if(autofocus_ok)diagnostic_af_vcm("before_af");
            const auto rc=!autofocus_ok?0xff:autofocus.Focus_Test();
            const int after=autofocus_ok?autofocus.getFWStatus():-1;
            board::Diagnostics.printf("AF_CAPTURE focus_cmd before=0x%02x rc=0x%02x after=0x%02x resolution=QVGA\n",before,rc,after);
#else
            const auto rc=!autofocus_ok?0xff:autofocus.Focus_Test();
#endif
            if(!autofocus_ok||rc!=0){
#if MYLO_DIAGNOSTICS
                diagnostic_af_observation("AF_CAPTURE start_failed");
#endif
                capture_controller.focus_result(command.operation,false);
                release_frame();
            }else{
                capture_af_operation=command.operation;capture_af_polled=millis();
                capture_af_stage=AfStage::Idle;capture_af_status=-1;
            }
#endif
            break;
        }
        case CommandKind::Capture:{announce_capture("Держите камеру");auto*s=esp_camera_sensor_get();
            const bool explicit_unfocused=capture_unfocused_operation!=0&&capture_unfocused_operation==command.operation;
            capture_unfocused_operation=0;
            const auto qualified=[&](){return explicit_unfocused||(autofocus_ok&&autofocus.verifySingleFocus());};
            const bool before=qualified();
            board::Diagnostics.printf("AF_CAPTURE capture op=%llu explicit_unfocused=%d single_qualified=%d protocol=03_07_no06\n",
                (unsigned long long)command.operation,explicit_unfocused,!explicit_unfocused&&before);
#if MYLO_DIAGNOSTICS
#if MYLO_AF_QSXGA_AB
            if(!explicit_unfocused){
                diagnostic_af_observation("AF_AB before_final_capture");
                diagnostic_af_vcm("before_final_capture");
                diagnostic_exposure_registers("before_final_capture");
            }else{
#endif
            diagnostic_af_observation("AF_CAPTURE before_qsxga");
            diagnostic_af_vcm("before_qsxga");
            diagnostic_exposure_registers("before_qsxga");
#if MYLO_AF_QSXGA_AB
            }
#endif
#endif
            const bool attempted=before&&s;
#if MYLO_AF_QSXGA_AB
            const bool prepared=camera_ok&&autofocus_ok&&!af_ab.preparing&&af_ab.operation==command.operation&&capture_af_operation==command.operation;
            const bool configured=attempted&&(explicit_unfocused?s->set_framesize(s,FRAMESIZE_QSXGA)==0:
                prepared&&s->status.framesize==FRAMESIZE_QSXGA);
#else
            const bool configured=attempted&&s->set_framesize(s,FRAMESIZE_QSXGA)==0;
#endif
            const bool after=configured&&qualified();
#if MYLO_DIAGNOSTICS
#if MYLO_AF_QSXGA_AB
            if(!explicit_unfocused){
                board::Diagnostics.printf("AF_AB phase=prepared_capture op=%llu reused_qsxga=%d single_qualified=%d\n",(unsigned long long)command.operation,configured,after);
                diagnostic_af_observation("AF_AB prepared_capture");
                diagnostic_af_vcm("prepared_capture");
                diagnostic_exposure_registers("prepared_capture");
            }else{
#endif
            board::Diagnostics.printf("AF_CAPTURE resolution=QSXGA configured=%d af_status=0x%02x single_qualified=%d\n",configured,diagnostic_af_status(),!explicit_unfocused&&after);
            diagnostic_af_observation("AF_CAPTURE after_qsxga");
            diagnostic_af_vcm(configured?"after_qsxga":"qsxga_not_configured");
            diagnostic_exposure_registers("after_qsxga");
#if MYLO_AF_QSXGA_AB
            }
#endif
#endif
            const unsigned w=resolution[FRAMESIZE_QSXGA].width,h=resolution[FRAMESIZE_QSXGA].height;
            if(configured&&after){
                QsxgaSettle settle;const auto start=millis();
                for(unsigned i=0;i<QsxgaSettle::max_attempts&&std::uint32_t(millis()-start)<5000;++i){
                    if(!qualified()){
#if MYLO_DIAGNOSTICS
                        diagnostic_af_observation("AF_CAPTURE before_frame_unqualified");
#endif
                        break;
                    }
                    auto*f=esp_camera_fb_get();if(!f)break;
                    const auto size=jpeg_dimensions(f->buf,f->len);
                    const bool valid=f->format==PIXFORMAT_JPEG&&size.matches(w,h);
                    const auto action=settle.observe(valid);
#if MYLO_DIAGNOSTICS
                    if(valid)diagnostic_exposure_registers(action==FrameAction::Take?"final_qsxga":"settle_qsxga");
#endif
                    const bool single_current=qualified();
#if MYLO_DIAGNOSTICS
                    const auto& o=autofocus.observation();
                    board::Diagnostics.printf("AF_CAPTURE settle=%u frame=1 width=%u height=%u actual=%ux%u bytes=%u valid=%d consecutive=%u action=%d af_status=0x%02x ack=%d main=0x%02x result4=%d single_qualified=%d elapsed_ms=%lu\n",
                        i+1,unsigned(f->width),unsigned(f->height),size.width,size.height,unsigned(f->len),valid,
                        settle.accepted(),int(action),o.status,o.ack,o.command,o.live_result4,!explicit_unfocused&&single_current,(unsigned long)(millis()-start));
#endif
                    const bool current=single_current&&std::uint32_t(millis()-start)<5000;
                    if(action==FrameAction::Take&&current){held_frame=f;break;}
                    esp_camera_fb_return(f);
                    if(!current||action==FrameAction::Fail)break;
                }
            }
            const bool ok=configured&&held_frame&&held_frame->format==PIXFORMAT_JPEG&&
                jpeg_dimensions(held_frame->buf,held_frame->len).matches(w,h);
#if MYLO_AF_QSXGA_AB
            if(!ok){release_frame((attempted&&!configured)||af_ab.operation==command.operation);message="Ошибка захвата";}
#else
            if(!ok){release_frame(attempted&&!configured);message="Ошибка захвата";}
#endif
            board::Diagnostics.printf("FRAME ready=%d ms=%lu\n",ok,(unsigned long)millis());
            capture_controller.capture_result(command.operation,ok);break;}
        case CommandKind::ShutterSound:{
            const auto s=backend.settings();
            const bool queued=board::audio_play_shutter(s.volume,s.muted);
            board::Diagnostics.printf("SHUTTER ms=%lu queued=%d muted=%d volume=%u\n",(unsigned long)millis(),queued,s.muted,unsigned(s.volume));
            break;}
        case CommandKind::Save:{
            const auto save_start=millis();
            auto& job=capture_job;job={};
            // Release preview-only PSRAM before allocating the correction buffer.
            grid::invalidate(false);
            if(held_frame)job.start(*held_frame);
            announce_capture("Запись на SD");unsigned highest=0;
            const bool captureLease=sd_ok&&sdboard::service.beginCapture();
            bool scanned=false;
            {BusLock lock;CardFiles files;scanned=captureLease&&files.scan(0,&highest);}
            const auto id=scanned?sdboard::service.captureNumber(highest):0;
            CardFiles files;
            shot::CaptureWrite<CardFiles> tx(files,id);
            bool ok=false;
            {
                BusLock lock;
                if(scanned&&id&&held_frame&&sdboard::service.live()&&card.clean_root()){
                    ok=tx.begin(held_frame->buf,held_frame->len);
                }
                if(!ok)sd_ok=false;
            }
            board::Diagnostics.printf("ORIGINAL verified=%d ms=%lu\n",ok,(unsigned long)millis());
            if(!job.join(pdMS_TO_TICKS(5000))){
                // Preserve the static job and borrowed frame until a late ACK.
                quarantined=true;sd_ok=false;
                if(captureLease)sdboard::service.finishCapture(false);
                message="Проверьте SD, обработка зависла";
                capture_controller.save_result(command.operation,false);
                break;
            }
            uint8_t* corrected=job.dest;
            size_t corrected_size=0;
            bool copy_error=false;
            const auto effects=backend.settings();
            const bool render=effects.filter!=FilterId::Clean||effects.shakal;
            if(ok){
                announce_capture("Обработка");
                const uint32_t started=millis();
                const auto& stats=job.stats;
                const size_t n=job.n;
                if(n&&stats.useful()){
                    corrected_size=n;
                }
                if(!render&&corrected_size){
                    BusLock lock;
                    if(!sdboard::service.live()||!tx.copy(corrected,n,revision::recipe(Effects{},0,true)))copy_error=true;
                }
                board::Diagnostics.printf("BANDS id=%lu valid=%d mean=%d evidence=%d bytes=%lu ms=%lu\n",
                    (unsigned long)id,n!=0,stats.mean(),stats.evidence,(unsigned long)corrected_size,(unsigned long)(millis()-started));
                board::Diagnostics.printf("SAVE_CHECK id=%u compute=%u original_crc=%08x copy_crc=%08x\n",unsigned(id),unsigned(job.elapsed),
                    unsigned(esp_crc32_le(0,held_frame->buf,held_frame->len)),corrected_size?unsigned(esp_crc32_le(0,corrected,corrected_size)):0);
                if(!corrected_size){free(corrected);corrected=nullptr;}
            }
            release_frame();
            if(ok&&render) {
                announce_capture("Сохраняем копию");
                if(!backend.save_effects(tx,id,effects,corrected,corrected_size))copy_error=true;
            }
            free(corrected);job.dest=nullptr;
            if(ok){
                BusLock lock;ok=sdboard::service.live()&&tx.finish();
            }
            if(captureLease)ok=sdboard::service.finishCapture(ok)&&ok;
            if(ok)gallery_index.mark(id);else sd_ok=false;
            board::Diagnostics.printf("SAVE_DONE id=%u total_ms=%u at=%u ok=%d copy_error=%d\n",unsigned(id),unsigned(millis()-save_start),unsigned(millis()),ok,copy_error);
            message=!ok?"Проверьте SD на ПК":copy_error?"Сохранён только оригинал":"Сохранено";
            board::Diagnostics.printf("SAVE_MEM heap=%u psram=%u stack=%u\n",unsigned(ESP.getFreeHeap()),unsigned(ESP.getFreePsram()),unsigned(uxTaskGetStackHighWaterMark(nullptr)));
            capture_controller.save_result(command.operation,ok);
            // Advance LVGL past the synchronous write before starting the notice timer.
            now=millis();lv_tick_inc(now-last_tick);last_tick=now;
            if(!display_dark)device_ui.refresh();
            break;}
        case CommandKind::Cancel:
#if MYLO_AF_QSXGA_AB
            board::Diagnostics.printf("AF_AB phase=cancel op=%llu preparing=%d\n",(unsigned long long)command.operation,af_ab.preparing);
#endif
#if MYLO_DIAGNOSTICS
            diagnostic_af_observation("AF_CAPTURE cancel_or_timeout");
#endif
            capture_af_operation=0;
            if(capture_unfocused_operation!=capture_controller.operation()||
               capture_controller.state()!=CaptureState::Capturing)capture_unfocused_operation=0;
            release_frame();break;
    }
    if(capture_controller.state()==CaptureState::FocusFailed)message="Нет фокуса: повторите снимок";
    if(capture_power_work&&!backend.capture_busy()){capture_power_work=false;board::power_end_work();}
    lv_timer_handler();
    const bool sleep_requested=backend.take_shutdown_request();
    if(sleep_requested)device_ui.cancel_timer();
    if(!display_dark){static uint32_t refreshed=0;if(now-refreshed>150){device_ui.refresh();refreshed=now;}}
    // LCD and microSD share SPI. Finish every tile after the busy overlay is
    // gone before Windows can issue the first READ10. Report only when idle.
#if !MYLO_USB_CDC_ONLY
    if(usb_publish_pending && !display_dark && transfer_mode==Transfer::Usb){
        lv_obj_invalidate(lv_scr_act());
        lv_refr_now(nullptr);
        usb_publish_pending=false;
        msc_publish_ms=millis();
        msc.mediaPresent(true);
    }
#endif
#if !MYLO_IDLE_POLICY
    if(sleep_requested){
        if(MYLO_UPDATE_ACTIVE())message="Сон недоступен: устройство занято";
        else request_display_off_or_sleep();
        if(!display_dark)device_ui.show_shutdown_refusal();
    }
#endif
#if MYLO_IDLE_POLICY
    {
        mylo::idle::Inputs in;
        const bool manual_sleep=sleep_requested;
        const auto current_power=manual_sleep?board::power_status():power;
        in.power=current_power;
        in.user=idle_user_activity||idle_touch_seen||manual_sleep;
        in.dark=display_dark;
        in.updateActive=MYLO_UPDATE_ACTIVE();
        const auto idle_block=sleep_block_reason();
        in.sleepReady=idle_block==nullptr && boot_button.released() && shutter_button.released() &&
            digitalRead(0)!=LOW && digitalRead(KEY1)!=LOW;
        if(capture_power_work)in.work|=mylo::idle::Capture;
        if(transfer_mode!=Transfer::None)in.work|=mylo::idle::Usb;
        if(board::wifi_scan_active())in.work|=mylo::idle::Wifi;
        if(board::audio_busy())in.work|=mylo::idle::Audio;
        if(board::power_charge_test_active())in.work|=mylo::idle::Settings;
        if(capture_controller.state()==CaptureState::Focusing || capture_controller.state()==CaptureState::Capturing ||
           capture_controller.state()==CaptureState::Saving)in.work|=mylo::idle::Capture;
        if(grid::job||readers.busy()||read_timeout||card.close_failed||pc_file_active()||quarantined||
           (read_requests&&uxQueueMessagesWaiting(read_requests))||
           (read_results&&uxQueueMessagesWaiting(read_results)))in.work|=mylo::idle::SdWrite;
        // BOOT release and the menu request the same source-aware idle action:
        // a healthy USB source can only blank; only verified battery may sleep.
        in.bootHold=manual_sleep&&in.sleepReady&&!in.updateActive&&!in.work;
        const auto decision=idle_policy.update(now,in);
        if(manual_sleep&&(!in.bootHold||decision.blockNewWork)){
            message="Сон недоступен: устройство занято";
            device_ui.show_shutdown_refusal();
        }
        const bool wake_safety=current_power.control_error||(current_power.faults_valid&&current_power.fault_current)||
            current_power.charge==ChargeState::Fault||current_power.usb_charge_state==UsbChargeState::Fault||
            current_power.usb_charge_state==UsbChargeState::TimedOut||!current_power.available||!current_power.adc_valid||
            (display_dark&&display_loss_wait&&std::uint32_t(now-display_loss_since)>=5000);
        const char* policy_wake_reason=mylo::idle::wake_reason(wake_safety,decision.consumeInput);
        if((decision.consumeInput||wake_safety)&&display_dark)wake_charge_display(policy_wake_reason);
        mylo::idle::RuntimeState state;
        state.displayDark=display_dark;
        state.chargeDark=idle_charge_dark.active();
        state.sleepReady=in.sleepReady;
        const auto applied=idle_runtime.apply(decision.action,state);
        idle_trace_record(now,current_power,in,decision.action,applied.output,idle_block);
        idle_touch_seen=false;
        if(applied.output==mylo::idle::Output::BlankDisplay){
            wake_ui_state.begin(device_ui.screen());
            display_dark=true;display_loss_wait=false;idle_charge_dark.clear();
            {BusLock lock;ledcWrite(2,0);display->displayOff();}
            board::Diagnostics.println("DISPLAY_POWER dark=1 source=idle_policy deep_sleep=0");
        }else if(applied.output==mylo::idle::Output::WakeDisplay){
            wake_charge_display(policy_wake_reason ? policy_wake_reason :
                                (decision.warning ? "battery_warning" : "idle_policy"));
        }else if(applied.output==mylo::idle::Output::RequestDeepSleep){
            request_boot_sleep();
            // Deep sleep does not return. Any return is a rejected preparation,
            // including wake-arm failure while the display is still dark and
            // all sleep blockers remain clear.
            mylo::idle::handle_sleep_return(idle_policy,idle_runtime,millis(),display_dark,
                                             idle_sleep_wake,"idle_sleep_rejected");
            if(manual_sleep)device_ui.show_shutdown_refusal();
        }
    }
#endif
    charge_display_tick(millis(),board::power_status());
    grid::reap();
    if(display_dark||device_ui.screen()!=UiScreen::Gallery){
        if(grid::job)grid::cancel();
    }else{
        bool allowed=!pc_owned&&!usb_publish_pending&&!capture_power_work&&!held_frame&&!card.close_failed&&
            !readers.revoked&&!read_timeout&&!board::power_charge_test_active()&&
            !board::wifi_scan_active()&&!MYLO_UPDATE_ACTIVE()&&!sleep_requested&&
            power.available&&!power.control_error&&!(power.faults_valid&&power.fault_current);
        HW_LCD(if(diagnostic_focus_active)allowed=false;)
        device_ui.gallery_tick(allowed);
    }
    HW_LCD(lcdtrace::poll(board::Diagnostics,link_ready&&!pc_owned);)
    const bool quiet_dark=display_dark&&transfer_mode==Transfer::None&&
        mylo::idle::can_deep_sleep(power)&&!sleep_requested&&!idle_user_activity&&
        boot_button.released()&&shutter_button.released()&&!capture_power_work&&
        !MYLO_UPDATE_ACTIVE()&&!sleep_block_reason();
    delay(transfer_mode==Transfer::Pc?1:(quiet_dark?5:2));
}
