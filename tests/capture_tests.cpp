#include "mylo/capture.hpp"
#include "test.hpp"
using namespace mylo;

int main() {
    test("one_shot", [] {
        CaptureController camera;
        camera.press();
        const auto id = camera.operation();
        CHECK(camera.commands().at(0).kind == CommandKind::Focus);
        camera.focus_result(id, true);
        CHECK(camera.commands().at(0).kind == CommandKind::Capture);
        camera.capture_result(id, true);
        CHECK(camera.commands().at(0).kind == CommandKind::Save);
        camera.save_result(id, true);
        CHECK(camera.state() == CaptureState::Preview);
        CHECK(camera.commands().at(0).kind == CommandKind::SuccessSound);
    });
    test("held_button_requires_release", [] {
        CaptureController c;
        c.press(); const auto id = c.operation(); c.commands();
        c.press(); CHECK(c.commands().empty());
        c.focus_result(id, true); c.commands(); c.capture_result(id, true); c.commands();
        c.save_result(id, true); c.commands();
        c.press(); CHECK(c.commands().empty());
        c.release(); c.press(); CHECK(c.operation() != id);
    });
    test("busy_press_does_not_queue_a_shot", [] {
        CaptureController c;
        c.press(); c.commands(); c.release(); c.press();
        CHECK(c.commands().empty());
        CHECK(c.operation() == 1);
    });
    test("focus_failure_requires_explicit_unfocused_choice", [] {
        CaptureController c;
        c.press(); c.commands(); c.focus_result(c.operation(), false);
        CHECK(c.state() == CaptureState::FocusFailed);
        CHECK(c.commands().empty());
        c.accept_unfocused();
        CHECK(c.commands().at(0).kind == CommandKind::Capture);
        CHECK(c.error() == CaptureError::None);
    });
    test("focus_timeout_is_bounded_and_cancels_adapter", [] {
        CaptureController c;
        c.press(); c.commands(); c.tick(2999);
        CHECK(c.state() == CaptureState::Focusing);
        c.tick(0xffffffffu);
        CHECK(c.error() == CaptureError::FocusTimeout);
        CHECK(c.commands().at(0).kind == CommandKind::Cancel);
        c.focus_result(c.operation(), true);
        CHECK(c.commands().empty());
    });
    test("failed_write_never_sounds_success_and_can_retry", [] {
        CaptureController c;
        c.press(); const auto id = c.operation(); c.commands();
        c.focus_result(id, true); c.commands(); c.capture_result(id, true); c.commands();
        c.save_result(id, false);
        CHECK(c.error() == CaptureError::SaveFailed);
        CHECK(c.commands().empty());
        c.cancel(); c.commands(); c.release(); c.press();
        CHECK(c.state() == CaptureState::Focusing);
        CHECK(c.operation() != id);
    });
    test("capture_failure_never_requests_save", [] {
        CaptureController c;
        c.press(); c.commands(); c.focus_result(c.operation(), true); c.commands();
        c.capture_result(c.operation(), false);
        CHECK(c.error() == CaptureError::CaptureFailed);
        CHECK(c.commands().empty());
    });
    test("cancel_discards_pending_work_and_rejects_old_results", [] {
        CaptureController c;
        c.press(); const auto old = c.operation();
        c.cancel();
        auto commands = c.commands();
        CHECK(commands.size() == 1);
        CHECK(commands[0].kind == CommandKind::Cancel);
        CHECK(commands[0].operation == old);
        c.release(); c.press(); c.commands();
        c.focus_result(old, true); c.capture_result(old, true); c.save_result(old, true);
        CHECK(c.state() == CaptureState::Focusing);
        CHECK(c.commands().empty());
    });
    test("out_of_order_or_duplicate_results_are_ignored", [] {
        CaptureController c;
        c.accept_unfocused(); CHECK(c.commands().empty());
        c.press(); const auto id = c.operation(); c.commands();
        c.save_result(id, true); c.capture_result(id, true);
        CHECK(c.commands().empty());
        c.focus_result(id, true); c.commands(); c.focus_result(id, true);
        CHECK(c.commands().empty());
    });
    test("repeated_cancel_preserves_adapter_cleanup_before_retry", [] {
        CaptureController c;
        c.press(); const auto old = c.operation(); c.commands();
        c.focus_result(old, true); c.commands(); c.capture_result(old, true); c.commands();
        c.cancel(); c.cancel();
        c.release(); c.press();
        const auto commands = c.commands();
        CHECK(commands.size() == 2);
        CHECK(commands[0].kind == CommandKind::Cancel);
        CHECK(commands[0].operation == old);
        CHECK(commands[1].kind == CommandKind::Focus);
        CHECK(commands[1].operation == c.operation());
    });
}
