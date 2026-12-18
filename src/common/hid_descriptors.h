#pragma once
/**
 * hid_descriptors.h
 * Composite USB HID Report Descriptor for SkyproWin Virtual HID (Mouse + Keyboard).
 * Report ID 1: Absolute Pointer (0..32767) + 5 buttons + V/H Wheel
 * Report ID 2: Relative Mouse (-127..127) + 5 buttons + V/H Wheel
 * Report ID 3: Standard 104-key Keyboard (8-bit modifiers + 6KRO)
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SKYPRO_REPORT_ID_ABS_MOUSE 1
#define SKYPRO_REPORT_ID_REL_MOUSE 2
#define SKYPRO_REPORT_ID_KEYBOARD  3

#define SKYPRO_ABS_MAX             32767

#pragma pack(push, 1)
typedef struct _SKYPRO_HID_ABS_MOUSE_REPORT {
    uint8_t  reportId;   // SKYPRO_REPORT_ID_ABS_MOUSE (1)
    uint8_t  buttons;    // bit0=L, bit1=R, bit2=M, bit3=X1, bit4=X2
    uint16_t x;          // 0..32767
    uint16_t y;          // 0..32767
    int8_t   wheel;      // -127..127 (vertical)
    int8_t   pan;        // -127..127 (horizontal)
} SKYPRO_HID_ABS_MOUSE_REPORT;

typedef struct _SKYPRO_HID_REL_MOUSE_REPORT {
    uint8_t reportId;    // SKYPRO_REPORT_ID_REL_MOUSE (2)
    uint8_t buttons;     // bit0=L, bit1=R, bit2=M, bit3=X1, bit4=X2
    int8_t  dx;          // -127..127
    int8_t  dy;          // -127..127
    int8_t  wheel;       // -127..127
    int8_t  pan;         // -127..127
} SKYPRO_HID_REL_MOUSE_REPORT;

typedef struct _SKYPRO_HID_KBD_REPORT {
    uint8_t reportId;    // SKYPRO_REPORT_ID_KEYBOARD (3)
    uint8_t modifiers;   // bit0=LCtrl..bit7=RGui
    uint8_t reserved;    // 0x00
    uint8_t keys[6];     // 6-Key Rollover USB HID Usage IDs
} SKYPRO_HID_KBD_REPORT;
#pragma pack(pop)

static const uint8_t gSkyproCompositeHidDescriptor[] = {
    // ------------------------------------------------------------------
    // Collection 1: Absolute Mouse (Report ID 1)
    // ------------------------------------------------------------------
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x02,        // Usage (Mouse)
    0xA1, 0x01,        // Collection (Application)
    0x85, SKYPRO_REPORT_ID_ABS_MOUSE, // Report ID (1)
    0x09, 0x01,        //   Usage (Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    0x05, 0x09,        //     Usage Page (Button)
    0x19, 0x01,        //     Usage Minimum (Button 1)
    0x29, 0x05,        //     Usage Maximum (Button 5)
    0x15, 0x00,        //     Logical Minimum (0)
    0x25, 0x01,        //     Logical Maximum (1)
    0x95, 0x05,        //     Report Count (5)
    0x75, 0x01,        //     Report Size (1)
    0x81, 0x02,        //     Input (Data, Var, Abs)
    0x95, 0x01,        //     Report Count (1)
    0x75, 0x03,        //     Report Size (3)
    0x81, 0x01,        //     Input (Const, Array, Abs) - padding
    0x05, 0x01,        //     Usage Page (Generic Desktop)
    0x09, 0x30,        //     Usage (X)
    0x09, 0x31,        //     Usage (Y)
    0x15, 0x00,        //     Logical Minimum (0)
    0x26, 0xFF, 0x7F,  //     Logical Maximum (32767)
    0x75, 0x10,        //     Report Size (16)
    0x95, 0x02,        //     Report Count (2)
    0x81, 0x02,        //     Input (Data, Var, Abs)
    0x09, 0x38,        //     Usage (Wheel)
    0x15, 0x81,        //     Logical Minimum (-127)
    0x25, 0x7F,        //     Logical Maximum (127)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x01,        //     Report Count (1)
    0x81, 0x06,        //     Input (Data, Var, Rel)
    0x05, 0x0C,        //     Usage Page (Consumer)
    0x0A, 0x38, 0x02,  //     Usage (AC Pan)
    0x15, 0x81,        //     Logical Minimum (-127)
    0x25, 0x7F,        //     Logical Maximum (127)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x01,        //     Report Count (1)
    0x81, 0x06,        //     Input (Data, Var, Rel)
    0xC0,              //   End Collection (Physical)
    0xC0,              // End Collection (Application)

    // ------------------------------------------------------------------
    // Collection 2: Relative Mouse (Report ID 2)
    // ------------------------------------------------------------------
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x02,        // Usage (Mouse)
    0xA1, 0x01,        // Collection (Application)
    0x85, SKYPRO_REPORT_ID_REL_MOUSE, // Report ID (2)
    0x09, 0x01,        //   Usage (Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    0x05, 0x09,        //     Usage Page (Button)
    0x19, 0x01,        //     Usage Minimum (Button 1)
    0x29, 0x05,        //     Usage Maximum (Button 5)
    0x15, 0x00,        //     Logical Minimum (0)
    0x25, 0x01,        //     Logical Maximum (1)
    0x95, 0x05,        //     Report Count (5)
    0x75, 0x01,        //     Report Size (1)
    0x81, 0x02,        //     Input (Data, Var, Abs)
    0x95, 0x01,        //     Report Count (1)
    0x75, 0x03,        //     Report Size (3)
    0x81, 0x01,        //     Input (Const, Array, Abs)
    0x05, 0x01,        //     Usage Page (Generic Desktop)
    0x09, 0x30,        //     Usage (X)
    0x09, 0x31,        //     Usage (Y)
    0x09, 0x38,        //     Usage (Wheel)
    0x15, 0x81,        //     Logical Minimum (-127)
    0x25, 0x7F,        //     Logical Maximum (127)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x03,        //     Report Count (3)
    0x81, 0x06,        //     Input (Data, Var, Rel)
    0x05, 0x0C,        //     Usage Page (Consumer)
    0x0A, 0x38, 0x02,  //     Usage (AC Pan)
    0x15, 0x81,        //     Logical Minimum (-127)
    0x25, 0x7F,        //     Logical Maximum (127)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x01,        //     Report Count (1)
    0x81, 0x06,        //     Input (Data, Var, Rel)
    0xC0,              //   End Collection (Physical)
    0xC0,              // End Collection (Application)

    // ------------------------------------------------------------------
    // Collection 3: Standard 104-Key Keyboard (Report ID 3)
    // ------------------------------------------------------------------
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x06,        // Usage (Keyboard)
    0xA1, 0x01,        // Collection (Application)
    0x85, SKYPRO_REPORT_ID_KEYBOARD, // Report ID (3)
    0x05, 0x07,        //   Usage Page (Keyboard/Keypad)
    0x19, 0xE0,        //   Usage Minimum (Left Control)
    0x29, 0xE7,        //   Usage Maximum (Right GUI)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x01,        //   Logical Maximum (1)
    0x75, 0x01,        //   Report Size (1)
    0x95, 0x08,        //   Report Count (8)
    0x81, 0x02,        //   Input (Data, Var, Abs) - Modifier byte
    0x95, 0x01,        //   Report Count (1)
    0x75, 0x08,        //   Report Size (8)
    0x81, 0x01,        //   Input (Const, Array, Abs) - Reserved byte
    0x95, 0x06,        //   Report Count (6)
    0x75, 0x08,        //   Report Size (8)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0xE7,        //   Logical Maximum (231)
    0x05, 0x07,        //   Usage Page (Keyboard/Keypad)
    0x19, 0x00,        //   Usage Minimum (0)
    0x29, 0xE7,        //   Usage Maximum (231)
    0x81, 0x00,        //   Input (Data, Array, Abs) - 6KRO keys
    0xC0               // End Collection (Application)
};

#ifdef __cplusplus
}
#endif
