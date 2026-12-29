#pragma once
#include "mylo/filters.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace mylo {
// TIFF IFD0 with a single SHORT Orientation=1. No private metadata.
inline constexpr std::uint8_t upright_exif[]={
    0xff,0xe1,0,34,'E','x','i','f',0,0,'I','I',42,0,8,0,0,0,
    1,0,0x12,1,3,0,1,0,0,0,1,0,0,0,0,0,0,0
};
struct Image { int width = 0, height = 0; std::vector<std::uint16_t> pixels; };
enum class ImageError { None, InvalidJpeg, TooLarge, InvalidImage, InvalidDate, EncodeFailed };
struct ImageResult {
    Image image; ImageError error = ImageError::None;
    explicit operator bool() const { return error == ImageError::None; }
};
struct JpegResult {
    std::vector<std::uint8_t> bytes; int width = 0, height = 0;
    ImageError error = ImageError::None;
    explicit operator bool() const { return error == ImageError::None; }
};
struct CivilDate { int year = 0, month = 0, day = 0; };
enum class Shakal { None, Light, Strong, Legendary };
struct Effects {
    FilterId filter = FilterId::Clean;
    Shakal shakal = Shakal::None;
    bool date_stamp = false;
    std::optional<CivilDate> date;
};
bool valid_date(CivilDate date);
// Rotate RGB565 pixels 90 degrees clockwise without modifying the source.
ImageResult rotate_clockwise(const Image& source);
ImageResult rotate_counterclockwise(const Image& source);
// Host TIFF parser. Zero means missing or invalid, 1 is explicitly upright.
unsigned exif_orientation(const std::vector<std::uint8_t>& bytes);
ImageResult decode_jpeg(const std::vector<std::uint8_t>& bytes, std::size_t max_pixels = 16000000);
JpegResult encode_jpeg(const Image& image, int quality = 90, bool upright = false);
ImageResult apply_effects(const Image& source, const Effects& effects, int max_edge = 640);
ImageResult rotate_quarters(Image image, unsigned turns);
JpegResult process_jpeg(const std::vector<std::uint8_t>& bytes, const Effects& effects, int max_edge = 640, unsigned turns = 0);
}
