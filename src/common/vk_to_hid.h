#pragma once
/**
 * vk_to_hid.h
 * Maps Win32 Virtual-Key codes (plus LLKHF_EXTENDED) to USB HID Usage IDs (Usage Page 0x07).
 */

#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

// Modifier bits matching USB HID boot/standard modifier byte
#define SKYPRO_MOD_LCTRL  (1u << 0)
#define SKYPRO_MOD_LSHIFT (1u << 1)
#define SKYPRO_MOD_LALT   (1u << 2)
#define SKYPRO_MOD_LGUI   (1u << 3)
#define SKYPRO_MOD_RCTRL  (1u << 4)
#define SKYPRO_MOD_RSHIFT (1u << 5)
#define SKYPRO_MOD_RALT   (1u << 6)
#define SKYPRO_MOD_RGUI   (1u << 7)

static inline uint8_t skyproVkToModifierMask(uint32_t vkCode, int isExtended) {
    switch (vkCode) {
        case VK_LCONTROL: return SKYPRO_MOD_LCTRL;
        case VK_RCONTROL: return SKYPRO_MOD_RCTRL;
        case VK_CONTROL:  return isExtended ? SKYPRO_MOD_RCTRL : SKYPRO_MOD_LCTRL;
        case VK_LSHIFT:   return SKYPRO_MOD_LSHIFT;
        case VK_RSHIFT:   return SKYPRO_MOD_RSHIFT;
        case VK_SHIFT:    return SKYPRO_MOD_LSHIFT;
        case VK_LMENU:    return SKYPRO_MOD_LALT;
        case VK_RMENU:    return SKYPRO_MOD_RALT;
        case VK_MENU:     return isExtended ? SKYPRO_MOD_RALT : SKYPRO_MOD_LALT;
        case VK_LWIN:     return SKYPRO_MOD_LGUI;
        case VK_RWIN:     return SKYPRO_MOD_RGUI;
        default:          return 0;
    }
}

static inline uint8_t skyproVkToHidUsage(uint32_t vkCode, uint32_t scanCode, int isExtended) {
    (void)scanCode;

    // Letters A-Z -> HID 0x04..0x1D
    if (vkCode >= 'A' && vkCode <= 'Z') {
        return (uint8_t)(0x04 + (vkCode - 'A'));
    }
    // Top-row digits 1-9 -> HID 0x1E..0x26, 0 -> 0x27
    if (vkCode >= '1' && vkCode <= '9') {
        return (uint8_t)(0x1E + (vkCode - '1'));
    }
    if (vkCode == '0') {
        return 0x27;
    }
    // Function keys F1-F12 -> HID 0x3A..0x45
    if (vkCode >= VK_F1 && vkCode <= VK_F12) {
        return (uint8_t)(0x3A + (vkCode - VK_F1));
    }
    // Numpad digits 1-9 -> 0x59..0x61, 0 -> 0x62
    if (vkCode >= VK_NUMPAD1 && vkCode <= VK_NUMPAD9) {
        return (uint8_t)(0x59 + (vkCode - VK_NUMPAD1));
    }
    if (vkCode == VK_NUMPAD0) {
        return 0x62;
    }

    switch (vkCode) {
        case VK_RETURN:   return isExtended ? 0x58 : 0x28; // Numpad Enter vs Enter
        case VK_ESCAPE:   return 0x29;
        case VK_BACK:     return 0x2A;
        case VK_TAB:      return 0x2B;
        case VK_SPACE:    return 0x2C;
        case VK_OEM_MINUS:return 0x2D; // -_
        case VK_OEM_PLUS: return 0x2E; // =+
        case VK_OEM_4:    return 0x2F; // [{
        case VK_OEM_6:    return 0x30; // ]}
        case VK_OEM_5:    return 0x31; // \|
        case VK_OEM_1:    return 0x33; // ;:
        case VK_OEM_7:    return 0x34; // '"
        case VK_OEM_3:    return 0x35; // `~
        case VK_OEM_COMMA:return 0x36; // ,<
        case VK_OEM_PERIOD:return 0x37;// .>
        case VK_OEM_2:    return 0x38; // /?
        case VK_CAPITAL:  return 0x39; // Caps Lock

        case VK_SNAPSHOT: return 0x46; // PrintScreen
        case VK_SCROLL:   return 0x47; // Scroll Lock
        case VK_PAUSE:    return 0x48; // Pause
        case VK_INSERT:   return isExtended ? 0x49 : 0x62;
        case VK_HOME:     return isExtended ? 0x4A : 0x5F;
        case VK_PRIOR:    return isExtended ? 0x4B : 0x61; // Page Up
        case VK_DELETE:   return isExtended ? 0x4C : 0x63;
        case VK_END:      return isExtended ? 0x4D : 0x59;
        case VK_NEXT:     return isExtended ? 0x4E : 0x5B; // Page Down
        case VK_RIGHT:    return isExtended ? 0x4F : 0x5E;
        case VK_LEFT:     return isExtended ? 0x50 : 0x5C;
        case VK_DOWN:     return isExtended ? 0x51 : 0x5A;
        case VK_UP:       return isExtended ? 0x52 : 0x60;

        case VK_NUMLOCK:  return 0x53;
        case VK_DIVIDE:   return 0x54;
        case VK_MULTIPLY: return 0x55;
        case VK_SUBTRACT: return 0x56;
        case VK_ADD:      return 0x57;
        case VK_DECIMAL:  return 0x63;
        case VK_APPS:     return 0x65; // Menu/Application key

        // Modifier keys also have direct usages 0xE0..0xE7 if ever needed individually
        case VK_LCONTROL: return 0xE0;
        case VK_LSHIFT:   return 0xE1;
        case VK_LMENU:    return 0xE2;
        case VK_LWIN:     return 0xE3;
        case VK_RCONTROL: return 0xE4;
        case VK_RSHIFT:   return 0xE5;
        case VK_RMENU:    return 0xE6;
        case VK_RWIN:     return 0xE7;
        default:          return 0x00;
    }
}

#ifdef __cplusplus
}
#endif
