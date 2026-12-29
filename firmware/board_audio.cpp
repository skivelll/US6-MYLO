#include "board_diagnostics.h"
#include "board_audio.h"
#include "mylo/shutter.hpp"
#include "mylo/sound_theme.hpp"
#include "board_pins.h"
#include <Arduino.h>
#include <driver/i2s.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <algorithm>
#include <atomic>

namespace mylo::board {
namespace {
constexpr i2s_port_t port=I2S_NUM_1;
constexpr unsigned sample_rate=16000, block_frames=128, ramp_frames=160;
constexpr std::int16_t sine[]{0,12539,23170,30273,32767,30273,23170,12539,
                             0,-12539,-23170,-30273,-32767,-30273,-23170,-12539};
struct Request {unsigned milliseconds;int peak;bool diagnostic;bool shutter=false;unsigned theme=0;};
QueueHandle_t requests=nullptr;
TaskHandle_t worker_task=nullptr;
BaseType_t worker_core=0;
bool driver_installed=false; // protected by lifecycle
std::atomic<bool> ready{false}, busy{false};
// Includes queued and dequeued requests, including the dequeue -> busy gap.
std::atomic<unsigned> outstanding{0};
std::atomic<int> last_error{ESP_OK};
std::atomic<unsigned> theme_id{0};
std::atomic_flag lifecycle=ATOMIC_FLAG_INIT;
struct LifecycleGuard {
    bool acquired=!lifecycle.test_and_set();
    ~LifecycleGuard(){if(acquired)lifecycle.clear();}
};

void disable_amplifier() {
    digitalWrite(MP34DT05TR_MAX98357_EN,HIGH);
    pinMode(MP34DT05TR_MAX98357_EN,OUTPUT);
}

void report_error(const char* operation,esp_err_t error) {
    last_error=error;
    Diagnostics.printf("AUDIO error operation=%s code=%d name=%s\n",operation,int(error),esp_err_to_name(error));
}

bool write_all(const std::int16_t* samples,std::size_t bytes,std::uint32_t started,std::size_t& written) {
    std::size_t offset=0;
    while(offset<bytes){
        if(std::uint32_t(millis()-started)>=750){report_error("write_deadline",ESP_ERR_TIMEOUT);return false;}
        std::size_t count=0;
        const auto error=i2s_write(port,reinterpret_cast<const std::uint8_t*>(samples)+offset,
                                   bytes-offset,&count,pdMS_TO_TICKS(20));
        if(count>bytes-offset || count%4){report_error("write_count",ESP_ERR_INVALID_SIZE);return false;}
        offset+=count;written+=count;
        if(error!=ESP_OK){report_error("write",error);return false;}
        if(!count)vTaskDelay(1);
    }
    return true;
}

void worker(void*) {
    Request request{};
    std::int16_t samples[block_frames*2];
    for(;;){
        if(xQueueReceive(requests,&request,portMAX_DELAY)!=pdTRUE)continue;
        busy=true;last_error=ESP_OK;
        const auto started=millis();
        const unsigned frames=sample_rate*request.milliseconds/1000;
        const auto clip=shutter_clip(request.theme);
        std::size_t pcm_bytes=0,tail_bytes=0;
        bool ok=true;
        Diagnostics.printf("AUDIO start diagnostic=%d duration_ms=%u peak=%d rate=%u channels=2\n",
                      request.diagnostic,request.milliseconds,request.peak,sample_rate);
        for(unsigned position=0;position<frames && ok;){
            const unsigned count=std::min(block_frames,frames-position);
            for(unsigned i=0;i<count;++i){
                const unsigned n=position+i;
                const unsigned ramp=std::min(ramp_frames,std::min(n,frames-1-n));
                const auto value=request.shutter?clip.sample(n,request.peak):
                    static_cast<std::int16_t>(int(sine[n%16])*request.peak/32767*int(ramp)/int(ramp_frames));
                samples[i*2]=value;samples[i*2+1]=value;
            }
            ok=write_all(samples,count*4,started,pcm_bytes);position+=count;
        }
        // Queue 32 ms of silence, covering both 256-frame DMA descriptors. Do not
        // clear DMA immediately after enqueueing PCM: that can erase the beep.
        if(ok){
            for(auto& sample:samples)sample=0;
            for(unsigned i=0;i<4 && ok;++i)ok=write_all(samples,sizeof(samples),started,tail_bytes);
            if(ok)vTaskDelay(pdMS_TO_TICKS(48));
        }
        const auto clear_error=i2s_zero_dma_buffer(port);
        if(clear_error!=ESP_OK){report_error("clear_after_drain",clear_error);ok=false;}
        Diagnostics.printf("AUDIO done ok=%d diagnostic=%d pcm_bytes=%u expected=%u tail_bytes=%u elapsed_ms=%lu error=%d\n",
                      ok,request.diagnostic,unsigned(pcm_bytes),frames*4,unsigned(tail_bytes),
                      (unsigned long)(millis()-started),last_error.load());
        busy=false;
        // No driver/log work after this publication. With zero outstanding
        // requests and enqueue excluded, this task can only block on receive.
        outstanding.fetch_sub(1);
    }
}

bool enqueue(Request request) {
    LifecycleGuard guard;
    if(!guard.acquired)return false;
    if(!ready.load())return false;
    outstanding.fetch_add(1);
    if(xQueueSend(requests,&request,0)!=pdTRUE){outstanding.fetch_sub(1);return false;}
    return true;
}
} // namespace

bool audio_begin() {
    LifecycleGuard guard;
    if(!guard.acquired){Diagnostics.println("AUDIO begin already_transitioning");return false;}
    if(ready.load())return true;
    // A failed shutdown may leave an installed driver. Retry its cleanup
    // before installing again; never make a second owner for I2S1.
    if(driver_installed) {
        const auto cleanup=i2s_driver_uninstall(port);
        if(cleanup!=ESP_OK){report_error("retry_uninstall",cleanup);disable_amplifier();return false;}
        driver_installed=false;
    }
    struct FailedBeginGuard {~FailedBeginGuard(){if(!ready.load())disable_amplifier();}} failed_begin;
    // V1.2 Q4 pulls MAX98357 SD_MODE up when this shared P-MOS gate is LOW.
    // HIGH shuts down the amplifier even though I2S writes still succeed.
    digitalWrite(MP34DT05TR_MAX98357_EN,LOW);pinMode(MP34DT05TR_MAX98357_EN,OUTPUT);
    i2s_config_t config{};
    config.mode=static_cast<i2s_mode_t>(I2S_MODE_MASTER|I2S_MODE_TX);
    config.sample_rate=sample_rate;config.bits_per_sample=I2S_BITS_PER_SAMPLE_16BIT;
    config.channel_format=I2S_CHANNEL_FMT_RIGHT_LEFT;
    config.communication_format=I2S_COMM_FORMAT_STAND_I2S;
    config.dma_buf_count=2;config.dma_buf_len=256;config.tx_desc_auto_clear=true;
    auto error=i2s_driver_install(port,&config,0,nullptr);
    if(error!=ESP_OK){report_error("install",error);return false;}
    driver_installed=true;
    i2s_pin_config_t pins{};
    pins.mck_io_num=I2S_PIN_NO_CHANGE;pins.bck_io_num=MAX98357A_BCLK;
    pins.ws_io_num=MAX98357A_LRCLK;pins.data_out_num=MAX98357A_DATA;pins.data_in_num=I2S_PIN_NO_CHANGE;
    error=i2s_set_pin(port,&pins);
    if(error==ESP_OK)error=i2s_zero_dma_buffer(port);
    if(error!=ESP_OK){report_error("pins_or_initial_clear",error);if(i2s_driver_uninstall(port)==ESP_OK)driver_installed=false;return false;}
    requests=xQueueCreate(2,sizeof(Request));
    if(!requests){report_error("queue",ESP_ERR_NO_MEM);if(i2s_driver_uninstall(port)==ESP_OK)driver_installed=false;return false;}
    worker_core=xPortGetCoreID();
    if(xTaskCreatePinnedToCore(worker,"mylo_audio",3072,nullptr,1,&worker_task,worker_core)!=pdPASS){
        report_error("task",ESP_ERR_NO_MEM);vQueueDelete(requests);requests=nullptr;
        worker_task=nullptr;if(i2s_driver_uninstall(port)==ESP_OK)driver_installed=false;return false;
    }
    ready=true;last_error=ESP_OK;
    Diagnostics.println("AUDIO ready I2S1 BCLK=41 LRCLK=42 DATA=39 EN=18 active_low=1 stereo_16bit_16000");
    return true;
}
bool audio_play_success(std::uint8_t volume,bool muted) {
    if(muted || !volume)return true;
    return enqueue({100,4096*int(std::min<unsigned>(volume,100))/100,false});
}
bool audio_play_diagnostic() {return enqueue({240,4096,true});}
bool audio_play_shutter(std::uint8_t volume,bool muted) {
    return audio_play_theme(theme_id.load(),volume,muted);
}
bool audio_play_theme(std::uint8_t id,std::uint8_t volume,bool muted) {
    if(id>7)return false;
    const int peak=shutter_peak(volume,muted);
    const unsigned frames=shutter_clip(id).frames;
    if(!peak||!frames)return true;
    const unsigned ms=(frames*1000+sample_rate-1)/sample_rate;
    return enqueue({ms,peak,false,true,id});
}
bool audio_set_theme(std::uint8_t id) {
    if(id>7)return false;
    theme_id=id;
    return true;
}
bool audio_ready() {return ready.load();}
bool audio_busy() {return outstanding.load()!=0;}
int audio_last_error() {return last_error.load();}
bool audio_prepare_sleep() {
    LifecycleGuard guard;
    if(!guard.acquired)return false;
    // Refuse active/queued work without waiting or changing readiness. The
    // count increments before enqueue, so a dequeue cannot hide active work.
    if(outstanding.load()!=0 || busy.load())return false;
    // Same-core idle worker cannot run concurrently with queue destruction.
    if(worker_task && worker_core!=xPortGetCoreID())return false;
    if(worker_task && worker_task==xTaskGetCurrentTaskHandle())return false;
    ready=false;
    if(worker_task) {
        // The worker has completed every I2S/log call and can only receive
        // from an empty queue. Park it before deleting any resources it uses.
        vTaskSuspend(worker_task);
        vTaskDelete(worker_task);worker_task=nullptr;
    }
    if(requests){vQueueDelete(requests);requests=nullptr;}
    bool ok=true;
    if(driver_installed) {
        const auto stopped=i2s_stop(port);
        if(stopped!=ESP_OK){report_error("sleep_stop",stopped);ok=false;}
        const auto uninstalled=i2s_driver_uninstall(port);
        if(uninstalled!=ESP_OK){report_error("sleep_uninstall",uninstalled);ok=false;}
        else driver_installed=false;
    }
    disable_amplifier();
    if(ok)last_error=ESP_OK;
    return ok;
}
} // namespace mylo::board
