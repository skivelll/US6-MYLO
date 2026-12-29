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
        if(settings_.date_stamp) {
            settings_.date_stamp=false; // preference cannot make an unset clock valid
            status_="Задайте дату для штампа";
        }
    }
    PowerStatus power_status() override {
        PowerStatus status;
        status.automatic_charge_enabled=true; // Same navigation, without simulated measurements.
        return status;
    }
    Settings settings() override { return settings_; }
    bool save_settings(const Settings& value) override {
        const auto candidate=normalize_settings(value);
        if(candidate.date_stamp&&!date_time_valid()) {status_="Сначала задайте дату";return false;}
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
        const auto exposure_date=effects(settings_).date;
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
        if(captured&&!persist_date(captured,exposure_date)){
            status_="Снимок сохранён. Ошибка записи даты";return;
        }
        if(captured&&(settings_.filter!=FilterId::Clean||settings_.date_stamp||settings_.shakal)) {
            const auto copy=gallery_.save_derivative(captured,effects(settings_,captured));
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
            auto edit=effects(settings,id);
            if(!edit.date)edit.date_stamp=false;
            result=gallery_.preview(id,edit,240,turns);
        }
        else {
            const auto source=decode_jpeg(source_);
            if(!source) return {};
            result=apply_effects(source.image,effects(settings),240);
        }
        if(!result) {status_=settings.date_stamp&&!date_time_valid()?"Сначала задайте дату":"Не удалось открыть фото";return {};}
        return {std::move(result.image.pixels),result.image.width,result.image.height};
    }
    bool save_copy(std::uint32_t id,const Settings& settings) override {
        return save_copy_rotated(id,settings,0);
    }
    bool save_copy_rotated(std::uint32_t id,const Settings& settings,unsigned turns) override {
        if(transfer_active()) {status_="Передача активна";return false;}
        if(!id)return false;
        auto edit=effects(settings,id);
        if(edit.date_stamp&&!edit.date){status_="Дата съёмки неизвестна";return false;}
        const auto result=gallery_.save_derivative(id,edit,turns);
        status_=result?"Копия сохранена":"Не удалось сохранить копию";return static_cast<bool>(result);
    }
    bool remove_photo(std::uint32_t id) override {
        if(transfer_active()) {status_="Передача активна";return false;}
        const bool result=gallery_.erase(id,true)==GalleryError::None;
        if(result&&!persist_date(id,{})){status_="Снимок удалён. Ошибка удаления даты";return false;}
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
    bool set_datetime(const std::string& text) override {
        if(text.size()!=16||text[4]!='-'||text[7]!='-'||text[10]!=' '||text[13]!=':') return bad_date();
        for(std::size_t i=0;i<text.size();++i) if(i!=4&&i!=7&&i!=10&&i!=13&&(text[i]<'0'||text[i]>'9')) return bad_date();
        const CivilDate date{std::stoi(text.substr(0,4)),std::stoi(text.substr(5,2)),std::stoi(text.substr(8,2))};
        const int hour=std::stoi(text.substr(11,2)),minute=std::stoi(text.substr(14,2));
        if(!valid_date(date)||hour>23||minute>59) return bad_date();
        std::tm tm{};tm.tm_year=date.year-1900;tm.tm_mon=date.month-1;tm.tm_mday=date.day;tm.tm_hour=hour;tm.tm_min=minute;tm.tm_isdst=-1;
        const auto value=std::mktime(&tm);if(value==std::time_t{-1}) return bad_date();
        clock_=value;clock_start_=std::chrono::steady_clock::now();status_="Дата установлена";return true;
    }
    bool date_time_valid() override {return clock_.has_value();}
    std::string local_clock() override {
        if(!clock_)return {};
        const auto elapsed=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now()-clock_start_).count();
        const std::time_t now=*clock_+elapsed;
        std::tm local{};
#ifdef _WIN32
        if(localtime_s(&local,&now))return {};
#else
        if(!localtime_r(&now,&local))return {};
#endif
        char text[24]{};
        return std::strftime(text,sizeof(text),"%d.%m.%Y %H:%M",&local)?text:std::string{};
    }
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
    std::optional<std::time_t> clock_;
    std::chrono::steady_clock::time_point clock_start_{};
    bool bad_date() {status_="Проверьте дату и время";return false;}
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
    bool persist_date(std::uint32_t id,std::optional<CivilDate> date) {
        const auto path=date_path(id);
        std::error_code ec;
        const auto kind=fs::symlink_status(path,ec);
        if(kind.type()!=fs::file_type::not_found){
            if(!fs::is_regular_file(kind)||!fs::remove(path,ec))return false;
        }
        if(!date)return true;
        const auto text=shoot_date_text(date);
        if(text.empty())return false;
        std::ofstream file(path,std::ios::binary);
        file<<text;file.close();
        return bool(file);
    }
    Effects effects(const Settings& settings,std::uint32_t id=0) const {
        Effects result;result.filter=settings.filter;result.shakal=static_cast<Shakal>(settings.shakal);result.date_stamp=settings.date_stamp;
        if(id){result.date=read_date(id);return result;}
        if(clock_) {
            const auto elapsed=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now()-clock_start_).count();
            const std::time_t value=*clock_+elapsed; std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm,&value);
#else
            localtime_r(&value,&tm);
#endif
            result.date=CivilDate{tm.tm_year+1900,tm.tm_mon+1,tm.tm_mday};
        }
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
