// Real HostBackend integration probe. Artifacts are deliberately retained.
#include "host_backend.hpp"
#include "mylo/images.hpp"
#include "mylo/transfer.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>

using namespace mylo;
namespace fs=std::filesystem;
namespace {
void require(bool value,const char* message) {if(!value) throw std::runtime_error(message);}
std::vector<std::uint8_t> read(const fs::path& path) {
    std::ifstream file(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(file),{}};
}
void write(const fs::path& path,const std::vector<std::uint8_t>& bytes) {
    std::ofstream file(path,std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    require(static_cast<bool>(file),"write failed");
}
std::set<std::string> names(const fs::path& directory) {
    std::set<std::string> result;
    for(const auto& file:fs::directory_iterator(directory))
        if(file.path().extension()==".JPG") result.insert(file.path().filename().string());
    return result;
}
std::vector<std::uint8_t> sample() {
    Image image{1280,960,std::vector<std::uint16_t>(1280*960)};
    for(int y=0;y<image.height;++y) for(int x=0;x<image.width;++x) {
        const int r=x*31/image.width,g=y*63/image.height,b=((x/80+y/80)%2)?31:8;
        image.pixels[y*image.width+x]=static_cast<std::uint16_t>((r<<11)|(g<<5)|b);
    }
    const auto jpeg=encode_jpeg(image); require(static_cast<bool>(jpeg),"fixture encode failed");
    return jpeg.bytes;
}
}
int main(int argc,char** argv) {
    try {
        require(argc==2||argc==3,"usage: photo_flow_probe NEW_OUTPUT [SOURCE_JPEG]");
        const fs::path root=argv[1],card=root/"card",directory=card/"DCIM/100MYLO";
        require(!fs::exists(root),"output already exists; choose a fresh directory");
        const auto source=argc==3?read(argv[2]):sample();
        const auto decoded=decode_jpeg(source); require(static_cast<bool>(decoded),"invalid source JPEG");
        require(std::max(decoded.image.width,decoded.image.height)>=640,"source edge must be at least640");
        fs::create_directories(root); write(root/"source.jpg",source);
        auto backend=create_backend(card.string(),(root/"source.jpg").string());
        require(backend->set_datetime("2026-12-08 12:00"),"capture clock rejected");
        backend->capture(); require(backend->photos(1000000,3).size()==1,"clean capture failed");
        std::ofstream manifest(root/"files.tsv");
        manifest<<"variant\tfilename\twidth\theight\n";
        const auto record=[&](const std::string& label,const std::string& filename,int edge,bool original) {
            const auto bytes=read(directory/filename);const auto image=decode_jpeg(bytes);
            require(static_cast<bool>(image),"stored JPEG does not decode");
            if(original) require(bytes==source,"original changed");
            else require(std::max(image.image.width,image.image.height)==edge,"wrong derivative resolution");
            manifest<<label<<'\t'<<filename<<'\t'<<image.image.width<<'\t'<<image.image.height<<'\n';
        };
        record("original",photo_filename({1,0}),0,true);
        require(backend->set_datetime("2026-12-09 12:00"),"clock rejected");
        require(backend->has_shoot_date(1),"missing date on clean shot");
        // All combinations test automatic original+copy creation; manual copies
        // exercise the gallery editor independently of capture preferences.
        unsigned id=1;
        for(int filter=0;filter<6;++filter) for(int shakal=0;shakal<4;++shakal) for(int date=0;date<2;++date) {
            Settings settings;settings.filter=static_cast<FilterId>(filter);
            settings.shakal=static_cast<std::uint8_t>(shakal);settings.date_stamp=date!=0;
            const std::string label="filter"+std::to_string(filter)+"_shakal"+std::to_string(shakal)+"_date"+std::to_string(date);
            const int edge=shakal==1?480:shakal==2?240:shakal==3?120:640;
            const auto previous=names(directory);
            require(backend->save_copy(1,settings),"manual gallery copy failed");
            if(!filter&&!shakal&&date){
                Effects expected;expected.date_stamp=true;expected.date=CivilDate{2026,12,8};
                const auto yesterday=process_jpeg(source,expected);
                require(yesterday&&read(directory/photo_filename({1,2}))==yesterday.bytes,"copy must use yesterday's shoot date");
            }
            const auto edited=names(directory);
            require(edited.size()==previous.size()+1,"copy count incorrect");
            for(const auto& filename:edited) if(!previous.count(filename)) record("manual_"+label,filename,edge,false);
            // Compare manual and automatic copies from the same shooting day.
            require(backend->set_datetime("2026-12-08 12:00"),"reset capture date");
            require(backend->save_settings(settings),"settings save failed");backend->capture();++id;
            require(backend->set_datetime("2026-12-09 12:00"),"advance editing date");
            record("auto_original_"+label,photo_filename({id,0}),0,true);
            const auto after=names(directory);
            const bool has_effect=filter||shakal||date;
            require(after.size()==edited.size()+(has_effect?2:1),"automatic capture file count incorrect");
            if(has_effect) record("auto_copy_"+label,photo_filename({id,1}),edge,false);
            require(read(directory/photo_filename({1,0}))==source,"editing modified original");
            require(!backend->preview(id,settings).pixels.empty(),"saved photo preview failed");
        }
        manifest.close();require(static_cast<bool>(manifest),"manifest write failed");
        // Reopen storage, reset an unset clock, and visit every original exactly once.
        backend.reset();backend=create_backend(card.string(),(root/"source.jpg").string());
        require(!backend->date_time_valid()&&!backend->settings().date_stamp,"restart invented clock");
        require(backend->has_shoot_date(1),"restart lost shooting date");
        std::set<unsigned> visited;unsigned before=1000000;
        for(;;) {
            const auto page=backend->photos(before,3);if(page.empty()) break;
            for(const auto& photo:page) {require(photo.id<before,"gallery order invalid");require(visited.insert(photo.id).second,"gallery duplicate");before=photo.id;}
        }
        require(visited.size()==49,"gallery lost originals");
        require(!backend->start_transfer(true),"host must not pretend to be USB MSC");
        require(backend->start_transfer(false),"HTTP transfer failed");
        std::cout<<"READY "<<backend->transfer_url()<<std::endl;
        std::string stop;std::getline(std::cin,stop);
        backend->stop_transfer();require(!backend->transfer_active(),"transfer did not stop");
        require(backend->photos(1000000,3).size()==3,"gallery did not recover");
        std::cout<<"PASS photo flow: 49 originals, 95 copies, restart, gallery and transfer lifecycle"<<std::endl;
        return 0;
    } catch(const std::exception& error) {std::cerr<<"FAIL "<<error.what()<<std::endl;return 1;}
}
