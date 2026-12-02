#include "mylo/focus_gate.hpp"
#include "test.hpp"
using namespace mylo;
int main() {
    test("old_focused_status_does_not_acknowledge_new_focus",[]{
        FocusGate gate;CHECK(!gate.result(1,100,false,true));gate.start(1,100);
        CHECK(!gate.result(1,200,false,true));CHECK(!gate.result(1,210,true,false));
        CHECK(gate.result(1,250,false,true));
        gate.start(2,300);CHECK(!gate.result(2,400,false,true));
        CHECK(!gate.result(1,400,true,true));
    });
    test("settle_interval_wrap_and_cancel_are_bounded",[]{
        FocusGate gate;gate.start(7,0xfffffff0u);
        CHECK(!gate.result(7,0xfffffff1u,true,false));CHECK(!gate.result(7,0u,false,true));
        CHECK(gate.result(7,100u,false,true));gate.reset();CHECK(!gate.result(7,200,true,true));
    });
}
