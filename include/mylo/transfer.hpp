#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mylo {
enum class TransferMode { Wifi, Usb };
enum class TransferState { Camera, Preparing, Opening, Active, Stopping, Restoring, Fault };
enum class TransferCommandKind { CloseCamera, OpenExternal, CloseExternal, OpenCamera };
struct TransferCommand { TransferCommandKind kind; TransferMode mode; std::uint64_t operation; };
// Single event-loop policy. Adapter must acknowledge actual flush/unmount/stop,
// never acknowledge asynchronous USB host disconnect before it has happened.
class TransferController {
public:
    bool request(TransferMode mode, bool capture_busy);
    void camera_closed(std::uint64_t id, bool success);
    void external_opened(std::uint64_t id, bool success);
    void stop();
    void external_closed(std::uint64_t id, bool success);
    void camera_opened(std::uint64_t id, bool success);
    std::vector<TransferCommand> commands();
    TransferState state() const { return state_; }
    bool camera_access() const { return state_ == TransferState::Camera; }
    bool external_access() const { return state_ == TransferState::Active; }
    std::uint64_t operation() const { return operation_; }
private:
    void emit(TransferCommandKind kind);
    TransferState state_ = TransferState::Camera;
    TransferMode mode_ = TransferMode::Wifi;
    std::uint64_t operation_ = 0;
    bool stop_requested_ = false;
    std::vector<TransferCommand> pending_;
};
struct PhotoReference { std::uint32_t number; std::uint16_t edit; };
// Canonical bare names only: no paths, URL escapes, suffixes or zero IDs.
std::optional<PhotoReference> parse_photo_filename(const std::string& name);
std::string photo_filename(PhotoReference photo);
}
