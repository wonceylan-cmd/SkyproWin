#include "../src/common/vk_to_hid.h"
#include "../src/core/HidRelay.h"
#include <cassert>
#include <cstdio>

int main() {
    // 1. Keymap tests
    assert(skyproVkToHidUsage('A', 0, 0) == 0x04);
    assert(skyproVkToHidUsage('Z', 0, 0) == 0x1D);
    assert(skyproVkToHidUsage('1', 0, 0) == 0x1E);
    assert(skyproVkToHidUsage('0', 0, 0) == 0x27);
    assert(skyproVkToHidUsage(VK_F1, 0, 0) == 0x3A);
    assert(skyproVkToHidUsage(VK_F12, 0, 0) == 0x45);
    assert(skyproVkToHidUsage(VK_RETURN, 0, 0) == 0x28);
    assert(skyproVkToHidUsage(VK_RETURN, 0, 1) == 0x58); // Numpad Enter
    assert(skyproVkToHidUsage(VK_LEFT, 0, 1) == 0x50);
    assert(skyproVkToHidUsage(VK_ESCAPE, 0, 0) == 0x29);

    // Modifier masks
    assert(skyproVkToModifierMask(VK_LCONTROL, 0) == SKYPRO_MOD_LCTRL);
    assert(skyproVkToModifierMask(VK_CONTROL, 1)  == SKYPRO_MOD_RCTRL);
    assert(skyproVkToModifierMask(VK_LMENU, 0)    == SKYPRO_MOD_LALT);
    assert(skyproVkToModifierMask(VK_RWIN, 1)     == SKYPRO_MOD_RGUI);

    // 2. Multi-monitor virtual desktop coordinate scaling tests
    // Example: Left secondary monitor (-1920..0) + primary 1920x1080 -> total width 3840
    auto tl = SkyproPixelToHidAbs(-1920, 0, -1920, 0, 3840, 1080);
    assert(tl.x == 0 && tl.y == 0);

    auto br = SkyproPixelToHidAbs(1919, 1079, -1920, 0, 3840, 1080);
    assert(br.x == SKYPRO_ABS_MAX && br.y == SKYPRO_ABS_MAX);

    // Out-of-bounds clamping
    auto clamped = SkyproPixelToHidAbs(-5000, 99999, 0, 0, 1920, 1080);
    assert(clamped.x == 0 && clamped.y == SKYPRO_ABS_MAX);

    // 3. Wheel clamping
    assert(SkyproClampWheelSteps(120) == 1);
    assert(SkyproClampWheelSteps(-240) == -2);
    assert(SkyproClampWheelSteps(30) == 1);
    assert(SkyproClampWheelSteps(-30) == -1);
    assert(SkyproClampWheelSteps(50000) == 127);

    std::printf("All SkyproWin unit tests passed.\n");
    return 0;
}
