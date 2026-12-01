#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace mylo {
struct Photo { std::uint32_t number; std::filesystem::path path; };
enum class StoreError { None, InvalidJpeg, Unavailable, Exhausted, WriteFailed };
struct SaveResult {
    StoreError error;
    std::filesystem::path path;
    explicit operator bool() const { return error == StoreError::None; }
};
// Host adapter: root must be an existing, privately owned directory.
// Single writer, including other processes. Never mount shared SD concurrently.
class PhotoStore {
public:
    explicit PhotoStore(std::filesystem::path root) : root_(std::move(root)) {}
    SaveResult save_original(const std::vector<std::uint8_t>& jpeg);
    std::vector<Photo> list(std::size_t offset, std::size_t limit) const;
private:
    std::filesystem::path root_;
};
}
