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
#include <USBMSC.h>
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
#include "af/ESP32_OV5640_AF.h"
#include "mylo/capture.hpp"
#include "mylo/device_ui.hpp"
#include "mylo/lcd_trace.hpp"
#include "mylo/gallery_index.hpp"
#include "mylo/images.hpp"
#include "mylo/transfer.hpp"
#include "mylo/focus_gate.hpp"
#include "mylo/boot_button.hpp"
#ifndef MYLO_DIAGNOSTICS
#define MYLO_DIAGNOSTICS 0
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
// TinyUSB MODE SENSE: USB export never grants the host write access.
extern "C" bool tud_msc_is_writable_cb(uint8_t) { return false; }
Arduino_DataBus* display_bus = new Arduino_HWSPI(LCD_DC, LCD_CS, LCD_SCLK, LCD_MOSI, -1);
Arduino_GFX* display = new Arduino_ST7789(display_bus, LCD_RST, board::panel_rotation, true,
                                        board::display_edge, board::display_edge);
SemaphoreHandle_t bus_mutex;
struct BusLock { BusLock(){ xSemaphoreTake(bus_mutex, portMAX_DELAY); } ~BusLock(){xSemaphoreGive(bus_mutex);} };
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
    bool clean_parent(const char* folder){
        std::string path="0:";path[0]=char('0'+_pdrv);path+=folder;
        FF_DIR dir{};
        const auto opened=f_opendir(&dir,path.c_str());
        if(result("opendir",opened,folder)!=FR_OK)return false;
        FILINFO item{};bool ok=true;
        for(unsigned i=0;;++i){
            const auto read=f_readdir(&dir,&item);
            if(result("readdir",read,folder)!=FR_OK){ok=false;break;}
            if(!item.fname[0])break;
            if(!strcasecmp(item.fname,".MYLO")||shot::residue(item.fname)){sd_policy("parent-residue",folder,item.fname);ok=false;break;}
            if(i%128==127)delay(1);
        }
        const auto closed=f_closedir(&dir);
        if(result("closedir",closed,folder)!=FR_OK){close_failed=true;return false;}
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
    bool clean_root(){
        // No physical MUT2 resolver yet. Refuse to touch private state.
        const auto private_dir=stat_file("/.MYLO");
        if(private_dir==FR_OK){sd_policy("private-state","/","/.MYLO");return false;}
        if(private_dir!=FR_NO_FILE)return false;
        const auto staged_id=stat_file("/MYLO.ID.NEW");
        if(staged_id==FR_OK){sd_policy("staged-identity","/","/MYLO.ID.NEW");return false;}
        if(staged_id!=FR_NO_FILE)return false;
        return clean_parent("/");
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
USBMSC msc;
WebServer server(80);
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
String web_prefix;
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
            ok=card.read_blocks(sector_buffer,req.lba,req.count);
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
std::optional<CivilDate> frame_date;
CaptureController capture_controller;
FocusGate focus_gate;
std::string message = "Запуск";
std::uint32_t last_tick = 0;
std::uint32_t button_presses=0,button_releases=0;
std::uint32_t boot_presses=0,boot_releases=0;
BootButton boot_button;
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
bool clock_set = false;
bool date_needs_setting = false;
static Image decoded;
#if MYLO_DIAGNOSTICS
bool diagnostic_focus_active=false, diagnostic_focus_saw_busy=false;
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
std::optional<CivilDate> clock_date(){
    if(!clock_set)return {};
    time_t now=time(nullptr);tm local{};
    if(!localtime_r(&now,&local))return {};
    return CivilDate{1900+local.tm_year,1+local.tm_mon,local.tm_mday};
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
        const auto t=millis();
        n=bands::correct(src,len,dest,capacity,stats,[](){delay(1);});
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
    if(result!=0){board::Diagnostics.println("AF_PROBE command_failed");return;}
    diagnostic_focus_active=true;diagnostic_focus_saw_busy=false;
    diagnostic_focus_last=-1;diagnostic_focus_started=millis();diagnostic_focus_polled=diagnostic_focus_started;
    message="Проверка фокуса";
}
void diagnostic_focus_tick(std::uint32_t now) {
    if(!diagnostic_focus_active || std::uint32_t(now-diagnostic_focus_polled)<25)return;
    diagnostic_focus_polled=now;
    const int state=diagnostic_af_status();
    const auto elapsed=std::uint32_t(now-diagnostic_focus_started);
    if(state!=diagnostic_focus_last){board::Diagnostics.printf("AF_PROBE status=0x%02x elapsed_ms=%lu\n",state,(unsigned long)elapsed);diagnostic_focus_last=state;}
    if(state==FW_STATUS_S_FOCUSING)diagnostic_focus_saw_busy=true;
    if(state<0){board::Diagnostics.println("AF_PROBE read_error");diagnostic_focus_active=false;message="Ошибка чтения фокуса";}
    else if(state==FW_STATUS_S_FOCUSED && elapsed>=50 &&
            (diagnostic_focus_saw_busy || diagnostic_focus_before!=FW_STATUS_S_FOCUSED)){
        board::Diagnostics.printf("AF_PROBE completed status=0x10 busy_seen=%d elapsed_ms=%lu\n",diagnostic_focus_saw_busy,(unsigned long)elapsed);
        diagnostic_focus_active=false;message="Фокус завершён: проверьте резкость";
    }else if(elapsed>=6000){
        board::Diagnostics.printf("AF_PROBE timeout status=0x%02x busy_seen=%d elapsed_ms=%lu\n",state,diagnostic_focus_saw_busy,(unsigned long)elapsed);
        diagnostic_af_registers();
        diagnostic_focus_active=false;message="Фокус не подтверждён";
    }
}
#endif
void release_frame() {
    if(quarantined)return;
    if(held_frame) {esp_camera_fb_return(held_frame);held_frame=nullptr;}
    if(camera_ok){auto* sensor=esp_camera_sensor_get();if(!sensor||sensor->set_framesize(sensor,FRAMESIZE_QVGA)!=0)camera_ok=false;}
}
void success_tone(const Settings& settings) {
    (void)board::audio_play_success(settings.volume,settings.muted);
}
#include "recipe_store.inc"
class BoardBackend : public UiBackend {
    Settings value_;
    std::string wifi_payload_, gallery_url_;
public:
    void begin() {recipes::load();Preferences prefs; prefs.begin("mylo",false);
        const String stored=prefs.getString("settings","");value_=decode_settings(stored.c_str());
        std::uint8_t sound[8];const size_t sound_size=prefs.getBytesLength("sound");
        ShutterTheme theme;
        if(stored.indexOf("\nshutter_sound=")<0&&sound_size==sizeof sound&&prefs.getBytes("sound",sound,sizeof sound)==sizeof sound&&read_theme(reinterpret_cast<const char*>(sound),sizeof sound,theme)){value_.shutter_sound=theme.id;}
        board::audio_set_theme(value_.shutter_sound);
        if(value_.wifi_password.empty()){char password[13];for(int i=0;i<12;++i)password[i]="ABCDEFGHJKLMNPQRSTUVWXYZ23456789"[esp_random()%32];password[12]=0;value_.wifi_password=password;value_.wifi_join_qr_pending=true;auto encoded=encode_settings(value_);prefs.putString("settings",encoded.c_str());}
        prefs.end();
        if(value_.date_stamp&&!clock_set){date_needs_setting=true;value_.date_stamp=false;}}
    Settings settings() override{return value_;}
    bool save_settings(const Settings& s) override {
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
        auto candidate=value_;char password[13];for(int i=0;i<12;++i)password[i]="ABCDEFGHJKLMNPQRSTUVWXYZ23456789"[esp_random()%32];password[12]=0;candidate.wifi_password=password;candidate.wifi_join_qr_pending=true;
        Preferences prefs;if(!prefs.begin("mylo",false))return false;auto encoded=encode_settings(candidate);const bool ok=prefs.putString("settings",encoded.c_str())==encoded.size();prefs.end();if(ok)value_=candidate;return ok;
    }
    bool acknowledge_wifi_join_qr() override {
        if(!value_.wifi_join_qr_pending)return true;
        auto candidate=value_;candidate.wifi_join_qr_pending=false;
        Preferences prefs;if(!prefs.begin("mylo",false))return false;
        const auto encoded=encode_settings(candidate);const bool ok=prefs.putString("settings",encoded.c_str())==encoded.size();prefs.end();
        if(ok)value_=candidate;
        return ok;
    }
    bool change_wifi_password() override {
        if(transfer_mode!=Transfer::Wifi||!provision_wifi_password())return false;
        const auto password=value_.wifi_password;
        server.stop();board::wifi_stop_access_point();
        if(!board::wifi_start_access_point(password.c_str())){message="Пароль сохранён; Wi-Fi не запустился";return false;}
        wifi_payload_=std::string("WIFI:T:WPA;S:US6-MYLO;P:")+password+";;";
        gallery_url_=std::string("http://")+WiFi.softAPIP().toString().c_str()+web_prefix.c_str();server.begin();
        message="Пароль изменён. Подключитесь по QR";return true;
    }
    void capture() override {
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
        capture_controller.press();capture_controller.release();
    }
    bool focus_failed() override {return capture_controller.state()==CaptureState::FocusFailed;}
    bool capture_busy() const override {
        const auto state=capture_controller.state();
        return quarantined || state==CaptureState::Focusing || state==CaptureState::Capturing || state==CaptureState::Saving;
    }
    void capture_unfocused() override {if(!quarantined&&camera_ok&&sd_ok&&!display_dark&&transfer_mode==Transfer::None&&!board::power_charge_test_active()){
        if(!capture_power_work){if(!board::power_begin_work())return;capture_power_work=true;}capture_controller.accept_unfocused();}}
    bool set_datetime(const std::string& text) override {
        int y,m,d,h,minute,n=0;
        if(sscanf(text.c_str(),"%d-%d-%d %d:%d%n",&y,&m,&d,&h,&minute,&n)!=5 || n!=int(text.size()) || !valid_date({y,m,d}) || h<0 || h>23 || minute<0 || minute>59)return false;
        tm value{};value.tm_year=y-1900;value.tm_mon=m-1;value.tm_mday=d;value.tm_hour=h;value.tm_min=minute;
        timeval tv{mktime(&value),0};if(settimeofday(&tv,nullptr)!=0)return false;clock_set=true;date_needs_setting=false;return true;
    }
    bool date_time_valid() override {return clock_set;}
    bool has_shoot_date(uint32_t id) override {
        if(!id||!sd_ok||transfer_mode!=Transfer::None)return false;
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
    std::string local_clock() override {
        if(!clock_set)return {};
        time_t now=time(nullptr);tm local{};char text[24]{};
        if(!localtime_r(&now,&local))return {};
        return strftime(text,sizeof(text),"%d.%m.%Y %H:%M",&local)?text:std::string{};
    }
    bool has_edit(std::uint32_t id) override {
        if(!sd_ok||transfer_mode!=Transfer::None)return false;
        BusLock lock;
        CardFiles files;
        revision::Transaction<CardFiles> tx(files,id);
        return revision::edit_candidate(tx)&&!files.fault;
    }
    UiFrame edit_frame(std::uint32_t id) override {
        if(!id||id>999999||!sd_ok||transfer_mode!=Transfer::None)return {};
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
        const bool thumbnail=id && !s.date_stamp && !s.shakal;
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
            if(frame->width!=320||frame->height!=240||frame->format!=PIXFORMAT_JPEG||
               !frame->buf||frame->len<4||frame->buf[0]!=0xff||frame->buf[1]!=0xd8||
               frame->buf[frame->len-2]!=0xff||frame->buf[frame->len-1]!=0xd9){
                esp_camera_fb_return(frame);return {};
            }
#if MYLO_DIAGNOSTICS
            diagnostic_frame_width=frame->width;diagnostic_frame_height=frame->height;diagnostic_jpeg_bytes=frame->len;
#endif
            image=decode_small(frame->buf,frame->len);esp_camera_fb_return(frame);
            auto rotated=rotate_counterclockwise(image);
            if(!rotated){message="Не удалось повернуть кадр";return {};}
            image=std::move(rotated.image);
        }else image=read_image(id,nullptr,0,thumbnail);
        Effects effects;effects.filter=s.filter;effects.shakal=static_cast<Shakal>(s.shakal);effects.date_stamp=s.date_stamp;
        if(id && s.date_stamp){BusLock lock;effects.date=read_shoot_date(id);if(!effects.date)effects.date_stamp=false;}
        else if(!id)effects.date=clock_date();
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
        // Rotate first so the stamp and any spatial effects remain upright.
        auto source=preview(id,Settings{});
        auto rotated=rotate_quarters({source.width,source.height,std::move(source.pixels)},turns);
        if(!rotated)return {};
        Effects effects;effects.filter=s.filter;effects.shakal=static_cast<Shakal>(s.shakal);
        if(s.date_stamp){BusLock lock;effects.date=read_shoot_date(id);effects.date_stamp=bool(effects.date);}
        auto result=apply_effects(rotated.image,effects);
        return result?fit_frame(std::move(result.image),240,240):UiFrame{};
    }
    bool save_copy_rotated(std::uint32_t id,const Settings& s,unsigned turns) override {
        message="Запись копии недоступна";return false;
    }
    bool save_effects(shot::CaptureWrite<CardFiles>& tx,std::uint32_t id,const Settings& s,const uint8_t* corrected,size_t length,unsigned turns=0) {
        PowerWorkGuard work;if(!work.ok)return false;
        if(!id||!sd_ok||transfer_mode!=Transfer::None)return false;
        const bool bands_applied=corrected!=nullptr;
        auto image=read_image(id,corrected,length,false,true);
        if(turns){
            auto rotated=rotate_quarters(std::move(image),turns);
            if(!rotated){message="Ошибка поворота";return false;}
            image=std::move(rotated.image);
        }
        Effects effects;effects.filter=s.filter;effects.shakal=static_cast<Shakal>(s.shakal);effects.date_stamp=s.date_stamp;
        if(s.date_stamp){BusLock lock;effects.date=read_shoot_date(id);
            if(!effects.date){message="Дата неизвестна";return false;}}
        auto filtered=apply_effects(image,effects);if(!filtered)return false;
        const int quality[]{90,60,30,10};auto encoded=encode_jpeg(filtered.image,quality[s.shakal],true);if(!encoded)return false;
        BusLock lock;
        return tx.copy(encoded.bytes.data(),encoded.bytes.size(),revision::recipe(effects,turns,bands_applied));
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
           xSemaphoreTake(bus_mutex,0)==pdTRUE){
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
    if(blocked || digitalRead(0)==LOW || !board::power_verify_sleep_hold()) {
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
    if(!board::power_verify_sleep_hold()) {
        board::sleep_cancel_boot();board::audio_begin();
        board::Diagnostics.println("BOOT_SLEEP rejected reason=hold_changed");
        message="Проверка питания: сон отменён";return;
    }
    // All rejections above leave display/camera/storage available. Past this
    // point an unexpected driver failure restarts instead of leaving dead UI.
    board::Diagnostics.println("BOOT_SLEEP preparing ext0_gpio=0 released=1 hold_verified=1 charge_profile_changed=0");
    if(WiFi.getMode()!=WIFI_OFF&&!WiFi.mode(WIFI_OFF)) {
        board::sleep_cancel_boot();board::audio_begin();message="Не удалось выключить Wi-Fi";return;
    }
    server.stop();msc.mediaPresent(false);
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
    {BusLock lock;if(mounted)card.end();mounted=sd_ok=false;ledcWrite(2,0);display->displayOff();}
    ledcDetachPin(LCD_BL);digitalWrite(LCD_BL,LOW);pinMode(LCD_BL,OUTPUT);
    board::Diagnostics.printf("BOOT_SLEEP enter ext0_gpio=0 clock_valid=%d date_needs_setting=%d\n",clock_set,date_needs_setting);
    // Bounded queue drain only; never wait for a disconnected USB host.
    for(unsigned i=0;i<4;++i)drain_sleep_log();
    if(!board::sleep_enter(clock_set,date_needs_setting)) {
        board::sleep_cancel_boot();board::Diagnostics.println("BOOT_SLEEP abort_restart reason=pin_hold");
        board::sleep_note_abort(board::SleepAbort::PinHold);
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
    grid::invalidate(usb);
    if(quarantined||readers.revoked)return false;
    if(board::power_charge_test_active()){message="Сначала остановите проверку заряда";return false;}
    if(transfer_mode!=Transfer::None){message="Передача уже запущена";return false;}
    if(board::wifi_scan_active()){message="Дождитесь проверки Wi-Fi";return false;}
    if(usb && !sd_ok){message="USB недоступен: нет карты SD";return false;}
    PowerWorkGuard work;if(!work.ok){message="Зарядку не удалось приостановить";return false;}
    capture_controller.cancel();release_frame();
    if(usb) {
        if(!usb_sector_count){message="USB: карта не готова";return false;}
        BusLock lock;if(!card.detach_fat()){message="USB: не удалось отключить карту";return false;}
        host_ejected=false;transfer_mode=Transfer::Usb;usb_publish_pending=true;transfer_power_work=true;work.retain();
        message="USB: только чтение.\nСкопируйте фотографии,\nзатем извлеките диск\nна компьютере.";return true;
    }
    if(value_.wifi_password.empty())return false;
    if(!board::wifi_start_access_point(value_.wifi_password.c_str())){message="Не удалось включить Wi-Fi";return false;}
    transfer_mode=Transfer::Wifi;
    wifi_payload_=std::string("WIFI:T:WPA;S:US6-MYLO;P:")+value_.wifi_password+";;";
    char session[36];
    snprintf(session,sizeof session,"/%08lx%08lx%08lx/",(unsigned long)esp_random(),(unsigned long)esp_random(),(unsigned long)esp_random());
    web_prefix=session;
    gallery_url_=std::string("http://")+WiFi.softAPIP().toString().c_str()+session;
    message=sd_ok?"Сканируйте QR на экране":"Wi-Fi готов / нет карты SD";
    server.begin();transfer_power_work=true;work.retain();return true;
}
#include "web_gallery.inc"
#include "pc_session.inc"
bool pc_file_active(){return bool(pc::source);}
void BoardBackend::stop_transfer() {
    if(transfer_mode==Transfer::Pc){
        pc::stop();
        transfer_mode=Transfer::None;message="Передача завершена";
        if(transfer_power_work){transfer_power_work=false;board::power_end_work();}
        return;
    }
    if(transfer_mode==Transfer::Usb) {
        if(!host_ejected){message="Сначала извлеките диск на ПК";return;}
        msc.mediaPresent(false);delay(100);ESP.restart();
    }
    wifi_payload_.clear();gallery_url_.clear();
    server.stop();board::wifi_stop_access_point();transfer_mode=Transfer::None;message="Передача завершена";
    if(transfer_power_work){transfer_power_work=false;board::power_end_work();}
}
void setup_web() {
    const char* headers[]={"If-Match"};
    server.collectHeaders(headers,1);
    server.on("/",HTTP_GET,[]{
        if(transfer_mode!=Transfer::Wifi){server.send(409);return;}
        board::Diagnostics.printf("HTTP GET / sd=%d peer=%s\n",sd_ok,server.client().remoteIP().toString().c_str());
        String html="<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'><title>US6:MYLO</title><h1>US6:MYLO</h1>";
        if(!sd_ok){html+="<p>Соединение с камерой работает.</p><p>Карта памяти не установлена. Для сохранения и передачи фотографий установите microSD.</p>";server.send(200,"text/html; charset=utf-8",html);return;}
        BusLock lock;File dir=card.open("/DCIM/100MYLO");
        if(!dir || !dir.isDirectory()){server.send(503,"text/plain; charset=utf-8","Не удалось прочитать карту");return;}
        int shown=0;std::uint32_t before=1000000;
        if(server.hasArg("before")){String arg=server.arg("before");for(auto c:arg)if(c<'0'||c>'9'){server.send(400);return;}before=arg.toInt();}
        std::uint32_t cursor=before;
        while(shown<20){std::uint32_t best=0;dir.rewindDirectory();
            for(File f=dir.openNextFile();f;f=dir.openNextFile()){String name=f.name();auto id=parse_number(name);if(!f.isDirectory()&&name.substring(name.lastIndexOf('/')+1).length()==15&&name.endsWith(".JPG")&&id<cursor&&id>best)best=id;}
            if(!best)break;html+="<p><img width='120' src='/photo?id="+String(best)+"'><br><a href='/photo?id="+String(best)+"'>Фото "+String(best)+"</a> <a href='/copies?id="+String(best)+"'>Обработанные копии</a></p>";cursor=best;++shown;}
        if(!shown)html+="<p>Снимков пока нет.</p>";
        if(shown==20)html+="<a href='/?before="+String(cursor)+"'>Дальше</a>";
        server.send(200,"text/html; charset=utf-8",html);
    });
    server.on("/photo",HTTP_GET,[]{
        if(transfer_mode!=Transfer::Wifi){server.send(409);return;}
        if(!sd_ok){server.send(503,"text/plain; charset=utf-8","Нет карты SD");return;}
        String id=server.arg("id");if(id.isEmpty()||id.length()>6){server.send(400);return;}
        for(auto c:id)if(c<'0'||c>'9'){server.send(400);return;}
        auto number=id.toInt();if(number<1||number>999999){server.send(400);return;}
        BusLock lock;File file=card.open(photo_path(number));if(!file){server.send(404);return;}
        const String filename=photo_filename({static_cast<std::uint32_t>(number),0}).c_str();
        server.sendHeader("Content-Disposition","attachment; filename="+filename);server.streamFile(file,"image/jpeg");file.close();
    });
    server.on("/file",HTTP_GET,[]{
        if(transfer_mode!=Transfer::Wifi){server.send(409);return;}
        if(!sd_ok){server.send(503,"text/plain; charset=utf-8","Нет карты SD");return;}
        String name=server.arg("name");if(!parse_photo_filename(name.c_str())){server.send(400);return;}
        BusLock lock;File file=card.open("/DCIM/100MYLO/"+name);if(!file){server.send(404);return;}
        server.sendHeader("Content-Disposition","attachment; filename="+name);server.streamFile(file,"image/jpeg");file.close();
    });
    server.on("/copies",HTTP_GET,[]{
        if(transfer_mode!=Transfer::Wifi){server.send(409);return;}
        if(!sd_ok){server.send(503,"text/plain; charset=utf-8","Нет карты SD");return;}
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

void setup() {
    const bool timer_usb_wake=board::sleep_probe_usb();
    sleep_wake=board::sleep_restore();
    display_dark=timer_usb_wake;
    clock_set=sleep_wake.clock_valid;date_needs_setting=sleep_wake.date_needs_setting;
    board::Diagnostics.begin(115200);bus_mutex=xSemaphoreCreateMutex();
    grid::invalidate(true);
    pinMode(0,INPUT_PULLUP);
    pinMode(KEY1,INPUT_PULLUP);pinMode(AP1511B_FBC,OUTPUT);digitalWrite(AP1511B_FBC,LOW);
    pinMode(LCD_BL,OUTPUT);ledcSetup(2,20000,8);ledcAttachPin(LCD_BL,2);ledcWrite(2,display_dark?0:160);
    Wire.begin(IIC_SDA,IIC_SCL);board::power_begin();SPI.begin(SPI_SCLK,SPI_MISO,SPI_MOSI);
    {
        BusLock lock;
        display->begin();display->fillScreen(BLACK);
        mounted=card.begin(SD_CS,SPI,16000000);
        if(!mounted){
            card.sd_fail_no_fr_once("card-begin","/ (card.begin returned false; FRESULT unavailable)");
            board::Diagnostics.printf("SD blocked: stage=card-begin fr=NA entry=%s\n",card.sd_failure_path);
        }else if(card.clean_root()&&card.clean_parent("/")){
            sd_ok=restore_album();
        }
        if(mounted&&!sd_ok){
            if(strcmp(card.sd_failure_stage,"not-run")==0)card.sd_fail_fatfs_once("startup-policy",FR_OK,"/");
            if(card.sd_failure_is_policy) board::Diagnostics.printf("SD blocked: stage=%s fr=FR_OK entry=%s\n",card.sd_failure_stage,card.sd_failure_path);
            else if(card.sd_failure_has_fr) board::Diagnostics.printf("SD blocked: stage=%s fr=%d entry=%s\n",card.sd_failure_stage,int(card.sd_failure_code),card.sd_failure_path);
            else board::Diagnostics.printf("SD blocked: stage=%s fr=NA entry=%s\n",card.sd_failure_stage,card.sd_failure_path);
        }
    }
    camera_initialized=camera_ok=psramFound()&&camera_begin();
    backend.begin();
    ledcWrite(2,display_dark?0:backend.settings().brightness*255/100);
    if(display_dark){BusLock lock;display->displayOff();}
    board::audio_begin();
    msc.vendorID("US6");msc.productID("MYLO SD");msc.productRevision("0.1");
    msc.onRead([](uint32_t lba,uint32_t offset,void*buffer,uint32_t length)->int32_t{
        shot::ReaderGate::Lease lease(readers);
        if(!lease.ok)return -1;
        msc_last_lba=lba;
        if(transfer_mode!=Transfer::Usb||offset||!length||length%512||lba>=usb_sector_count||length/512>usb_sector_count-lba){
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
    if(sd_ok&&card.sectorSize()==512&&start_reader()){usb_sector_count=card.numSectors();if(!msc.begin(usb_sector_count,512))usb_sector_count=0;}msc.mediaPresent(false);USB.begin();setup_web();
    lv_init();
    if(!registerFramebuffer()){
        lcdUnavailable=true;
        ledcWrite(2,0);
        // No UI to supervise charging. Retain the work hold until restart.
        lcdHoldAttempt=millis();
        lcdFaultHold=board::power_begin_work();
        board::Diagnostics.printf("LCD_FB init_failed=1 hold=%d disconnect_usb=1\n",lcdFaultHold);
        return;
    }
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
    if(date_needs_setting)message+=" / задайте дату для штампа";
    if(sleep_wake.abort_reason!=board::SleepAbort::None)message="Сон отменён: выполнен перезапуск";
    device_ui.create();last_tick=millis();
    boot_button.begin(millis(),digitalRead(0)==LOW);
    board::Diagnostics.printf("BOOT_SLEEP startup reset_reason=%lu wakeup_cause=%lu ext0_wakeup=%d sequence=%lu clock_valid=%d abort_reason=%lu sleep_enabled=1\n",(unsigned long)sleep_wake.reset_reason,(unsigned long)sleep_wake.wakeup_cause,sleep_wake.boot_wakeup,(unsigned long)sleep_wake.sequence,clock_set,(unsigned long)sleep_wake.abort_reason);
    board::Diagnostics.printf("MYLO V1.2 diagnostic=%d PSRAM=%u camera=%d AF=%d SD=%d rotation=%u camera_preview_rotation=270\n",bool(MYLO_DIAGNOSTICS),ESP.getPsramSize(),camera_ok,autofocus_ok,sd_ok,board::display_rotation);
    board::Diagnostics.printf("DISPLAY_POWER dark=%d supervised=1 timer_usb_wake=%d\n",display_dark,timer_usb_wake);
    const auto sd=board::sleep_diagnostics();
    board::Diagnostics.printf("SLEEP_DIAG valid=%d probes=%lu no_usb_sleep=%lu usb=%lu errors=%lu last_exit=%lu\n",sd.valid,(unsigned long)sd.probes,(unsigned long)sd.no_usb_sleep,(unsigned long)sd.usb,(unsigned long)sd.errors,(unsigned long)sd.last_exit);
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
    uint32_t now=millis(),elapsed=now-last_tick;last_tick=now;lv_tick_inc(elapsed);capture_controller.tick(elapsed);
    bool idle_user_activity=false;
    bool sleep_requested=false;
    const auto boot_event=boot_button.tick(now,digitalRead(0)==LOW,sleep_block_reason()==nullptr);
    switch(boot_event) {
        case BootButtonEvent::Pressed:++boot_presses;idle_user_activity=true;if(display_dark)wake_charge_display("boot_press");board::Diagnostics.printf("BOOT_INPUT gpio=0 down presses=%lu sleep_enabled=1\n",(unsigned long)boot_presses);break;
        case BootButtonEvent::Released:++boot_releases;board::Diagnostics.printf("BOOT_INPUT gpio=0 up releases=%lu\n",(unsigned long)boot_releases);break;
        case BootButtonEvent::HoldReady:message="Отпустите BOOT для сна";device_ui.show(UiScreen::Viewfinder);board::Diagnostics.println("BOOT_SLEEP hold_ready release_required=1");break;
        case BootButtonEvent::SleepRequested:device_ui.cancel_timer();++boot_releases;sleep_requested=true;break;
        case BootButtonEvent::Rejected:board::Diagnostics.printf("BOOT_SLEEP rejected reason=%s\n",sleep_block_reason()?sleep_block_reason():"gesture_was_busy");message="Сон недоступен: устройство занято";break;
        default:break;
    }
    static bool raw=true,stable=true;static uint32_t changed=0;
    bool pressed=digitalRead(KEY1);if(pressed!=raw){raw=pressed;changed=now;}
    if(now-changed>=35&&stable!=raw){stable=raw;
        if(!stable){++button_presses;idle_user_activity=true;board::Diagnostics.printf("IO17 down presses=%lu\n",(unsigned long)button_presses);if(!display_dark)device_ui.shutter();}
        else{++button_releases;board::Diagnostics.printf("IO17 up releases=%lu\n",(unsigned long)button_releases);}}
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
    board::usb_link_tick(power);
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
    const bool pc_owned=pc::tick(link_ready);
    if(!pc_owned && link_ready)board::Diagnostics.tick();
    idle_export.tick(board::Diagnostics,link_ready && !pc_owned);
    if(transfer_mode==Transfer::Wifi)server.handleClient();
    if(!pc_owned && board::Diagnostics.available()) {
        const int input=board::Diagnostics.read();
        if(input=='m'){
            board::Diagnostics.printf("MSC_TIMING calls=%u sectors=%u first_ms=%u last_ms=%u sd_ms=%u errors=%u eject=%d\n",
                unsigned(msc_calls.load()),unsigned(msc_reads.load()),unsigned(msc_first_ms.load()),unsigned(msc_last_ms.load()),
                unsigned(msc_sd_us.load()/1000),unsigned(msc_errors.load()),int(host_ejected.load()));
            board::usb_link_log_status();
        }
        if(input=='z' && sd_ok && !display_dark && transfer_mode==Transfer::None && !backend.capture_busy()){
            const auto page=backend.photos();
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
            if(work.ok){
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
            board::Diagnostics.printf("BOOT_SLEEP startup reset_reason=%lu wakeup_cause=%lu ext0_wakeup=%d sequence=%lu clock_valid=%d abort_reason=%lu\n",(unsigned long)sleep_wake.reset_reason,(unsigned long)sleep_wake.wakeup_cause,sleep_wake.boot_wakeup,(unsigned long)sleep_wake.sequence,clock_set,(unsigned long)sleep_wake.abort_reason);
            board::Diagnostics.printf("PSRAM=%u free=%u camera=%d AF=%d SD=%d state=%d rotation=%u camera_preview_rotation=270\n",ESP.getPsramSize(),ESP.getFreePsram(),camera_ok,autofocus_ok,sd_ok,int(capture_controller.state()),board::display_rotation);
            board::Diagnostics.printf("BOARD diagnostic=%d IO17_presses=%lu IO17_releases=%lu audio_ready=%d audio_busy=%d audio_error=%d\n",bool(MYLO_DIAGNOSTICS),(unsigned long)button_presses,(unsigned long)button_releases,board::audio_ready(),board::audio_busy(),board::audio_last_error());
            board::wifi_log_status();
            board::power_log_status();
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
        }else board::Diagnostics.println("Main commands: i=status, p=pause USB, v=resume USB, g=diagnostic trial, s=stop");
    }
#if MYLO_DIAGNOSTICS
    diagnostic_focus_tick(millis());
#endif
    if(capture_controller.state()==CaptureState::Focusing && autofocus_ok){auto state=autofocus.getFWStatus();
        if(focus_gate.result(capture_controller.operation(),now,state==FW_STATUS_S_FOCUSING,state==FW_STATUS_S_FOCUSED))capture_controller.focus_result(capture_controller.operation(),true);
    }else focus_gate.reset();
    auto announce_capture=[](const char* phase) {
        message=phase;
        if(!display_dark&&device_ui.screen()==UiScreen::Viewfinder&&backend.capture_busy()) {
            device_ui.refresh();
            lv_refr_now(nullptr);
        }
    };
    for(const auto command:capture_controller.commands())switch(command.kind){
        case CommandKind::Focus:announce_capture("Держите камеру");if(!autofocus_ok||autofocus.Focus_Test()!=0)capture_controller.focus_result(command.operation,false);else focus_gate.start(command.operation,millis());break;
        case CommandKind::Capture:{announce_capture("Держите камеру");auto*s=esp_camera_sensor_get();bool configured=s&&s->set_framesize(s,FRAMESIZE_QSXGA)==0;
            if(configured){for(int i=0;i<2;++i){auto*f=esp_camera_fb_get();if(f)esp_camera_fb_return(f);}held_frame=esp_camera_fb_get();}
            bool ok=configured&&held_frame&&held_frame->format==PIXFORMAT_JPEG&&held_frame->width==resolution[FRAMESIZE_QSXGA].width&&held_frame->height==resolution[FRAMESIZE_QSXGA].height;
            ok=ok&&held_frame->buf&&held_frame->len>=4&&held_frame->buf[0]==0xff&&held_frame->buf[1]==0xd8&&
                held_frame->buf[held_frame->len-2]==0xff&&held_frame->buf[held_frame->len-1]==0xd9;
            frame_date=ok?clock_date():std::nullopt;
            if(!ok){release_frame();message="Ошибка захвата";}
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
            bool scanned=false;
            {BusLock lock;CardFiles files;scanned=sd_ok&&files.scan(0,&highest);}
            const auto id=highest+1;
            CardFiles files;
            shot::CaptureWrite<CardFiles> tx(files,id);
            const auto stamp=shoot_date_text(frame_date);
            bool ok=false;
            {
                BusLock lock;
                if(scanned&&held_frame&&highest<999999&&card.clean_root()){
                    ok=tx.begin(held_frame->buf,held_frame->len);
                    if(ok&&!stamp.empty())ok=tx.stamp(stamp);
                }
                if(!ok)sd_ok=false;
            }
            board::Diagnostics.printf("ORIGINAL verified=%d ms=%lu\n",ok,(unsigned long)millis());
            if(!job.join(pdMS_TO_TICKS(5000))){
                // Preserve the static job and borrowed frame until a late ACK.
                quarantined=true;sd_ok=false;
                message="Проверьте SD, обработка зависла";
                capture_controller.save_result(command.operation,false);
                break;
            }
            uint8_t* corrected=job.dest;
            size_t corrected_size=0;
            bool copy_error=false;
            const auto effects=backend.settings();
            const bool render=effects.filter!=FilterId::Clean||effects.shakal||effects.date_stamp;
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
                    if(!tx.copy(corrected,n,revision::recipe(Effects{},0,true)))copy_error=true;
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
                BusLock lock;ok=tx.finish();
                if(ok)gallery_index.mark(id);
                else sd_ok=false;
            }
            board::Diagnostics.printf("SAVE_DONE id=%u total_ms=%u at=%u ok=%d copy_error=%d\n",unsigned(id),unsigned(millis()-save_start),unsigned(millis()),ok,copy_error);
            message=!ok?"Проверьте SD на ПК":copy_error?"Сохранён только оригинал":"Сохранено";
            board::Diagnostics.printf("SAVE_MEM heap=%u psram=%u stack=%u\n",unsigned(ESP.getFreeHeap()),unsigned(ESP.getFreePsram()),unsigned(uxTaskGetStackHighWaterMark(nullptr)));
            capture_controller.save_result(command.operation,ok);
            // Advance LVGL past the synchronous write before starting the notice timer.
            now=millis();lv_tick_inc(now-last_tick);last_tick=now;
            if(!display_dark)device_ui.refresh();
            break;}
        case CommandKind::Cancel:focus_gate.reset();release_frame();break;
    }
    if(capture_controller.state()==CaptureState::FocusFailed)message="Нет фокуса: повторите снимок";
    if(capture_power_work&&!backend.capture_busy()){capture_power_work=false;board::power_end_work();}
    lv_timer_handler();
    if(!display_dark){static uint32_t refreshed=0;if(now-refreshed>150){device_ui.refresh();refreshed=now;}}
    // LCD and microSD share SPI. Finish every tile after the busy overlay is
    // gone before Windows can issue the first READ10. Report only when idle.
    if(usb_publish_pending && !display_dark && transfer_mode==Transfer::Usb){
        lv_obj_invalidate(lv_scr_act());
        lv_refr_now(nullptr);
        usb_publish_pending=false;
        msc_publish_ms=millis();
        msc.mediaPresent(true);
    }
    if(sleep_requested){
#if !MYLO_IDLE_POLICY
        request_display_off_or_sleep();
#endif
    }
#if MYLO_IDLE_POLICY
    {
        mylo::idle::Inputs in;
        in.power=power;
        in.user=idle_user_activity||idle_touch_seen;
        in.bootHold=false;
        in.dark=display_dark;
        in.updateActive=MYLO_UPDATE_ACTIVE();
        const auto idle_block=sleep_block_reason();
        in.sleepReady=idle_block==nullptr && digitalRead(0)!=LOW;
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
        const auto decision=idle_policy.update(now,in);
        const bool wake_safety=power.control_error||(power.faults_valid&&power.fault_current)||
            power.charge==ChargeState::Fault||power.usb_charge_state==UsbChargeState::Fault||
            power.usb_charge_state==UsbChargeState::TimedOut||!power.available||!power.adc_valid||
            (display_dark&&display_loss_wait&&std::uint32_t(now-display_loss_since)>=5000);
        const char* policy_wake_reason=mylo::idle::wake_reason(wake_safety,decision.consumeInput);
        if((decision.consumeInput||wake_safety)&&display_dark)wake_charge_display(policy_wake_reason);
        mylo::idle::RuntimeState state;
        state.displayDark=display_dark;
        state.chargeDark=idle_charge_dark.active();
        state.sleepReady=in.sleepReady;
        const auto applied=idle_runtime.apply(decision.action,state);
        idle_trace_record(now,power,in,decision.action,applied.output,idle_block);
        idle_touch_seen=false;
        mylo::idle::SleepAttemptGate sleep_attempt_gate;
        if(applied.output==mylo::idle::Output::BlankDisplay){
            wake_ui_state.begin(device_ui.screen());
            display_dark=true;display_loss_wait=false;idle_charge_dark.clear();
            {BusLock lock;ledcWrite(2,0);display->displayOff();}
            board::Diagnostics.println("DISPLAY_POWER dark=1 source=idle_policy deep_sleep=0");
        }else if(applied.output==mylo::idle::Output::WakeDisplay){
            wake_charge_display(policy_wake_reason);
        }else if(applied.output==mylo::idle::Output::RequestDeepSleep){
            if(sleep_attempt_gate.claim())request_boot_sleep();
            // Deep sleep does not return. Any return is a rejected preparation,
            // including wake-arm failure while the display is still dark and
            // all sleep blockers remain clear.
            mylo::idle::handle_sleep_return(idle_policy,idle_runtime,millis(),display_dark,
                                             idle_sleep_wake,"idle_sleep_rejected");
        }
        if(boot_event==BootButtonEvent::SleepRequested){
            if(in.sleepReady&&!in.updateActive){
                if(sleep_attempt_gate.claim())request_boot_sleep();
            }else {
                message="Сон недоступен: устройство занято";
            }
            mylo::idle::handle_sleep_return(idle_policy,idle_runtime,millis(),display_dark,
                                             idle_sleep_wake,"idle_sleep_rejected");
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
    delay(transfer_mode==Transfer::Pc?1:2);
}
