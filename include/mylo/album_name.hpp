#pragma once
#include "mylo/transfer.hpp"
#include <optional>
#include <string>

namespace mylo {
struct AlbumName {
    PhotoReference photo;
    bool original=false;
    bool edit_jpeg=false;
};

inline std::optional<AlbumName> parse_album_name(const std::string& name) {
    std::string upper=name;
    for(char& c:upper)if(c>='a'&&c<='z')c=char(c-'a'+'A');
    std::string photo_name;
    bool metadata=false;
    if(upper.size()>5&&upper.compare(upper.size()-5,5,".DATE")==0)
        photo_name=upper.substr(0,upper.size()-5);
    else if(upper.size()>4&&upper.compare(upper.size()-4,4,".M02")==0){
        photo_name=upper.substr(0,upper.size()-4)+".JPG";metadata=true;
    }else photo_name=upper;
    const auto photo=parse_photo_filename(photo_name);
    if(!photo||(metadata&&photo->edit))return {};
    const bool original=!photo->edit;
    return AlbumName{*photo,original,!original&&!metadata&&upper.size()>=4&&
        upper.compare(upper.size()-4,4,".JPG")==0};
}
}
