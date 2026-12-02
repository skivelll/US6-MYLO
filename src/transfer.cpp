#include "mylo/transfer.hpp"
#include <iomanip>
#include <sstream>

namespace mylo {
void TransferController::emit(TransferCommandKind kind) { pending_.push_back({kind, mode_, operation_}); }
std::vector<TransferCommand> TransferController::commands() {
    std::vector<TransferCommand> result; result.swap(pending_); return result;
}
bool TransferController::request(TransferMode mode, bool capture_busy) {
    if (state_ != TransferState::Camera || capture_busy) return false;
    mode_ = mode; ++operation_; stop_requested_ = false;
    state_ = TransferState::Preparing; emit(TransferCommandKind::CloseCamera); return true;
}
void TransferController::camera_closed(std::uint64_t id, bool success) {
    if (id != operation_ || state_ != TransferState::Preparing) return;
    if (!success) { state_ = TransferState::Fault; return; }
    if (stop_requested_) { state_ = TransferState::Stopping; emit(TransferCommandKind::CloseExternal); }
    else { state_ = TransferState::Opening; emit(TransferCommandKind::OpenExternal); }
}
void TransferController::external_opened(std::uint64_t id, bool success) {
    if (id != operation_ || state_ != TransferState::Opening) return;
    if (!success || stop_requested_) {
        state_ = TransferState::Stopping; emit(TransferCommandKind::CloseExternal);
    } else state_ = TransferState::Active;
}
void TransferController::stop() {
    stop_requested_ = true;
    if (state_ == TransferState::Active || state_ == TransferState::Fault) {
        state_ = TransferState::Stopping; emit(TransferCommandKind::CloseExternal);
    }
    // Preparing/Opening must finish before resources can be safely restored.
}
void TransferController::external_closed(std::uint64_t id, bool success) {
    if (id != operation_ || state_ != TransferState::Stopping) return;
    if (!success) { state_ = TransferState::Fault; return; }
    state_ = TransferState::Restoring; emit(TransferCommandKind::OpenCamera);
}
void TransferController::camera_opened(std::uint64_t id, bool success) {
    if (id != operation_ || state_ != TransferState::Restoring) return;
    state_ = success ? TransferState::Camera : TransferState::Fault;
}
namespace {
std::uint32_t decimal(const std::string& value) {
    std::uint32_t number = 0;
    for (char c : value) {
        if (c < '0' || c > '9') return 0;
        number = number * 10 + static_cast<unsigned>(c - '0');
    }
    return number;
}
}
std::optional<PhotoReference> parse_photo_filename(const std::string& name) {
    if ((name.size() != 15 && name.size() != 25) || name.compare(0, 5, "MYLO_") ||
        name.compare(name.size() - 4, 4, ".JPG")) return {};
    const auto number = decimal(name.substr(5, 6));
    if (!number) return {};
    std::uint32_t edit = 0;
    if (name.size() == 25) {
        if (name.compare(11, 6, "_EDIT_")) return {};
        edit = decimal(name.substr(17, 4));
        if (!edit) return {};
    }
    return PhotoReference{number, static_cast<std::uint16_t>(edit)};
}
std::string photo_filename(PhotoReference photo) {
    if (!photo.number || photo.number > 999999 || photo.edit > 9999) return {};
    std::ostringstream name;
    name << "MYLO_" << std::setfill('0') << std::setw(6) << photo.number;
    if (photo.edit) name << "_EDIT_" << std::setw(4) << photo.edit;
    return name.str() + ".JPG";
}
}
