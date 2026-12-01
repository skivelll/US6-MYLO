#include "mylo/capture.hpp"
#include "mylo/filters.hpp"
#include "mylo/photo_store.hpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace mylo;

void charts(const fs::path& directory) {
    fs::create_directories(directory);
    constexpr int side = 240;
    std::vector<std::uint16_t> input(side * side), output(input.size());
    // Synthetic colour patches and neutral ramp, not a camera photograph.
    const int colours[6][3]{{255, 40, 30}, {30, 240, 50}, {40, 70, 255},
                           {220, 160, 120}, {200, 80, 160}, {40, 190, 210}};
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        const auto& colour = colours[x / 40];
        int r = colour[0] * y / 199, g = colour[1] * y / 199, b = colour[2] * y / 199;
        if (y >= 200) r = g = b = x * 255 / 239;
        input[y * side + x] = static_cast<std::uint16_t>((r * 31 / 255) << 11 |
                                                       (g * 63 / 255) << 5 | (b * 31 / 255));
    }
    const char* files[]{"clean", "warm_memory", "summer_2007", "cold_yard", "pink_noise", "mono"};
    for (int id = 0; id < 6; ++id) {
        if (!filter_rgb565(static_cast<FilterId>(id), input.data(), output.data(), input.size()))
            throw std::runtime_error("Filter failed");
        std::ofstream image(directory / (std::string(files[id]) + ".ppm"), std::ios::binary);
        image << "P6\n240 240\n255\n";
        for (auto pixel : output) {
            const char rgb[]{static_cast<char>((pixel >> 11) * 255 / 31),
                             static_cast<char>(((pixel >> 5) & 63) * 255 / 63),
                             static_cast<char>((pixel & 31) * 255 / 31)};
            image.write(rgb, 3);
        }
        image.close();
        if (!image) throw std::runtime_error("Chart write failed");
        std::cout << files[id] << ".ppm\n";
    }
}

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string(argv[1]) == "--charts") {
            charts(argv[2]); return 0;
        }
        if (argc != 3) {
            std::cerr << "Usage: mylo_demo <source.jpg> <private-output-directory>\n"
                         "       mylo_demo --charts <output-directory>\n"
                         "Host simulation only: no camera, JPEG filtering or hardware drivers.\n";
            return 2;
        }
        std::ifstream source(argv[1], std::ios::binary);
        if (!source) throw std::runtime_error("Cannot open source JPEG");
        const std::vector<std::uint8_t> frame{std::istreambuf_iterator<char>(source), {}};
        fs::create_directories(argv[2]);
        PhotoStore store(argv[2]); CaptureController controller;
        controller.press(); controller.release();
        for (;;) {
            const auto commands = controller.commands();
            if (commands.empty()) break;
            for (auto command : commands) {
                switch (command.kind) {
                case CommandKind::Focus:
                    std::cout << "Simulated focus\n";
                    controller.focus_result(command.operation, true); break;
                case CommandKind::Capture:
                    std::cout << "Using source JPEG as captured frame\n";
                    controller.capture_result(command.operation, true); break;
                case CommandKind::Save: {
                    const auto result = store.save_original(frame);
                    if (result) std::cout << "Saved " << result.path << '\n';
                    controller.save_result(command.operation, static_cast<bool>(result));
                    break;
                }
                case CommandKind::SuccessSound:
                    std::cout << "Success notification (no real speaker)\n"; break;
                case CommandKind::Cancel: break;
                }
            }
        }
        if (controller.state() != CaptureState::Preview)
            throw std::runtime_error("Capture did not save successfully");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
