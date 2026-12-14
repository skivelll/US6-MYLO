#include "mylo/capture.hpp"
#include <algorithm>

namespace mylo {
void CaptureController::emit(CommandKind kind) { commands_.push_back({kind, operation_}); }
bool CaptureController::matches(std::uint64_t id, CaptureState expected) const {
    return id == operation_ && state_ == expected;
}
std::vector<Command> CaptureController::commands() {
    std::vector<Command> result;
    result.swap(commands_);
    return result;
}
void CaptureController::press() {
    if (pressed_) return;
    pressed_ = true;
    if (state_ != CaptureState::Preview) return;
    ++operation_;
    error_ = CaptureError::None;
    focus_ms_ = 0;
    state_ = CaptureState::Focusing;
    emit(CommandKind::Focus);
}
void CaptureController::release() { pressed_ = false; }
void CaptureController::accept_unfocused() {
    if (state_ != CaptureState::FocusFailed) return;
    error_ = CaptureError::None;
    state_ = CaptureState::Capturing;
    emit(CommandKind::Capture);
}
void CaptureController::tick(std::uint32_t elapsed_ms) {
    if (state_ != CaptureState::Focusing) return;
    if (elapsed_ms >= 3000 - focus_ms_) {
        state_ = CaptureState::FocusFailed;
        error_ = CaptureError::FocusTimeout;
        emit(CommandKind::Cancel);
    } else {
        focus_ms_ += elapsed_ms;
    }
}
void CaptureController::cancel() {
    // Cancellation is also resource cleanup: never drop an undelivered Cancel,
    // including cleanup for an older operation when the user cancels again.
    commands_.erase(std::remove_if(commands_.begin(), commands_.end(),
        [](const Command& command) { return command.kind != CommandKind::Cancel; }), commands_.end());
    const bool cleanup_queued = std::any_of(commands_.begin(), commands_.end(),
        [this](const Command& command) { return command.operation == operation_; });
    if (state_ != CaptureState::Preview && !cleanup_queued) emit(CommandKind::Cancel);
    ++operation_;
    state_ = CaptureState::Preview;
    error_ = CaptureError::None;
}
void CaptureController::focus_result(std::uint64_t id, bool success) {
    if (!matches(id, CaptureState::Focusing)) return;
    if (success) {
        state_ = CaptureState::Capturing;
        emit(CommandKind::Capture);
    } else {
        state_ = CaptureState::FocusFailed;
        error_ = CaptureError::FocusFailed;
    }
}
void CaptureController::capture_result(std::uint64_t id, bool success) {
    if (!matches(id, CaptureState::Capturing)) return;
    if (success) {
        state_ = CaptureState::Saving;
        // The final frame is immutable. Signal that the camera may move,
        // independently of the eventual result of the SD write.
        emit(CommandKind::ShutterSound);
        emit(CommandKind::Save);
    } else {
        state_ = CaptureState::Error;
        error_ = CaptureError::CaptureFailed;
    }
}
void CaptureController::save_result(std::uint64_t id, bool success) {
    if (!matches(id, CaptureState::Saving)) return;
    if (success) {
        state_ = CaptureState::Preview;
    } else {
        state_ = CaptureState::Error;
        error_ = CaptureError::SaveFailed;
    }
}
}
