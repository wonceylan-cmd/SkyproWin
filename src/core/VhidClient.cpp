#include "VhidClient.h"

VhidClient::~VhidClient() {
    Close();
}

bool VhidClient::Open() {
    if (handle_ != INVALID_HANDLE_VALUE) {
        return true;
    }
    handle_ = CreateFileW(
        SKYPRO_VHID_WIN32_PATH,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    return handle_ != INVALID_HANDLE_VALUE;
}

void VhidClient::Close() {
    if (handle_ != INVALID_HANDLE_VALUE) {
        ResetAll();
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
    }
}

bool VhidClient::GetStatus(SKYPRO_VHID_STATUS& outStatus) {
    if (handle_ == INVALID_HANDLE_VALUE) return false;
    DWORD bytes = 0;
    return DeviceIoControl(
        handle_,
        IOCTL_SKYPRO_VHID_GET_STATUS,
        nullptr, 0,
        &outStatus, sizeof(outStatus),
        &bytes, nullptr
    ) != FALSE && bytes >= sizeof(outStatus);
}

bool VhidClient::SubmitAbsMouse(const SKYPRO_HID_ABS_MOUSE_REPORT& report) {
    if (handle_ == INVALID_HANDLE_VALUE) return false;
    DWORD bytes = 0;
    SKYPRO_HID_ABS_MOUSE_REPORT copy = report;
    copy.reportId = SKYPRO_REPORT_ID_ABS_MOUSE;
    return DeviceIoControl(
        handle_,
        IOCTL_SKYPRO_VHID_SUBMIT_ABS_MOUSE,
        &copy, sizeof(copy),
        nullptr, 0,
        &bytes, nullptr
    ) != FALSE;
}

bool VhidClient::SubmitRelMouse(const SKYPRO_HID_REL_MOUSE_REPORT& report) {
    if (handle_ == INVALID_HANDLE_VALUE) return false;
    DWORD bytes = 0;
    SKYPRO_HID_REL_MOUSE_REPORT copy = report;
    copy.reportId = SKYPRO_REPORT_ID_REL_MOUSE;
    return DeviceIoControl(
        handle_,
        IOCTL_SKYPRO_VHID_SUBMIT_REL_MOUSE,
        &copy, sizeof(copy),
        nullptr, 0,
        &bytes, nullptr
    ) != FALSE;
}

bool VhidClient::SubmitKeyboard(const SKYPRO_HID_KBD_REPORT& report) {
    if (handle_ == INVALID_HANDLE_VALUE) return false;
    DWORD bytes = 0;
    SKYPRO_HID_KBD_REPORT copy = report;
    copy.reportId = SKYPRO_REPORT_ID_KEYBOARD;
    copy.reserved = 0;
    return DeviceIoControl(
        handle_,
        IOCTL_SKYPRO_VHID_SUBMIT_KEYBOARD,
        &copy, sizeof(copy),
        nullptr, 0,
        &bytes, nullptr
    ) != FALSE;
}

bool VhidClient::ResetAll() {
    if (handle_ == INVALID_HANDLE_VALUE) return false;
    DWORD bytes = 0;
    return DeviceIoControl(
        handle_,
        IOCTL_SKYPRO_VHID_RESET_ALL,
        nullptr, 0,
        nullptr, 0,
        &bytes, nullptr
    ) != FALSE;
}
