#include "mylo/filters.hpp"
#include "test.hpp"
#include <array>
#include <cstring>
#include <limits>
using namespace mylo;
int main() {
    test("clean_is_bit_exact_and_source_is_unchanged", [] {
        const std::array<std::uint16_t, 6> pixels{0, 0xffff, 0xf800, 0x07e0, 0x001f, 0x8410};
        auto original = pixels; std::array<std::uint16_t, 6> output{};
        CHECK(filter_rgb565(FilterId::Clean, pixels.data(), output.data(), pixels.size()));
        CHECK(output == pixels); CHECK(pixels == original);
    });
    test("all_six_agreed_names_are_present", [] {
        const char* names[]{"ЧИСТО", "ТЁПЛАЯ ПАМЯТЬ", "ЛЕТО 2007", "ХОЛОДНЫЙ ДВОР", "РОЗОВЫЙ ШУМ", "Ч/Б ДЕЛА"};
        for (int i = 0; i < 6; ++i) CHECK(std::strcmp(filter_name(static_cast<FilterId>(i)), names[i]) == 0);
        CHECK(filter_name(static_cast<FilterId>(99)) == nullptr);
    });
    test("grey_takes_on_the_intended_colour_character", [] {
        std::uint16_t grey = 0x8410, warm{}, cold{}, pink{};
        CHECK(filter_rgb565(FilterId::WarmMemory, &grey, &warm, 1));
        CHECK(filter_rgb565(FilterId::ColdYard, &grey, &cold, 1));
        CHECK(filter_rgb565(FilterId::PinkNoise, &grey, &pink, 1));
        CHECK((warm >> 11) > (warm & 31));
        CHECK((cold & 31) > (cold >> 11));
        CHECK((pink >> 11) * 2 > ((pink >> 5) & 63));
        CHECK((pink & 31) * 2 > ((pink >> 5) & 63));
    });
    test("mono_has_luminance_order_and_neutral_channels", [] {
        std::uint16_t input[]{0xf800, 0x07e0, 0x001f}, output[3]{};
        CHECK(filter_rgb565(FilterId::Mono, input, output, 3));
        CHECK(output[1] > output[0]); CHECK(output[0] > output[2]);
        for (auto pixel : output) {
            CHECK((pixel >> 11) == (pixel & 31));
            CHECK(std::abs(int((pixel >> 5) & 63) - int(pixel & 31) * 2) <= 1);
        }
    });
    test("in_place_matches_separate_and_all_colours_stay_bounded", [] {
        std::array<std::uint16_t, 65536> input{}, output{};
        for (std::size_t i = 0; i < input.size(); ++i) input[i] = static_cast<std::uint16_t>(i);
        for (int id = 0; id < 6; ++id) {
            auto in_place = input;
            CHECK(filter_rgb565(static_cast<FilterId>(id), input.data(), output.data(), input.size()));
            CHECK(filter_rgb565(static_cast<FilterId>(id), in_place.data(), in_place.data(), input.size()));
            CHECK(in_place == output);
            CHECK(input.front() == 0); CHECK(input.back() == 65535);
            CHECK(output[0] != output[65535]);
        }
    });
    test("bad_arguments_do_not_modify_output", [] {
        std::uint16_t pixels[]{1, 2, 3, 4};
        CHECK(!filter_rgb565(FilterId::Clean, pixels, pixels + 1, 3));
        CHECK(pixels[1] == 2); CHECK(pixels[3] == 4);
        CHECK(!filter_rgb565(FilterId::Clean, pixels + 1, pixels, 3));
        CHECK(!filter_rgb565(static_cast<FilterId>(99), pixels, pixels, 4));
        CHECK(!filter_rgb565(FilterId::Mono, nullptr, pixels, 1));
        CHECK(!filter_rgb565(FilterId::Mono, pixels, nullptr, 1));
        CHECK(!filter_rgb565(FilterId::Clean, pixels, pixels, std::numeric_limits<std::size_t>::max()));
        CHECK(filter_rgb565(FilterId::Mono, nullptr, nullptr, 0));
    });
}
