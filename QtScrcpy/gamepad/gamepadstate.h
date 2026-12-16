#ifndef VENMIRROR_GAMEPADSTATE_H
#define VENMIRROR_GAMEPADSTATE_H

#include "gamepadreport.h"
#include <algorithm>
#include <map>
#include <set>
#include <vector>

namespace gamepad {

// Input identifiers are supplied by the caller, which keeps keyboard and
// mouse identifiers in separate namespaces. Multiple controls may share an
// input, and several inputs may be bound to the same control.
enum class Control {
    South, East, West, North, LeftShoulder, RightShoulder,
    Back, Start, Guide, LeftStick, RightStick, LeftTrigger, RightTrigger,
    DpadUp, DpadDown, DpadLeft, DpadRight,
    LxNegative, LxPositive, LyNegative, LyPositive,
    RxNegative, RxPositive, RyNegative, RyPositive
};

class State {
public:
    void bind(int input, Control control)
    {
        std::vector<Control> &controls = m_bindings[input];
        if (std::find(controls.begin(), controls.end(), control) == controls.end()) {
            controls.push_back(control);
        }
    }

    // Returns true only when this input belongs to the controller mapping.
    bool input(int inputId, bool pressed)
    {
        if (m_bindings.find(inputId) == m_bindings.end()) return false;
        if (pressed) m_pressed.insert(inputId);
        else m_pressed.erase(inputId);
        return true;
    }

    void clearBindings()
    {
        reset();
        m_bindings.clear();
    }

    // Call on focus loss, mapping changes, editor entry, and disconnect.
    void reset()
    {
        m_pressed.clear();
        for (int &axis : m_axes) axis = 0;
    }

    // Advance the sticks using elapsed time, not a number of timer ticks.
    // Full deflection takes 500 ms. Releasing or changing direction is
    // immediate so a lost release cannot leave a stick drifting.
    void advance(unsigned int elapsedMs)
    {
        const int directions[] = {
            direction(Control::LxNegative, Control::LxPositive),
            direction(Control::LyNegative, Control::LyPositive),
            direction(Control::RxNegative, Control::RxPositive),
            direction(Control::RyNegative, Control::RyPositive)
        };
        const unsigned int boundedMs = std::min(elapsedMs, 500u);
        const int step = static_cast<int>((32768u * boundedMs + 499u) / 500u);
        for (unsigned int i = 0; i < 4; ++i) {
            const int dir = directions[i];
            if (dir == 0) {
                m_axes[i] = 0;
            } else {
                if ((dir < 0 && m_axes[i] > 0) || (dir > 0 && m_axes[i] < 0)) m_axes[i] = 0;
                m_axes[i] = std::max(-32768, std::min(32767, m_axes[i] + dir * step));
            }
        }
    }

    Report report() const
    {
        Report r;
        r.lx = axisValue(m_axes[0]);
        r.ly = axisValue(m_axes[1]);
        r.rx = axisValue(m_axes[2]);
        r.ry = axisValue(m_axes[3]);
        if (active(Control::South)) r.buttons |= 0x0001;
        if (active(Control::East)) r.buttons |= 0x0002;
        if (active(Control::West)) r.buttons |= 0x0008;
        if (active(Control::North)) r.buttons |= 0x0010;
        if (active(Control::LeftShoulder)) r.buttons |= 0x0040;
        if (active(Control::RightShoulder)) r.buttons |= 0x0080;
        if (active(Control::Back)) r.buttons |= 0x0400;
        if (active(Control::Start)) r.buttons |= 0x0800;
        if (active(Control::Guide)) r.buttons |= 0x1000;
        if (active(Control::LeftStick)) r.buttons |= 0x2000;
        if (active(Control::RightStick)) r.buttons |= 0x4000;
        r.leftTrigger = active(Control::LeftTrigger) ? 32767 : 0;
        r.rightTrigger = active(Control::RightTrigger) ? 32767 : 0;
        r.up = active(Control::DpadUp);
        r.down = active(Control::DpadDown);
        r.left = active(Control::DpadLeft);
        r.right = active(Control::DpadRight);
        return r;
    }

private:
    bool active(Control control) const
    {
        for (int inputId : m_pressed) {
            const auto it = m_bindings.find(inputId);
            if (it != m_bindings.end()
                && std::find(it->second.begin(), it->second.end(), control) != it->second.end()) return true;
        }
        return false;
    }
    int direction(Control negative, Control positive) const
    {
        return static_cast<int>(active(positive)) - static_cast<int>(active(negative));
    }
    static std::uint16_t axisValue(int value)
    {
        return static_cast<std::uint16_t>(value + 32768);
    }

    std::map<int, std::vector<Control>> m_bindings;
    std::set<int> m_pressed;
    int m_axes[4] = {0, 0, 0, 0};
};
} // namespace gamepad
#endif
