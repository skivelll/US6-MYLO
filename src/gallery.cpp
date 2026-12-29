#include "mylo/gallery.hpp"
#include "album_files.hpp"
#include "mylo/edit_view.hpp"
#include "../firmware/column_fix.hpp"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <queue>
#include <sstream>

namespace mylo {
namespace fs=std::filesystem;
namespace {
std::string name(std::uint32_t number) {
    std::ostringstream text; text<<"MYLO_"<<std::setw(6)<<std::setfill('0')<<number; return text.str();
}
bool valid_number(std::uint32_t id) { return id>0 && id<=999999; }
std::uint32_t parse(const std::string& text) {
    if(text.size()!=15 || text.substr(0,5)!="MYLO_" || text.substr(11)!=".JPG") return 0;
    std::uint32_t number=0;
    for(int i=5;i<11;++i) {
        if(text[i]<'0'||text[i]>'9') return 0;
        number=number*10+text[i]-'0';
    }
    return number;
}
unsigned derivative_number(std::string text,const std::string& base,bool temporary=false) {
    for(char& ch:text) if(ch>='a'&&ch<='z') ch=static_cast<char>(ch-'a'+'A');
    const std::string prefix=base+"_EDIT_";
    if(text.size()!=prefix.size()+4+(temporary?8:4) || text.substr(0,prefix.size())!=prefix ||
       text.substr(prefix.size()+4)!=(temporary?".JPG.TMP":".JPG")) return 0;
    unsigned number=0;
    for(std::size_t i=prefix.size();i<prefix.size()+4;++i) {
        if(text[i]<'0'||text[i]>'9') return 0;
        number=number*10+text[i]-'0';
    }
    return number;
}
std::vector<std::uint8_t> read(const fs::path& file) {
    std::error_code ec;
    if(fs::is_symlink(file,ec) || ec || !fs::is_regular_file(file,ec) || ec) return {};
    std::ifstream stream(file,std::ios::binary|std::ios::ate);
    if(!stream) return {};
    auto size=stream.tellg();
    if(size<4 || size>16*1024*1024) return {};
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    stream.seekg(0); stream.read(reinterpret_cast<char*>(bytes.data()),size);
    return stream ? bytes : std::vector<std::uint8_t>{};
}
}
// Rebuild from sensor bytes on every save. Never feed an EDIT back into
// correction. A matching OV5640 scan is the raw camera orientation.
static bool prepare_sensor(std::vector<uint8_t>& bytes,unsigned& turns){
    if(bytes.size()<626)return false;
    std::vector<uint8_t> corrected(bytes.size()+262144);
    bands::Stats stats;
    auto n=bands::correct(bytes.data(),bytes.size(),corrected.data(),corrected.size(),stats);
    if(!n)return false;
    if(!exif_orientation(bytes))turns=(turns+3)%4;
    if(!stats.useful())return false;
    corrected.resize(n);
    bytes=std::move(corrected);
    return true;
}
Gallery::Gallery(fs::path root):root_(std::move(root)){recover();}
bool Gallery::has_edit(std::uint32_t id) const try {
    revision::AlbumFiles files{root_};
    revision::Transaction<revision::AlbumFiles> tx(files,id);
    return revision::edit_candidate(tx);
}catch(const fs::filesystem_error&){return false;}
ImageResult Gallery::edit_frame(std::uint32_t id) const try {
    if(!valid_number(id))return {{},ImageError::InvalidImage};
    revision::AlbumFiles files{root_};
    revision::Transaction<revision::AlbumFiles> tx(files,id);
    auto bytes=read(files.file(tx.jpg));
    bool raw=false;
    if(!revision::verify_edit(tx,bytes.data(),bytes.size(),raw))return {{},ImageError::InvalidImage};
    auto image=decode_jpeg(bytes);
    if(image&&raw&&!exif_orientation(bytes))image=rotate_counterclockwise(image.image);
    if(!image)return image;
    return apply_effects(image.image,Effects{},240);
}catch(const fs::filesystem_error&){return {{},ImageError::InvalidImage};}
bool Gallery::recover() const try {
    revision::AlbumFiles files{root_};
    const auto dir=files.file(revision::directory);
    if(!fs::exists(dir))return true;
    std::vector<unsigned> pending;
    for(const auto& entry:fs::directory_iterator(dir)){
        const auto filename=entry.path().filename().string();
        auto suffix=entry.path().extension().string();
        if(suffix!=".TXN"&&suffix!=".NEW"&&suffix!=".OLD")continue;
        if(filename.size()<15)continue;
        auto id=parse(filename.substr(0,11)+".JPG");
        if(id)pending.push_back(id);
    }
    for(auto id:pending)if(!revision::Transaction<revision::AlbumFiles>(files,id).recover())return false;
    return true;
} catch(const fs::filesystem_error&){return false;}
GalleryPage Gallery::page(std::uint32_t before,std::size_t limit,std::function<bool()> cancelled) const {
    GalleryPage result;
    const auto should_cancel=[&]{return cancelled && cancelled();};
    if(should_cancel()) return {{},0,GalleryError::Cancelled};
    std::error_code ec;
    if(!fs::is_directory(root_,ec)||ec) { result.error=GalleryError::Unavailable; return result; }
    if(!limit || before<=1) return result;
    limit=std::min(limit,std::size_t{64});
    const auto directory=root_/"DCIM/100MYLO";
    if(!fs::exists(directory,ec)&&!ec) return result;
    while(result.photos.size()<limit && before>1) {
        // Select cheap numeric candidates FIRST. Directory insertion order must
        // never cause old photos to be decoded just to discover newer numbers.
        // At most 64 candidate integers and 64 returned records are retained.
        std::priority_queue<std::uint32_t,std::vector<std::uint32_t>,std::greater<std::uint32_t>> selected;
        fs::directory_iterator it(directory,ec),end;
        if(ec) return {{},0,GalleryError::Unavailable};
        for(;it!=end;it.increment(ec)) {
            if(should_cancel()) return {{},0,GalleryError::Cancelled};
            if(ec) return {{},0,GalleryError::Unavailable};
            const auto id=parse(it->path().filename().string());
            if(!id || id>=before || (selected.size()==64 && id<selected.top())) continue;
            selected.push(id);
            if(selected.size()>64) selected.pop();
        }
        if(ec) return {{},0,GalleryError::Unavailable};
        if(should_cancel()) return {{},0,GalleryError::Cancelled};
        if(selected.empty()) break;
        std::vector<std::uint32_t> candidates;
        while(!selected.empty()) {candidates.push_back(selected.top());selected.pop();}
        std::reverse(candidates.begin(),candidates.end());
        for(const auto id:candidates) {
            if(should_cancel()) return {{},0,GalleryError::Cancelled};
            const auto path=directory/(name(id)+".JPG");
            auto image=decode_jpeg(read(path));
            if(should_cancel()) return {{},0,GalleryError::Cancelled};
            if(image) result.photos.push_back({id,path,image.image.width,image.image.height});
            if(result.photos.size()==limit) break;
        }
        // Corrupt newest files cannot hide older valid photos: refill from a
        // strictly older candidate batch, with fixed-size metadata storage.
        before=candidates.back();
    }
    if(!result.photos.empty()) result.next_before=result.photos.back().number;
    return result;
}
ImageResult Gallery::preview(std::uint32_t id,const Effects& effects,int max_edge,unsigned turns) const {
    if(!valid_number(id)) return {{},ImageError::InvalidImage};
    auto bytes=read(root_/"DCIM/100MYLO"/(name(id)+".JPG"));
    prepare_sensor(bytes,turns);
    if(effects.shakal!=Shakal::None) {
        auto jpeg=process_jpeg(bytes,effects,max_edge,turns);
        if(!jpeg) return {{},jpeg.error};
        return decode_jpeg(jpeg.bytes);
    }
    auto decoded=decode_jpeg(bytes);
    if(decoded && turns)decoded=rotate_quarters(std::move(decoded.image),turns);
    if(!decoded) return decoded;
    return apply_effects(decoded.image,effects,max_edge);
}
ImageResult Gallery::thumbnail(std::uint32_t id,int max_edge) const {return preview(id,Effects{},max_edge);}
GallerySave Gallery::save_derivative(std::uint32_t id,const Effects& effects,unsigned turns) {
    if(!valid_number(id)) return {{},0,0,GalleryError::NotFound};
    try {
        revision::AlbumFiles files{root_};
        revision::Transaction<revision::AlbumFiles> tx(files,id);
        auto bytes=read(files.file(tx.base+".JPG"));
        auto original_hash=files.digest(bytes.data(),bytes.size());
        auto requested=turns;
        bool corrected=prepare_sensor(bytes,turns);
        auto processed=process_jpeg(bytes,effects,640,turns);
        if(!processed)return {{},0,0,GalleryError::InvalidImage};
        auto status=tx.save(processed.bytes.data(),processed.bytes.size(),revision::recipe(effects,requested,corrected),original_hash);
        if(status==revision::Result::Conflict)return {{},0,0,GalleryError::Conflict};
        if(status==revision::Result::RecoveryRequired)return {{},0,0,GalleryError::RecoveryRequired};
        if(status!=revision::Result::Saved)return {{},0,0,GalleryError::WriteFailed};
        return {files.file(tx.jpg),processed.width,processed.height,GalleryError::None};
    } catch(const fs::filesystem_error&){return {{},0,0,GalleryError::WriteFailed};}
}
GalleryError Gallery::erase(std::uint32_t id,bool confirmed) {
    if(!confirmed) return GalleryError::ConfirmationRequired;
    if(!valid_number(id)) return GalleryError::NotFound;
    const auto directory=root_/"DCIM/100MYLO", original=directory/(name(id)+".JPG");
    std::error_code ec;
    if(fs::is_symlink(original,ec)||ec||!fs::is_regular_file(original,ec)||ec) return GalleryError::NotFound;
    // Delete only regular derivative files of this selected ID, never directories or temporary/foreign files.
    fs::directory_iterator it(directory,ec),end;
    if(ec) return GalleryError::Unavailable;
    for(;it!=end;it.increment(ec)) {
        if(ec) return GalleryError::WriteFailed;
        const auto filename=it->path().filename().string();
        if(!derivative_number(filename,name(id))) continue;
        if(it->is_symlink(ec)||ec||!it->is_regular_file(ec)||ec) continue;
        if(!fs::remove(it->path(),ec)||ec) return GalleryError::WriteFailed;
    }
    if(ec)return GalleryError::WriteFailed;
    fs::remove(directory/(name(id)+".M02"),ec);
    if(ec || !fs::remove(original,ec)||ec) return GalleryError::WriteFailed;
    return GalleryError::None;
}
}
