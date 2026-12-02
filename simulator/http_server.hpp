#pragma once
#include <filesystem>
#include <memory>
#include <string>
namespace mylo {
// Desktop-only loopback counterpart of the camera's Wi-Fi gallery.
class HostGalleryServer {
public:
    HostGalleryServer();
    ~HostGalleryServer();
    HostGalleryServer(const HostGalleryServer&) = delete;
    HostGalleryServer& operator=(const HostGalleryServer&) = delete;
    bool start(const std::filesystem::path& root);
    void stop();
    std::string url() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
