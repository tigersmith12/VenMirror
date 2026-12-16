#ifndef VENMIRROR_GAMEPADREPORT_H
#define VENMIRROR_GAMEPADREPORT_H

#include <array>
#include <cstdint>

// The descriptor and report layout match scrcpy 4.1's HID gamepad
// (Genymobile/scrcpy, Apache-2.0). UHID control messages use big-endian
// fields, but the values inside this HID report are little-endian.
namespace gamepad {

inline std::array<std::uint8_t, 80> reportDescriptor()
{
    return {{
        0x05, 0x01, 0x09, 0x05, 0xa1, 0x01, 0xa1, 0x00,
        0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x33,
        0x09, 0x34, 0x15, 0x00, 0x27, 0xff, 0xff, 0x00,
        0x00, 0x75, 0x10, 0x95, 0x04, 0x81, 0x02, 0x05,
        0x01, 0x09, 0x32, 0x09, 0x35, 0x15, 0x00, 0x26,
        0xff, 0x7f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
        0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00,
        0x25, 0x01, 0x95, 0x10, 0x75, 0x01, 0x81, 0x02,
        0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08,
        0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0xc0, 0xc0
    }};
}

struct Report {
    std::uint16_t lx = 32768;
    std::uint16_t ly = 32768;
    std::uint16_t rx = 32768;
    std::uint16_t ry = 32768;
    std::uint16_t leftTrigger = 0;
    std::uint16_t rightTrigger = 0;
    std::uint16_t buttons = 0;
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;

    std::array<std::uint8_t, 15> bytes() const
    {
        std::array<std::uint8_t, 15> result = {{}};
        const std::uint16_t values[] = {lx, ly, rx, ry,
            static_cast<std::uint16_t>(leftTrigger > 32767 ? 32767 : leftTrigger),
            static_cast<std::uint16_t>(rightTrigger > 32767 ? 32767 : rightTrigger), buttons};
        for (unsigned int i = 0; i < 7; ++i) {
            result[i * 2] = static_cast<std::uint8_t>(values[i] & 0xff);
            result[i * 2 + 1] = static_cast<std::uint8_t>(values[i] >> 8);
        }
        // Opposite directions cancel rather than producing an invalid hat.
        const int x = static_cast<int>(right) - static_cast<int>(left);
        const int y = static_cast<int>(down) - static_cast<int>(up);
        if (y < 0) result[14] = x < 0 ? 8 : (x > 0 ? 2 : 1);
        else if (y > 0) result[14] = x < 0 ? 6 : (x > 0 ? 4 : 5);
        else result[14] = x < 0 ? 7 : (x > 0 ? 3 : 0);
        return result;
    }
};

} // namespace gamepad
#endif
