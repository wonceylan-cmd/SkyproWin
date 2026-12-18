// TesterMain.cpp — Built-in Windows Diagnostic & Comparison Panel (SkyproWinTester)
// Captures real-time LLMHF_INJECTED / LLKHF_INJECTED, ExtraInfo, and WM_INPUT (Raw Input) Device VID/PID.

#include <windows.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

static constexpr int IDC_BTN_SIM_CLICK   = 101;
static constexpr int IDC_CHK_WDA_PROTECT = 102;
static constexpr int IDC_LBL_STATUS      = 103;
static constexpr int IDC_TARGET_BOX      = 104;
static constexpr UINT_PTR TIMER_SIM_CLICK = 1;

struct DiagnosticState {
    bool     lastMouseInjected = false;
    ULONG_PTR lastMouseExtra   = 0;
    POINT    lastMousePt{};
    wchar_t  lastRawMouseDevice[260] = L"(waiting for WM_INPUT...)";

    bool     lastKbdInjected   = false;
    DWORD    lastKbdVk         = 0;
    wchar_t  lastRawKbdDevice[260] = L"(waiting for WM_INPUT...)";

    uint64_t targetClicks      = 0;
    bool     wdaEnabled        = false;
};

static DiagnosticState gDiag;
static HWND gMainWnd   = nullptr;
static HWND gStatusLbl = nullptr;
static HWND gTargetBox = nullptr;
static HHOOK gObsMouse = nullptr;
static HHOOK gObsKbd   = nullptr;

static void RefreshStatusText() {
    if (!gStatusLbl) return;
    wchar_t buf[2048]{};
    swprintf_s(
        buf,
        L"=== Real-Time Input Origin Diagnostics ===\r\n"
        L"Last Mouse LLHook : %ls  (pt=%ld,%ld  extra=0x%llx)\r\n"
        L"Last Raw Mouse Dev: %ls\r\n\r\n"
        L"Last Kbd LLHook   : %ls  (vk=0x%02lX)\r\n"
        L"Last Raw Kbd Dev  : %ls\r\n\r\n"
        L"Target Box Clicks : %llu\r\n"
        L"Window Protection : %ls",
        gDiag.lastMouseInjected ? L"DETECTED SOFTWARE INJECTED (LLMHF_INJECTED=1)" : L"CLEAN HARDWARE / VHID (INJECTED=0)",
        gDiag.lastMousePt.x, gDiag.lastMousePt.y,
        static_cast<unsigned long long>(gDiag.lastMouseExtra),
        gDiag.lastRawMouseDevice,
        gDiag.lastKbdInjected ? L"DETECTED SOFTWARE INJECTED (LLKHF_INJECTED=1)" : L"CLEAN HARDWARE / VHID (INJECTED=0)",
        gDiag.lastKbdVk,
        gDiag.lastRawKbdDevice,
        static_cast<unsigned long long>(gDiag.targetClicks),
        gDiag.wdaEnabled ? L"WDA_EXCLUDEFROMCAPTURE ON" : L"OFF (WDA_NONE)"
    );
    SetWindowTextW(gStatusLbl, buf);
}

static LRESULT CALLBACK ObserverMouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode >= 0 && lParam && (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN)) {
        const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
        gDiag.lastMouseInjected = (ms->flags & LLMHF_INJECTED) != 0;
        gDiag.lastMouseExtra    = ms->dwExtraInfo;
        gDiag.lastMousePt       = ms->pt;
        if (gMainWnd) PostMessageW(gMainWnd, WM_APP + 1, 0, 0);
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

static LRESULT CALLBACK ObserverKbdProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode >= 0 && lParam && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        gDiag.lastKbdInjected = (kb->flags & LLKHF_INJECTED) != 0;
        gDiag.lastKbdVk       = kb->vkCode;
        if (gMainWnd) PostMessageW(gMainWnd, WM_APP + 1, 0, 0);
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

static void HandleRawInput(LPARAM lParam) {
    UINT size = 0;
    GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
    if (size == 0 || size > 4096) return;

    BYTE buffer[4096]{};
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buffer, &size, sizeof(RAWINPUTHEADER)) != size) {
        return;
    }

    const auto* raw = reinterpret_cast<const RAWINPUT*>(buffer);
    wchar_t devName[260] = L"(Synthetic / Null Device Handle)";
    if (raw->header.hDevice != nullptr) {
        UINT nameLen = 260;
        if (GetRawInputDeviceInfoW(raw->header.hDevice, RIDI_DEVICENAME, devName, &nameLen) == static_cast<UINT>(-1)) {
            wcscpy_s(devName, L"(Device Name Unavailable)");
        }
    }

    if (raw->header.dwType == RIM_TYPEMOUSE) {
        if (raw->data.mouse.usButtonFlags != 0) {
            wcsncpy_s(gDiag.lastRawMouseDevice, devName, _TRUNCATE);
            RefreshStatusText();
        }
    } else if (raw->header.dwType == RIM_TYPEKEYBOARD) {
        if ((raw->data.keyboard.Flags & RI_KEY_BREAK) == 0) {
            wcsncpy_s(gDiag.lastRawKbdDevice, devName, _TRUNCATE);
            RefreshStatusText();
        }
    }
}

