#include "../QtScrcpy/gamepad/gamepadstate.h"
#include <cassert>

int main()
{
    using gamepad::Control;
    gamepad::State state;
    state.bind(1, Control::LxNegative);
    state.bind(2, Control::LxPositive);
    state.bind(3, Control::South);
    state.bind(4, Control::South);
    state.bind(3, Control::DpadUp);
    state.bind(5, Control::LeftTrigger);
    assert(!state.input(99, true));
    assert(state.input(1, true));
    state.advance(100);
    assert(state.report().lx > 0 && state.report().lx < 32768);
    state.advance(400);
    assert(state.report().lx == 0);
    state.input(2, true);
    state.advance(20);
    assert(state.report().lx == 32768);
    state.input(1, false);
    state.advance(100);
    assert(state.report().lx > 32768 && state.report().lx < 65535);
    state.input(2, false);
    state.advance(0);
    assert(state.report().lx == 32768);
    state.input(3, true);
    state.input(4, true);
    state.input(5, true);
    assert(state.report().buttons == 1 && state.report().up && state.report().leftTrigger == 32767);
    state.input(3, false);
    assert(state.report().buttons == 1 && !state.report().up);
    state.reset();
    assert(state.report().buttons == 0 && state.report().leftTrigger == 0);
    assert(state.input(4, true));
    state.clearBindings();
    assert(!state.input(4, true) && state.report().buttons == 0);
}
