#pragma once
#include "mylo/images.hpp"
#include <filesystem>
#include <functional>
#include <vector>

namespace mylo {
enum class GalleryError { None, Unavailable, NotFound, InvalidImage, ConfirmationRequired, WriteFailed, Exhausted, Cancelled, Conflict, RecoveryRequired };
struct GalleryPhoto { std::uint32_t number; std::filesystem::path path; int width, height; };
struct GalleryPage {
    std::vector<GalleryPhoto> photos; std::uint32_t next_before = 0;
    GalleryError error = GalleryError::None;
};
struct GallerySave {
    std::filesystem::path path; int width = 0, height = 0;
    GalleryError error = GalleryError::None;
    explicit operator bool() const { return error == GalleryError::None; }
};
// Host filesystem adapter, exclusive writer/private root as with PhotoStore.
class Gallery {
public:
    explicit Gallery(std::filesystem::path root);
    bool recover() const;
    bool has_edit(std::uint32_t id) const;
    ImageResult edit_frame(std::uint32_t id) const;
    GalleryPage page(std::uint32_t before_number = 1000000, std::size_t limit = 12,
                     std::function<bool()> cancelled = {}) const;
    ImageResult thumbnail(std::uint32_t number, int max_edge = 200) const;
    ImageResult preview(std::uint32_t number, const Effects& effects, int max_edge = 640, unsigned turns = 0) const;
    GallerySave save_derivative(std::uint32_t number, const Effects& effects, unsigned turns = 0);
    GalleryError erase(std::uint32_t number, bool confirmed);
private:
    std::filesystem::path root_;
};
}
