#include "../QtScrcpy/gamepad/gamepadreport.h"
#include <cassert>
#include <cstdint>

int main()
{
    gamepad::Report report;
    const auto neutral = report.bytes();
    const std::uint8_t expected[] = {0, 128, 0, 128, 0, 128, 0, 128, 0, 0, 0, 0, 0, 0, 0};
    for (unsigned int i = 0; i < neutral.size(); ++i) assert(neutral[i] == expected[i]);
    report.lx = 0x1234;
    report.ry = 0xabcd;
    report.leftTrigger = 65535;
    report.rightTrigger = 0x1234;
    report.buttons = 0x504b;
    const auto values = report.bytes();
    assert(values[0] == 0x34 && values[1] == 0x12);
    assert(values[6] == 0xcd && values[7] == 0xab);
    assert(values[8] == 0xff && values[9] == 0x7f);
    assert(values[10] == 0x34 && values[11] == 0x12);
    assert(values[12] == 0x4b && values[13] == 0x50);
    const std::uint8_t hats[16] = {0, 1, 5, 0, 7, 8, 6, 7, 3, 2, 4, 3, 0, 1, 5, 0};
    for (unsigned int i = 0; i < 16; ++i) {
        report.up = i & 1;
        report.down = i & 2;
        report.left = i & 4;
        report.right = i & 8;
        assert(report.bytes()[14] == hats[i]);
    }
    assert(gamepad::reportDescriptor().size() == 80);
}
