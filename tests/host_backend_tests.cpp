#include "host_backend.hpp"
#include "mylo/gallery.hpp"
#include "mylo/sound_theme.hpp"
#include "test.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
using namespace mylo;
namespace fs=std::filesystem;
struct Card {
    fs::path root=fs::temp_directory_path()/("mylo-backend-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Card(){fs::create_directory(root);}
    ~Card(){std::error_code ec;fs::remove_all(root,ec);}
};
int main(){
    test("shutter_theme_crc_mute_limits_and_original",[]{
        char encoded[]={'M','Y','A','1',6,42,62,82};
        ShutterTheme value;
        CHECK(read_theme(encoded,sizeof encoded,value)&&value.id==6&&value.volume==42);
        for(auto& b:encoded){
            b^=1;CHECK(!read_theme(encoded,sizeof encoded,value));b^=1;
        }
        CHECK(!read_theme(encoded,7,value));
        CHECK(shutter_clip(7).frames==0);
        for(unsigned index=0;index<7;index++){
            auto clip=shutter_clip(index);
            CHECK(clip.frames&&clip.frames<6400);
            int max=0;
            for(unsigned n=0;n<clip.frames;++n){
                CHECK(!clip.sample(n,shutter_peak(100,true)));
                const auto sample=clip.sample(n,4096);
                if(index==0)CHECK(sample==shutter_sample(n,4096));
                max=std::max(max,std::abs(int(sample)));
                CHECK(clip.sample(n,65535)==sample);
            }
            CHECK(max>0&&max<=4096&&clip.sample(clip.frames,4096)==0);
        }
    });
    test("date_retired_legacy_metadata_preserved_no_new_sidecar",[]{
        Card card;auto backend=create_backend(card.root.string(),"");
        CHECK(!backend->set_datetime("2026-12-01 12:00"));CHECK(!backend->date_time_valid());
        CHECK(backend->local_clock().empty());
        backend->capture();
        const auto orig=card.root/"DCIM/100MYLO/MYLO_000001.JPG";
        const auto datefile=card.root/"DCIM/100MYLO/MYLO_000001.JPG.date";
        auto read=[](const fs::path& path){std::ifstream f(path,std::ios::binary);return std::string(std::istreambuf_iterator<char>(f),{});};
        const auto bytes=read(orig);CHECK(!bytes.empty());
        CHECK(!fs::exists(datefile));CHECK(!backend->has_shoot_date(1));
        std::ofstream(datefile)<<"2026-12-01";
        CHECK(backend->has_shoot_date(1));
        auto settings=backend->settings();const auto plain=backend->preview(1,settings);
        settings.date_stamp=true;
        CHECK(!plain.pixels.empty()&&backend->preview(1,settings).pixels==plain.pixels);
        CHECK(backend->save_settings(settings)&&!backend->settings().date_stamp);
        CHECK(backend->save_copy(1,settings));CHECK(read(orig)==bytes&&read(datefile)=="2026-12-01");
        backend.reset();backend=create_backend(card.root.string(),"");
        CHECK(backend->has_shoot_date(1));CHECK(!backend->settings().date_stamp);
        backend->capture();CHECK(backend->photos(1000000,3).size()==2);
        CHECK(fs::exists(card.root/"DCIM/100MYLO/MYLO_000002.JPG"));
        CHECK(!fs::exists(card.root/"DCIM/100MYLO/MYLO_000002.JPG.date"));
        CHECK(read(datefile)=="2026-12-01"&&read(orig)==bytes);
    });
    test("settings_persist_and_write_failure_does_not_change_active_settings",[]{
        Card card;
        {auto backend=create_backend(card.root.string(),"");
            auto settings=backend->settings();settings.filter=FilterId::PinkNoise;settings.volume=20;
            CHECK(backend->save_settings(settings));
            fs::create_directory(card.root/"mylo-settings.tmp");
            settings.volume=90;CHECK(!backend->save_settings(settings));CHECK(backend->settings().volume==20);
        }
        auto backend=create_backend(card.root.string(),"");
        CHECK(backend->settings().filter==FilterId::PinkNoise);CHECK(backend->settings().volume==20);
    });
    test("real_capture_preview_derivative_and_confirmed_ui_delete",[]{
        Card card;auto backend=create_backend(card.root.string(),"");
        auto settings=backend->settings();settings.filter=FilterId::Summer2007;
        CHECK(backend->save_settings(settings));backend->capture();
        const auto photos=backend->photos(1000000,3);CHECK(photos.size()==1);
        const auto number=photos[0].id;
        auto frame=backend->preview(number,settings);CHECK(frame.width>0);CHECK(!frame.pixels.empty());
        CHECK(backend->save_copy(number,settings));
        CHECK(backend->has_edit(number));
        CHECK(!backend->edit_frame(number).pixels.empty());
        CHECK(!backend->has_edit(number+1));
        std::size_t jpeg_count=0;for(const auto& entry:fs::directory_iterator(card.root/"DCIM/100MYLO"))
            if(entry.path().extension()==".JPG") ++jpeg_count;
        CHECK(jpeg_count==2); // original plus the single current derivative
        CHECK(backend->remove_photo(number));CHECK(backend->photos(1000000,3).empty());
    });
    test("legacy_stamp_setting_load_is_inert_no_sidecar_or_copy",[]{
        Card card;
        std::ofstream(card.root/"mylo-settings.txt",std::ios::binary)<<"MYLO_SETTINGS 1\nvolume=23\ndate_stamp=1\n";
        auto backend=create_backend(card.root.string(),"");
        CHECK(!backend->date_time_valid());CHECK(!backend->settings().date_stamp);CHECK(backend->settings().volume==23);
        CHECK(!backend->set_datetime("2026-12-02 12:00"));
        CHECK(backend->local_clock().empty()&&backend->status().find("дат")==std::string::npos);
        CHECK(!backend->preview(0,backend->settings()).pixels.empty());
        backend->capture();CHECK(backend->photos(1000000,3).size()==1);
        CHECK(!backend->has_edit(1));CHECK(!backend->has_shoot_date(1));
        CHECK(!fs::exists(card.root/"DCIM/100MYLO/MYLO_000001.JPG.date"));
        CHECK(backend->status().find("дат")==std::string::npos);
    });
    test("active_web_transfer_blocks_capture_delete_and_edits_then_restores",[]{
        Card card;auto backend=create_backend(card.root.string(),"");backend->capture();
        const auto number=backend->photos(1000000,3).at(0).id;
        CHECK(backend->start_transfer(false));CHECK(backend->status().find("http://127.0.0.1:")==0);
        CHECK(backend->transfer_url()==backend->status());
        CHECK(backend->wifi_qr_payload().empty());
        backend->capture();CHECK(!backend->remove_photo(number));
        CHECK(!backend->save_copy(number,backend->settings()));
        CHECK(backend->photos(1000000,3).empty());
        backend->stop_transfer();CHECK(backend->photos(1000000,3).size()==1);
        CHECK(backend->transfer_url().empty());
        backend->capture();CHECK(backend->photos(1000000,3).size()==2);
        CHECK(!backend->start_transfer(true)); // never pretend desktop is USB MSC hardware
        CHECK(backend->start_pc());
        CHECK(!backend->start_transfer(false));
        CHECK(!backend->remove_photo(number));
        backend->capture();
        backend->stop_transfer();CHECK(backend->photos(1000000,3).size()==2);
    });
}
