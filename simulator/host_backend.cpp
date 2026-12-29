#include "host_backend.hpp"
#include "http_server.hpp"
#include "mylo/capture.hpp"
#include "mylo/shutter.hpp"
#include "mylo/sound_theme.hpp"
#include "mylo/shoot_date.hpp"
#ifdef MYLO_SDL_AUDIO
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <array>
#endif
#include "mylo/gallery.hpp"
#include "mylo/photo_store.hpp"
#include "mylo/transfer.hpp"
#include <algorithm>
#include <chrono>
#include <ctime>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <iostream>
#include <optional>
#include <stdexcept>

namespace mylo {
namespace fs=std::filesystem;
namespace {
std::string read_text(const fs::path& path) {
    std::ifstream stream(path,std::ios::binary|std::ios::ate);
    if(!stream || stream.tellg()>4096) return {};
    stream.seekg(0); return {std::istreambuf_iterator<char>(stream),{}};
}
std::vector<std::uint8_t> source_bytes(const std::string& path) {
    if(!path.empty()) {
        std::ifstream stream(path,std::ios::binary|std::ios::ate);
        const auto size=stream.tellg();
        if(!stream || size<4 || size>16*1024*1024) throw std::runtime_error("Cannot read source JPEG (maximum 16 MB)");
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
        stream.seekg(0); stream.read(reinterpret_cast<char*>(bytes.data()),size);
        if(!stream || !decode_jpeg(bytes)) throw std::runtime_error("Invalid source JPEG");
        return bytes;
    }
    // Portrait fixture matches the mounted camera. Imported JPEGs keep their own aspect.
    Image sample{480,640,std::vector<std::uint16_t>(480*640)};
    for(int y=0;y<sample.height;++y) for(int x=0;x<sample.width;++x) {
        int r=104+y/3,g=100+y/5,b=175+y/12;
        if((x-324)*(x-324)+(y-210)*(y-210)<64*64) {r=255;g=232;b=181;}
        if(y>294+std::abs(x-96)/3||y>275+std::abs(x-396)/2){r=128;g=95;b=150;}
        if(y>347+std::abs(x-250)/4){r=86;g=73;b=122;}
        if(y>394) {
            const int wave=((x/9+y*7)%13<5)?14:0;
            r=168-(y-394)/3+wave;g=132-(y-394)/4+wave;b=174-(y-394)/5+wave;
            if(std::abs(x-324)<18+(y-394)/6&&wave) {r=250;g=191;b=161;}
        }
        if(y>490+x/3||y>565+(480-x)/4){r=48;g=40;b=78;}
        sample.pixels[y*sample.width+x]=static_cast<std::uint16_t>((r*31/255)<<11|(g*63/255)<<5|(b*31/255));
    }
    auto jpeg=encode_jpeg(sample);
    if(!jpeg) throw std::runtime_error("Cannot generate simulator source");
    return std::move(jpeg.bytes);
}
class HostBackend final:public UiBackend {
#ifdef MYLO_SDL_AUDIO
    SDL_AudioDeviceID speaker_=0;
    unsigned sound_id_=0;
#endif
public:
#ifdef MYLO_SDL_AUDIO
    ~HostBackend() override { if(speaker_)SDL_CloseAudioDevice(speaker_); }
#endif
    StorageInfo storage_info() override {
        if(!transfer_.camera_access())return {StorageState::Busy};
        std::error_code error;
        const auto space=fs::space(root_,error);
        if(error)return {};
        return {StorageState::Ready,space.available,space.capacity};
    }
    HostBackend(const std::string& root,const std::string& source):root_(root),store_(root_),gallery_(root_),source_(source_bytes(source)) {
        if(root.empty()) throw std::runtime_error("Choose a private simulator card directory");
        fs::create_directories(root_);
#ifdef MYLO_SDL_AUDIO
        // Interactive simulator only. Headless snapshots never touch host audio.
        if(SDL_WasInit(SDL_INIT_VIDEO)&&SDL_InitSubSystem(SDL_INIT_AUDIO)==0){
            SDL_AudioSpec spec{};
            spec.freq=16000;spec.format=AUDIO_S16SYS;spec.channels=1;spec.samples=256;
            speaker_=SDL_OpenAudioDevice(nullptr,0,&spec,nullptr,0);
            if(speaker_)SDL_PauseAudioDevice(speaker_,0);
        }
#endif
        auto encoded=read_text(root_/"mylo-settings.txt");
        if(encoded.empty()) encoded=read_text(root_/"mylo-settings.bak");
        if(const auto* path=std::getenv("MYLO_RECIPES")){
            const auto data=read_text(fs::u8path(path));
            RecipeBytes bytes{};
            if(data.size()==bytes.size()){
                std::copy(data.begin(),data.end(),bytes.begin());
                decode_bank(bytes,recipe_bank());
            }
        }
        settings_=decode_settings(encoded);
#ifdef MYLO_SDL_AUDIO
        const char* sound_file=std::getenv("MYLO_SOUND");
        const auto sound=read_text(fs::u8path(sound_file?sound_file:"MYLO.mya"));
        ShutterTheme preset;
        if(read_theme(sound.data(),sound.size(),preset)){
            sound_id_=preset.id; settings_.volume=static_cast<std::uint8_t>(preset.volume);
        }
#endif
    }
    PowerStatus power_status() override {
        PowerStatus status;
        status.automatic_charge_enabled=true; // Same navigation, without simulated measurements.
        return status;
    }
    Settings settings() override { return settings_; }
    bool save_settings(const Settings& value) override {
        const auto candidate=normalize_settings(value);
        const auto path=root_/"mylo-settings.txt",temporary=root_/"mylo-settings.tmp",backup=root_/"mylo-settings.bak";
        std::ofstream stream(temporary,std::ios::binary|std::ios::trunc);
        stream<<encode_settings(candidate); stream.flush(); stream.close();
        if(!stream) {status_="Не удалось записать настройки";return false;}
        std::error_code ec;
        if(fs::exists(path,ec)) {
            fs::remove(backup,ec); ec.clear(); fs::rename(path,backup,ec);
            if(ec) {status_="Настройки не сохранены";return false;}
        }
        fs::rename(temporary,path,ec);
        if(ec) {
            std::error_code ignored;
            if(fs::exists(backup,ignored)) fs::rename(backup,path,ignored);
            status_="Настройки не сохранены";return false;
        }
        settings_=candidate; status_="Настройки сохранены"; return true;
    }
    void capture() override {
        if(transfer_active()) {status_="Сначала завершите передачу";return;}
        controller_.press(); controller_.release();
        std::uint32_t captured=0;
        for(;;) {
            const auto commands=controller_.commands(); if(commands.empty()) break;
            for(auto command:commands) switch(command.kind) {
            case CommandKind::Focus: controller_.focus_result(command.operation,true);break;
            case CommandKind::Capture: controller_.capture_result(command.operation,true);break;
            case CommandKind::Save: {
                const auto result=store_.save_original(source_);
                if(result) { const auto reference=parse_photo_filename(result.path.filename().string()); if(reference) captured=reference->number; status_="Снимок сохранён (симулятор)"; }
                controller_.save_result(command.operation,static_cast<bool>(result)); break;
            }
            case CommandKind::ShutterSound: {
#ifdef MYLO_SDL_AUDIO
                const int peak=shutter_peak(settings_.volume,settings_.muted);
                const auto clip=shutter_clip(sound_id_);
                if(speaker_&&peak&&clip.frames){
                    std::vector<std::int16_t> samples(clip.frames);
                    for(unsigned n=0;n<clip.frames;++n)samples[n]=clip.sample(n,peak);
                    SDL_ClearQueuedAudio(speaker_);
                    SDL_QueueAudio(speaker_,samples.data(),static_cast<Uint32>(samples.size()*sizeof(samples[0])));
                }
#endif
                break;
            }
            case CommandKind::Cancel: break;
            }
        }
        if(controller_.state()==CaptureState::Error) {
            status_="Ошибка записи, проверьте каталог";controller_.cancel();controller_.commands();return;
        }
        if(captured&&(settings_.filter!=FilterId::Clean||settings_.shakal)) {
            const auto copy=gallery_.save_derivative(captured,effects(settings_));
            status_=copy?"Оригинал и копия сохранены":"Оригинал сохранён; копия не создана";
        }
    }
    std::vector<UiPhoto> photos(std::uint32_t before,std::size_t limit) override {
        if(!transfer_.camera_access()) {status_="Передача активна";return {};}
        const auto page=gallery_.page(before,std::min(limit,std::size_t{7}));
        if(page.error!=GalleryError::None) status_="Каталог недоступен";
        std::vector<UiPhoto> result;
        for(const auto& photo:page.photos) result.push_back({photo.number,photo.path.stem().string()});
        return result;
    }
    UiFrame preview(std::uint32_t id,const Settings& settings) override {
        return preview_rotated(id,settings,0);
    }
    UiFrame preview_rotated(std::uint32_t id,const Settings& settings,unsigned turns) override {
        if(!transfer_.camera_access()) return {};
        ImageResult result;
        if(id) {
            result=gallery_.preview(id,effects(settings),240,turns);
        }
        else {
            const auto source=decode_jpeg(source_);
            if(!source) return {};
            result=apply_effects(source.image,effects(settings),240);
        }
        if(!result) {status_="Не удалось открыть фото";return {};}
        return {std::move(result.image.pixels),result.image.width,result.image.height};
    }
    bool save_copy(std::uint32_t id,const Settings& settings) override {
        return save_copy_rotated(id,settings,0);
    }
    bool save_copy_rotated(std::uint32_t id,const Settings& settings,unsigned turns) override {
        if(transfer_active()) {status_="Передача активна";return false;}
        if(!id)return false;
        const auto result=gallery_.save_derivative(id,effects(settings),turns);
        status_=result?"Копия сохранена":"Не удалось сохранить копию";return static_cast<bool>(result);
    }
    bool remove_photo(std::uint32_t id) override {
        if(transfer_active()) {status_="Передача активна";return false;}
        const bool result=gallery_.erase(id,true)==GalleryError::None;
        if(result&&!erase_legacy_sidecar(id)){status_="Снимок удалён. Ошибка очистки метаданных";return false;}
        status_=result?"Снимок удалён":"Не удалось удалить снимок";return result;
    }
    bool pc_demo_=false;
    bool start_pc() override {
        if(transfer_active()||controller_.state()!=CaptureState::Preview)return false;
        pc_demo_=true;status_="Симулятор ПК по USB\nВ приложении выберите деморежим.";
        return true;
    }
    bool start_transfer(bool usb) override {
        if(pc_demo_)return false;
        if(usb) {status_="USB доступен на плате; на ПК используйте Wi-Fi";return false;}
        if(!transfer_.request(TransferMode::Wifi,controller_.state()!=CaptureState::Preview)) {
            status_="Камера занята";return false;
        }
        drive_transfer(); return transfer_.external_access();
    }
    void stop_transfer() override {if(pc_demo_){pc_demo_=false;status_="Готово";return;}transfer_.stop();drive_transfer();}
    bool transfer_active() const override {return pc_demo_||!transfer_.camera_access();}
    std::string transfer_url() const override {return transfer_.external_access()?server_.url():std::string{};}
    std::string status() override {return status_;}
    bool set_datetime(const std::string&) override {return false;}
    bool date_time_valid() override {return false;}
    bool has_edit(std::uint32_t id) override {
        return !transfer_active()&&gallery_.has_edit(id);
    }
    UiFrame edit_frame(std::uint32_t id) override {
        if(transfer_active())return {};
        auto result=gallery_.edit_frame(id);
        if(!result){status_="Копия недоступна";return {};}
        return {std::move(result.image.pixels),result.image.width,result.image.height};
    }
    bool has_shoot_date(std::uint32_t id) override {
        return transfer_.camera_access()&&id&&id<=999999&&read_date(id).has_value();
    }
private:
    fs::path root_;
    PhotoStore store_; Gallery gallery_; Settings settings_{};
    std::vector<std::uint8_t> source_;
    CaptureController controller_; TransferController transfer_; HostGalleryServer server_;
    std::string status_="Симулятор; Space: снимок";
    fs::path date_path(std::uint32_t id) const {
        return root_/"DCIM/100MYLO"/(photo_filename({id,0})+".date");
    }
    std::optional<CivilDate> read_date(std::uint32_t id) const {
        if(!id||id>999999)return {};
        const auto path=date_path(id);
        std::error_code ec;
        if(!fs::is_regular_file(fs::symlink_status(path,ec)))return {};
        return parse_shoot_date(read_text(path));
    }
    bool erase_legacy_sidecar(std::uint32_t id) {
        const auto path=date_path(id);
        std::error_code ec;
        const auto kind=fs::symlink_status(path,ec);
        if(kind.type()==fs::file_type::not_found)return true;
        return fs::is_regular_file(kind)&&fs::remove(path,ec);
    }
    static Effects effects(const Settings& settings) {
        Effects result;result.filter=settings.filter;result.shakal=static_cast<Shakal>(settings.shakal);
        return result;
    }
    void drive_transfer() {
        for(;;) {
            const auto commands=transfer_.commands();if(commands.empty()) break;
            for(const auto command:commands) switch(command.kind) {
            case TransferCommandKind::CloseCamera: transfer_.camera_closed(command.operation,true);break;
            case TransferCommandKind::OpenExternal: {
                const bool open=server_.start(root_);
                status_=open?server_.url():"Не удалось открыть веб-галерею";
                if(open) std::cout<<"MYLO gallery: "<<status_<<std::endl;
                transfer_.external_opened(command.operation,open);break;
            }
            case TransferCommandKind::CloseExternal: server_.stop();transfer_.external_closed(command.operation,true);break;
            case TransferCommandKind::OpenCamera: transfer_.camera_opened(command.operation,true);status_="Передача завершена";break;
            }
        }
    }
};
}
std::unique_ptr<UiBackend> create_backend(const std::string& root,const std::string& source_jpeg) {
    return std::make_unique<HostBackend>(root,source_jpeg);
}
}