static void TriggerSyntheticClickOnTarget() {
    if (!gTargetBox) return;
    RECT rc{};
    GetWindowRect(gTargetBox, &rc);
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;

    const int vLeft   = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vTop    = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vWidth  = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    LONG absX = static_cast<LONG>((double)(cx - vLeft) * 65535.0 / (vWidth > 1 ? vWidth - 1 : 1));
    LONG absY = static_cast<LONG>((double)(cy - vTop)  * 65535.0 / (vHeight > 1 ? vHeight - 1 : 1));

    INPUT inputs[3]{};
    inputs[0].type = INPUT_MOUSE;
    inputs[0].mi.dx = absX;
    inputs[0].mi.dy = absY;
    inputs[0].mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    inputs[1].type = INPUT_MOUSE;
    inputs[1].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    inputs[1].mi.dwExtraInfo = 0x534B59;
    inputs[2].type = INPUT_MOUSE;
    inputs[2].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    inputs[2].mi.dwExtraInfo = 0x534B59;
    SendInput(3, inputs, sizeof(INPUT));
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        CreateWindowW(L"BUTTON", L"Simulate SendInput Click (500ms)",
                      WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
                      16, 14, 260, 32, hwnd, reinterpret_cast<HMENU>(IDC_BTN_SIM_CLICK), nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"Enable WDA_EXCLUDEFROMCAPTURE",
                      WS_VISIBLE | WS_CHILD | BS_AUTOCHECKBOX,
                      292, 18, 280, 24, hwnd, reinterpret_cast<HMENU>(IDC_CHK_WDA_PROTECT), nullptr, nullptr);
        gTargetBox = CreateWindowW(L"BUTTON", L"TARGET CLICK BOX (Click here manually or via SendInput)",
                                   WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
                                   16, 56, 620, 48, hwnd, reinterpret_cast<HMENU>(IDC_TARGET_BOX), nullptr, nullptr);
        gStatusLbl = CreateWindowW(L"EDIT", L"",
                                   WS_VISIBLE | WS_CHILD | WS_BORDER | ES_MULTILINE | ES_READONLY,
                                   16, 116, 620, 220, hwnd, reinterpret_cast<HMENU>(IDC_LBL_STATUS), nullptr, nullptr);

        RAWINPUTDEVICE rids[2]{};
        rids[0].usUsagePage = 0x01;
        rids[0].usUsage     = 0x02; // Mouse
        rids[0].dwFlags     = RIDEV_INPUTSINK;
        rids[0].hwndTarget  = hwnd;

        rids[1].usUsagePage = 0x01;
        rids[1].usUsage     = 0x06; // Keyboard
        rids[1].dwFlags     = RIDEV_INPUTSINK;
        rids[1].hwndTarget  = hwnd;
        RegisterRawInputDevices(rids, 2, sizeof(RAWINPUTDEVICE));

        RefreshStatusText();
        return 0;
    }

    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        if (id == IDC_BTN_SIM_CLICK) {
            SetTimer(hwnd, TIMER_SIM_CLICK, 500, nullptr);
        } else if (id == IDC_CHK_WDA_PROTECT) {
            LRESULT checked = SendDlgItemMessageW(hwnd, IDC_CHK_WDA_PROTECT, BM_GETCHECK, 0, 0);
            gDiag.wdaEnabled = (checked == BST_CHECKED);
            SetWindowDisplayAffinity(hwnd, gDiag.wdaEnabled ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
            RefreshStatusText();
        } else if (id == IDC_TARGET_BOX) {
            gDiag.targetClicks++;
            RefreshStatusText();
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == TIMER_SIM_CLICK) {
            KillTimer(hwnd, TIMER_SIM_CLICK);
            TriggerSyntheticClickOnTarget();
        }
        return 0;

    case WM_INPUT:
        HandleRawInput(lParam);
        return 0;

    case WM_APP + 1:
        RefreshStatusText();
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    using SetDpiCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
        if (auto fn = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(u32, "SetProcessDpiAwarenessContext"))) {
            fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        }
    }

    gObsMouse = SetWindowsHookExW(WH_MOUSE_LL, ObserverMouseProc, hInst, 0);
    gObsKbd   = SetWindowsHookExW(WH_KEYBOARD_LL, ObserverKbdProc, hInst, 0);

    WNDCLASSW wc{};
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"SkyproWinTesterClass";
    RegisterClassW(&wc);

    gMainWnd = CreateWindowW(
        wc.lpszClassName,
        L"SkyproWin Diagnostic Tester (LLHook INJECTED + Raw Input + WDA)",
        WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 668, 392,
        nullptr, nullptr, hInst, nullptr
    );
    ShowWindow(gMainWnd, nCmdShow);
    UpdateWindow(gMainWnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (gObsMouse) UnhookWindowsHookEx(gObsMouse);
    if (gObsKbd)   UnhookWindowsHookEx(gObsKbd);
    return 0;
}
