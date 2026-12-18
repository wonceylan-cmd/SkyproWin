#pragma once
/**
 * vhid_protocol.h
 * Shared IOCTL contract between SkyproWin.Core (user-mode service) and SkyproWin.VHID (UMDF2 driver).
 */

#include "hid_descriptors.h"
#include <windows.h>
#include <winioctl.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SKYPRO_VHID_DEVICE_NAME   L"SkyproVHID"
#define SKYPRO_VHID_WIN32_PATH    L"\\\\.\\SkyproVHID"
#define SKYPRO_VHID_NT_PATH       L"\\DosDevices\\Global\\SkyproVHID"

#define SKYPRO_VHID_PROTO_VERSION 1

// Realistic default hardware identity (e.g. generic USB HID Mouse/Keyboard profile; configurable at build/INF)
#define SKYPRO_DEFAULT_VENDOR_ID  0x046D
#define SKYPRO_DEFAULT_PRODUCT_ID 0xC077
#define SKYPRO_DEFAULT_VERSION    0x0100

#define SKYPRO_CTL_WRITE(code) \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x810 + (code), METHOD_BUFFERED, FILE_WRITE_DATA)

#define SKYPRO_CTL_READ(code) \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x810 + (code), METHOD_BUFFERED, FILE_ANY_ACCESS)

#define IOCTL_SKYPRO_VHID_GET_STATUS       SKYPRO_CTL_READ(0)
#define IOCTL_SKYPRO_VHID_SUBMIT_ABS_MOUSE SKYPRO_CTL_WRITE(1)
#define IOCTL_SKYPRO_VHID_SUBMIT_REL_MOUSE SKYPRO_CTL_WRITE(2)
#define IOCTL_SKYPRO_VHID_SUBMIT_KEYBOARD  SKYPRO_CTL_WRITE(3)
#define IOCTL_SKYPRO_VHID_RESET_ALL        SKYPRO_CTL_WRITE(4)

typedef struct _SKYPRO_VHID_STATUS {
    uint32_t protoVersion;
    uint32_t vhfReady;          // 1 when VhfCreate succeeded and reports can be submitted
    uint64_t reportsSent;
    uint64_t reportsFailed;
    uint8_t  activeButtons;
    uint8_t  activeModifiers;
    uint8_t  activeKeys[6];
} SKYPRO_VHID_STATUS;

#ifdef __cplusplus
}
#endif
