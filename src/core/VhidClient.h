#pragma once
#include "../common/vhid_protocol.h"

class VhidClient {
public:
    VhidClient() = default;
    ~VhidClient();

    VhidClient(const VhidClient&) = delete;
    VhidClient& operator=(const VhidClient&) = delete;

    bool Open();
    void Close();
    bool IsOpen() const { return handle_ != INVALID_HANDLE_VALUE; }

    bool GetStatus(SKYPRO_VHID_STATUS& outStatus);
    bool SubmitAbsMouse(const SKYPRO_HID_ABS_MOUSE_REPORT& report);
    bool SubmitRelMouse(const SKYPRO_HID_REL_MOUSE_REPORT& report);
    bool SubmitKeyboard(const SKYPRO_HID_KBD_REPORT& report);
    bool ResetAll();

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};
