#pragma once
#include <cstdint>
#include <vector>

namespace mylo {
enum class CaptureState { Preview, Focusing, FocusFailed, Capturing, Saving, Error };
enum class CaptureError { None, FocusFailed, FocusTimeout, CaptureFailed, SaveFailed };
enum class CommandKind { Focus, Capture, Save, Cancel, SuccessSound };
struct Command { CommandKind kind; std::uint64_t operation; };

// Call on one application thread. Adapter callbacks must be posted to that thread.
// Adapter owns the frame: release on save completion, failure or Cancel.
class CaptureController {
public:
    void press();
    void release();
    void focus_result(std::uint64_t id, bool success);
    void accept_unfocused();
    void capture_result(std::uint64_t id, bool success);
    void save_result(std::uint64_t id, bool success);
    void tick(std::uint32_t elapsed_ms);
    void cancel();
    std::vector<Command> commands();
    CaptureState state() const { return state_; }
    CaptureError error() const { return error_; }
    std::uint64_t operation() const { return operation_; }
private:
    void emit(CommandKind kind);
    bool matches(std::uint64_t id, CaptureState expected) const;
    CaptureState state_ = CaptureState::Preview;
    CaptureError error_ = CaptureError::None;
    std::uint64_t operation_ = 0;
    std::uint32_t focus_ms_ = 0;
    bool pressed_ = false;
    std::vector<Command> commands_;
};
}
