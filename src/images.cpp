#include "mylo/images.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <memory>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../third_party/stb/stb_image_write.h"
#ifndef MYLO_NO_JPEG_DECODE
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 8192
#include "../third_party/stb/stb_image.h"
#endif
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
#ifdef __clang__
#pragma clang diagnostic pop
#endif

namespace mylo {
namespace {
bool valid_image(const Image& image) {
    return image.width > 0 && image.height > 0 && image.width <= 8192 && image.height <= 8192 &&
        static_cast<std::size_t>(image.width) * image.height <= 16000000 &&
        image.pixels.size() == static_cast<std::size_t>(image.width) * image.height;
}
#ifndef MYLO_NO_JPEG_DECODE
int effect_quality(Shakal level) {
    switch (level) { case Shakal::Light: return 60; case Shakal::Strong: return 30;
        case Shakal::Legendary: return 10; default: return 90; }
}
#endif
void stamp(Image& image, CivilDate date) {
    // Original 3x5 numeric glyphs, no external font or clock fallback.
    constexpr std::array<std::array<unsigned,5>,11> glyphs{{
        {{7,5,5,5,7}},{{2,6,2,2,7}},{{7,1,7,4,7}},{{7,1,7,1,7}},{{5,5,7,1,1}},
        {{7,4,7,1,7}},{{7,4,7,5,7}},{{7,1,1,1,1}},{{7,5,7,5,7}},{{7,5,7,1,7}},{{0,0,7,0,0}}
    }};
    char text[11]{};
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d", date.year, date.month, date.day);
    const int scale = image.width >= 320 ? 2 : 1;
    const int left = std::max(0, image.width - 41 * scale), top = std::max(0, image.height - 7 * scale);
    for (int index=0; index<10; ++index) {
        const auto& glyph = glyphs[text[index]=='-' ? 10 : text[index]-'0'];
        for (int row=0; row<5; ++row) for (int col=0; col<3; ++col)
            for (int yy=0; yy<scale; ++yy) for (int xx=0; xx<scale; ++xx) {
                const int x=left+(index*4+col)*scale+xx, y=top+row*scale+yy;
                if (x<image.width && y<image.height)
                    image.pixels[y*image.width+x] = (glyph[row] & (4u>>col)) ? 0xfd20 : 0;
            }
    }
}
}
bool valid_date(CivilDate date) {
    if(date.year<2000 || date.year>2099 || date.month<1 || date.month>12 || date.day<1) return false;
    constexpr int days[]{31,28,31,30,31,30,31,31,30,31,30,31};
    const int maximum=days[date.month-1]+(date.month==2 && date.year%4==0 ? 1 : 0);
    return date.day<=maximum;
}
ImageResult rotate_counterclockwise(const Image& source) {
    if(!valid_image(source)) return {{},ImageError::InvalidImage};
    Image result{source.height,source.width,std::vector<std::uint16_t>(source.pixels.size())};
    for(int y=0;y<source.height;++y) for(int x=0;x<source.width;++x)
        result.pixels[static_cast<std::size_t>(source.width-1-x)*result.width+y] =
            source.pixels[static_cast<std::size_t>(y)*source.width+x];
    return {std::move(result),ImageError::None};
}
ImageResult rotate_quarters(Image image,unsigned turns) {
    if(!valid_image(image))return {{},ImageError::InvalidImage};
    switch(turns%4) {
        case 1: return rotate_clockwise(image);
        case 2: std::reverse(image.pixels.begin(),image.pixels.end()); break;
        case 3: return rotate_counterclockwise(image);
    }
    return {std::move(image),ImageError::None};
}
ImageResult rotate_clockwise(const Image& source) {
    if(!valid_image(source)) return {{},ImageError::InvalidImage};
    Image result{source.height,source.width,std::vector<std::uint16_t>(source.pixels.size())};
    for(int y=0;y<source.height;++y) for(int x=0;x<source.width;++x)
        result.pixels[static_cast<std::size_t>(x)*result.width+(source.height-1-y)] =
            source.pixels[static_cast<std::size_t>(y)*source.width+x];
    return {std::move(result),ImageError::None};
}
#ifndef MYLO_NO_JPEG_DECODE
// Only IFD0 Orientation is relevant. Ignore malformed offsets and never
// follow nested IFDs or a thumbnail's independent orientation.
unsigned exif_orientation(const std::vector<uint8_t>& b){
    for(size_t i=2;i+4<=b.size()&&b[i]==255;){
        unsigned marker=b[i+1];
        if(marker==0xda||marker==0xd9)break;
        size_t len=256u*b[i+2]+b[i+3];
        if(len<2||len>b.size()-i-2)break;
        size_t start=i+4;
        i+=len+2;
        if(marker!=0xe1||len<18||!std::equal(b.begin()+start,b.begin()+start+6,"Exif\0\0"))continue;
        auto t=b.data()+start+6;
        size_t size=len-8;
        bool le=t[0]=='I';
        if((!le&&t[0]!='M')||t[1]!=t[0])continue;
        auto word=[&](size_t p)->uint32_t{return le?t[p]+256u*t[p+1]:256u*t[p]+t[p+1];};
        auto dword=[&](size_t p){return le?word(p)+(word(p+2)<<16):(word(p)<<16)+word(p+2);};
        size_t off=dword(4);
        if(word(2)!=42||off<8||off>size-2)continue;
        auto count=word(off);off+=2;
        for(unsigned j=0;j<count&&off+12<=size;++j,off+=12)
            if(word(off)==274&&word(off+2)==3&&dword(off+4)==1&&word(off+8)>=1&&word(off+8)<=8)
                return word(off+8);
    }
    return 0;
}
ImageResult decode_jpeg(const std::vector<std::uint8_t>& bytes, std::size_t max_pixels) {
    if(bytes.size()<4 || bytes.size()>16*1024*1024 || bytes[0]!=0xff || bytes[1]!=0xd8 ||
       bytes[bytes.size()-2]!=0xff || bytes.back()!=0xd9) return {{},ImageError::InvalidJpeg};
    int width=0,height=0,channels=0;
    if(!stbi_info_from_memory(bytes.data(),static_cast<int>(bytes.size()),&width,&height,&channels))
        return {{},ImageError::InvalidJpeg};
    if(width<1 || height<1 || width>8192 || height>8192 ||
       static_cast<std::size_t>(width)*height>std::min(max_pixels,std::size_t{16000000}))
        return {{},ImageError::TooLarge};
    std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> data(
        stbi_load_from_memory(bytes.data(),static_cast<int>(bytes.size()),&width,&height,&channels,3),stbi_image_free);
    if(!data) return {{},ImageError::InvalidJpeg};
    Image image{width,height,std::vector<std::uint16_t>(static_cast<std::size_t>(width)*height)};
    for(std::size_t i=0;i<image.pixels.size();++i)
        image.pixels[i]=static_cast<std::uint16_t>((data.get()[i*3]>>3)<<11 | (data.get()[i*3+1]>>2)<<5 | data.get()[i*3+2]>>3);
    auto tag=exif_orientation(bytes);
    if(tag==2||tag==4||tag==5||tag==7)
        for(int y=0;y<height;++y)std::reverse(image.pixels.begin()+y*width,image.pixels.begin()+(y+1)*width);
    constexpr unsigned turn[]={0,0,0,2,2,3,1,1,3};
    return rotate_quarters(std::move(image),turn[tag]);
}
#endif
JpegResult encode_jpeg(const Image& image, int quality, bool upright) {
    if(!valid_image(image) || quality<1 || quality>100) return {{},0,0,ImageError::InvalidImage};
    std::vector<std::uint8_t> rgb(image.pixels.size()*3);
    for(std::size_t i=0;i<image.pixels.size();++i) {
        auto pixel=image.pixels[i];
        rgb[i*3]=static_cast<std::uint8_t>((pixel>>11)*255/31);
        rgb[i*3+1]=static_cast<std::uint8_t>(((pixel>>5)&63)*255/63);
        rgb[i*3+2]=static_cast<std::uint8_t>((pixel&31)*255/31);
    }
    JpegResult result; result.width=image.width; result.height=image.height;
    const auto callback=[](void* context,void* data,int size) {
        auto& bytes=*static_cast<std::vector<std::uint8_t>*>(context);
        auto* begin=static_cast<std::uint8_t*>(data); bytes.insert(bytes.end(),begin,begin+size);
    };
    if(!stbi_write_jpg_to_func(callback,&result.bytes,image.width,image.height,3,rgb.data(),quality))
        return {{},0,0,ImageError::EncodeFailed};
    if(upright) {
        // stbi writes JFIF APP0 first. A deliberate landscape edit must not
        // get the raw sensor rotation a second time in a MYLO client.
        auto& b=result.bytes;
        if(b.size()<6)return {{},0,0,ImageError::EncodeFailed};
        const std::size_t at=b[2]==0xff&&b[3]==0xe0?4+256*b[4]+b[5]:2;
        if(at>b.size())return {{},0,0,ImageError::EncodeFailed};
        b.insert(b.begin()+at,upright_exif,upright_exif+sizeof upright_exif);
    }
    return result;
}
ImageResult apply_effects(const Image& source,const Effects& effects,int max_edge) {
    if(!valid_image(source) || max_edge<1 || max_edge>8192 ||
       !filter_name(effects.filter) || static_cast<int>(effects.shakal)<0 || static_cast<int>(effects.shakal)>3)
        return {{},ImageError::InvalidImage};
    if(effects.date_stamp && (!effects.date || !valid_date(*effects.date))) return {{},ImageError::InvalidDate};
    switch(effects.shakal) { case Shakal::Light: max_edge=std::min(max_edge,480); break;
        case Shakal::Strong: max_edge=std::min(max_edge,240); break;
        case Shakal::Legendary: max_edge=std::min(max_edge,120); break; default: break; }
    const int largest=std::max(source.width,source.height);
    const int width=largest>max_edge ? std::max(1,source.width*max_edge/largest) : source.width;
    const int height=largest>max_edge ? std::max(1,source.height*max_edge/largest) : source.height;
    const int stamp_scale=width>=320 ? 2 : 1;
    if(effects.date_stamp && (width<41*stamp_scale || height<7*stamp_scale))
        return {{},ImageError::InvalidImage};
    Image output{width,height,std::vector<std::uint16_t>(static_cast<std::size_t>(width)*height)};
    for(int y=0;y<height;++y) for(int x=0;x<width;++x)
        output.pixels[y*width+x]=source.pixels[(y*source.height/height)*source.width+(x*source.width/width)];
    filter_rgb565(effects.filter,output.pixels.data(),output.pixels.data(),output.pixels.size());
    if(effects.date_stamp) stamp(output,*effects.date);
    return {std::move(output),ImageError::None};
}
#ifndef MYLO_NO_JPEG_DECODE
JpegResult process_jpeg(const std::vector<std::uint8_t>& bytes,const Effects& effects,int max_edge,unsigned turns) {
    auto decoded=decode_jpeg(bytes);
    if(decoded && turns)decoded=rotate_quarters(std::move(decoded.image),turns);
    if(!decoded) return {{},0,0,decoded.error};
    auto processed=apply_effects(decoded.image,effects,max_edge);
    if(!processed) return {{},0,0,processed.error};
    return encode_jpeg(processed.image,effect_quality(effects.shakal),true);
}
#endif
}
