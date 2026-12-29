#include "mylo/images.hpp"
#include "test.hpp"
using namespace mylo;
Image fixture(int width=800,int height=600) {
    Image image{width,height,std::vector<std::uint16_t>(static_cast<std::size_t>(width)*height)};
    for(int y=0;y<height;++y) for(int x=0;x<width;++x)
        image.pixels[y*width+x]=static_cast<std::uint16_t>(((x*31/width)<<11)|((y*63/height)<<5)|((x+y)%32));
    return image;
}
int main() {
    test("camera_gallery_same_counterclockwise_orientation_before_effects",[]{
        const Image original{3,2,{1,2,3,4,5,6}};
        auto r=rotate_counterclockwise(original);CHECK(r);
        CHECK(r.image.width==2&&r.image.height==3);
        CHECK(r.image.pixels==std::vector<std::uint16_t>({3,6,2,5,1,4}));
        CHECK(rotate_clockwise(r.image).image.pixels==original.pixels);
        CHECK(!rotate_counterclockwise(Image{2,2,{1}}));
    });
    test("clockwise_rotation_swaps_dimensions_and_preserves_source",[]{
        const Image source{3,2,{1,2,3,4,5,6}};
        auto rotated=rotate_clockwise(source);CHECK(rotated);
        CHECK(rotated.image.width==2);CHECK(rotated.image.height==3);
        CHECK(rotated.image.pixels==std::vector<std::uint16_t>({4,1,5,2,6,3}));
        CHECK(source.pixels==std::vector<std::uint16_t>({1,2,3,4,5,6}));
    });
    test("clockwise_rotation_handles_single_rows_columns_and_pixels",[]{
        auto column=rotate_clockwise(Image{1,3,{1,2,3}});CHECK(column);
        CHECK(column.image.width==3 && column.image.height==1);
        CHECK(column.image.pixels==std::vector<std::uint16_t>({3,2,1}));
        auto row=rotate_clockwise(Image{3,1,{1,2,3}});CHECK(row);
        CHECK(row.image.width==1 && row.image.height==3);
        CHECK(row.image.pixels==std::vector<std::uint16_t>({1,2,3}));
        auto pixel=rotate_clockwise(Image{1,1,{0x1234}});CHECK(pixel);
        CHECK(pixel.image.width==1 && pixel.image.height==1 && pixel.image.pixels[0]==0x1234);
    });
    test("clockwise_rotation_rejects_malformed_images",[]{
        CHECK(rotate_clockwise(Image{}).error==ImageError::InvalidImage);
        CHECK(!rotate_clockwise(Image{2,2,{1,2,3}}));
        CHECK(!rotate_clockwise(Image{-1,1,{1}}));
        CHECK(!rotate_clockwise(Image{8193,1,{1}}));
    });
    test("upright_landscape_has_exif_one_and_identical_scan",[]{
        auto im=fixture(80,60);auto raw=encode_jpeg(im);auto copy=encode_jpeg(im,90,true);
        CHECK(raw&&copy);auto& b=copy.bytes;
        CHECK(b.size()==raw.bytes.size()+36);
        const unsigned at=4+256*b[4]+b[5];
        CHECK(at+36<b.size());CHECK(b[at+1]==0xe1);CHECK(b[at+20]==0x12);
        CHECK(b[at+21]==1);CHECK(b[at+28]==1);
        b.erase(b.begin()+at,b.begin()+at+36);CHECK(b==raw.bytes);
    });
    test("real_jpeg_encode_decode_dimensions",[]{auto image=fixture();auto jpeg=encode_jpeg(image);CHECK(jpeg);
        CHECK(jpeg.bytes[0]==0xff);CHECK(jpeg.bytes[1]==0xd8);auto decoded=decode_jpeg(jpeg.bytes);CHECK(decoded);
        CHECK(decoded.image.width==800);CHECK(decoded.image.height==600);});
    test("jpeg_limits_and_malformed_inputs",[]{auto jpeg=encode_jpeg(fixture(80,60));CHECK(jpeg);
        CHECK(decode_jpeg(jpeg.bytes,100).error==ImageError::TooLarge);
        CHECK(!decode_jpeg({}));CHECK(!decode_jpeg({0xff,0xd8,0xff,0xd9}));
        jpeg.bytes.resize(jpeg.bytes.size()/2);CHECK(!decode_jpeg(jpeg.bytes));
        CHECK(!encode_jpeg(Image{}));CHECK(!encode_jpeg(fixture(8,8),101));});
    test("all_filters_preserve_source_and_fit_preview",[]{auto original=fixture();const auto unchanged=original.pixels;
        for(int id=0;id<6;++id){Effects effects;effects.filter=static_cast<FilterId>(id);
            auto processed=apply_effects(original,effects);CHECK(processed);CHECK(processed.image.width==640);
            CHECK(processed.image.height==480);CHECK(original.pixels==unchanged);}
    });
    test("date_only_with_valid_explicit_civil_time",[]{auto source=fixture(120,80);Effects effects;effects.date_stamp=true;
        CHECK(apply_effects(source,effects).error==ImageError::InvalidDate);
        effects.date=CivilDate{2026,2,29};CHECK(!apply_effects(source,effects));
        CHECK(valid_date({2024,2,29}));CHECK(!valid_date({2026,4,31}));CHECK(!valid_date({1999,12,31}));
        effects.date=CivilDate{2026,12,2};auto stamped=apply_effects(source,effects);CHECK(stamped);
        CHECK(stamped.image.pixels!=source.pixels);CHECK(stamped.image.pixels[0]==source.pixels[0]);
        CHECK(apply_effects(fixture(10,10),effects).error==ImageError::InvalidImage);});
    test("shakal_three_resolutions_and_decodable_copies",[]{const auto jpeg=encode_jpeg(fixture());
        const int edges[]{480,240,120};for(int i=0;i<3;++i){Effects effects;effects.shakal=static_cast<Shakal>(i+1);
            auto result=process_jpeg(jpeg.bytes,effects);CHECK(result);CHECK(result.width==edges[i]);
            CHECK(decode_jpeg(result.bytes));CHECK(jpeg.width==800);}
    });
    test("invalid_dimensions_enums_and_preview_limit",[]{auto source=fixture(8,8);Effects effects;
        CHECK(!apply_effects(source,effects,0));effects.filter=static_cast<FilterId>(99);CHECK(!apply_effects(source,effects));
        effects.filter=FilterId::Clean;effects.shakal=static_cast<Shakal>(99);CHECK(!apply_effects(source,effects));
        source.pixels.pop_back();CHECK(!apply_effects(source,Effects{}));});
}
