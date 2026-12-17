#include "mylo/gallery.hpp"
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
    const auto bytes=read(root_/"DCIM/100MYLO"/(name(id)+".JPG"));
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
    const auto directory=root_/"DCIM/100MYLO";
    auto processed=process_jpeg(read(directory/(name(id)+".JPG")),effects,640,turns);
    if(!processed) return {{},0,0,GalleryError::InvalidImage};
    std::error_code ec; unsigned highest=0;std::vector<fs::path> old_derivatives;
    fs::directory_iterator it(directory,ec),end;
    if(ec) return {{},0,0,GalleryError::Unavailable};
    for(;it!=end;it.increment(ec)) {
        if(ec) return {{},0,0,GalleryError::Unavailable};
        auto filename=it->path().filename().string();
        const auto derivative=derivative_number(filename,name(id));
        highest=std::max({highest,derivative,derivative_number(filename,name(id),true)});
        if(derivative&&it->is_regular_file(ec)&&!ec)old_derivatives.push_back(it->path());
    }
    if(ec) return {{},0,0,GalleryError::Unavailable};
    if(highest>=9999 && old_derivatives.empty()) return {{},0,0,GalleryError::Exhausted};
    const auto path=directory/(name(id)+"_EDIT_0001.JPG");
    auto temporary=path; temporary+=".TMP";
    if(fs::exists(temporary,ec)||ec) return {{},0,0,GalleryError::WriteFailed};
    std::ofstream output(temporary,std::ios::binary);
    output.write(reinterpret_cast<const char*>(processed.bytes.data()),static_cast<std::streamsize>(processed.bytes.size()));
    output.close();
    if(!output) {fs::remove(temporary,ec);return {{},0,0,GalleryError::WriteFailed};}
    const auto staged=directory/(name(id)+"_EDIT_0000.JPG");
    if(fs::exists(staged,ec)||ec){fs::remove(temporary,ec);return {{},0,0,GalleryError::WriteFailed};}
    fs::rename(temporary,staged,ec);
    if(ec){fs::remove(temporary,ec);return {{},0,0,GalleryError::WriteFailed};}
    const auto backup=directory/(name(id)+"_EDIT_9999.JPG");
    const bool had_current=fs::exists(path,ec)&&!ec;
    if(ec){fs::remove(staged,ec);return {{},0,0,GalleryError::WriteFailed};}
    if(had_current){
        if(fs::exists(backup,ec)||ec){fs::remove(staged,ec);return {{},0,0,GalleryError::WriteFailed};}
        fs::rename(path,backup,ec);
        if(ec){fs::remove(staged,ec);return {{},0,0,GalleryError::WriteFailed};}
    }
    fs::rename(staged,path,ec);
    if(ec){if(had_current){std::error_code restore;fs::rename(backup,path,restore);}return {{},0,0,GalleryError::WriteFailed};}
    for(const auto& old:old_derivatives)if(old!=path)fs::remove(old,ec);
    if(had_current)fs::remove(backup,ec);
    return {path,processed.width,processed.height,GalleryError::None};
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
    if(ec || !fs::remove(original,ec)||ec) return GalleryError::WriteFailed;
    return GalleryError::None;
}
}
