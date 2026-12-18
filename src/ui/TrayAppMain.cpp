// TrayAppMain.cpp — SkyproWinApp System Tray & 3-Gate Control Panel

#include "../core/ControlPipeServer.h"
#include "../core/HidRelay.h"
#include "../core/HookManager.h"
#include "../core/VhidClient.h"
#include "../mirror/DwmMirror.h"

#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <memory>
#include <string>

#pragma comment(lib, "shell32.lib")

static constexpr UINT WM_TRAYICON       = WM_APP + 100;
static constexpr UINT_PTR TIMER_REFRESH = 10;

static constexpr int IDC_CHK_VHID       = 201;
static constexpr int IDC_CHK_MIRROR     = 202;
static constexpr int IDC_BTN_INSTALL    = 203;
static constexpr int IDC_BTN_UNINSTALL  = 204;
static constexpr int IDC_BTN_TESTER     = 205;
static constexpr int IDC_BTN_EXIT       = 206;
static constexpr int IDC_TXT_GATE       = 207;

static constexpr int IDM_TRAY_SHOW      = 301;
static constexpr int IDM_TRAY_TESTER    = 302;
static constexpr int IDM_TRAY_EXIT      = 303;

struct AppRuntime {
    bool              elevated = false;
    VhidClient        vhid;
    std::unique_ptr<HidRelay>         relay;
    std::unique_ptr<HookManager>      hooks;
    DwmMirrorManager  mirror;
    std::unique_ptr<ControlPipeServer> pipe;

    HWND              hwnd = nullptr;
    HWND              chkVhid = nullptr;
    HWND              chkMirror = nullptr;
    HWND              txtGate = nullptr;
    NOTIFYICONDATAW   nid{};
    bool              vhidReady = false;
};

static AppRuntime* gApp = nullptr;

static bool CheckElevated() {
    BOOL elevated = FALSE;
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION te{};
        DWORD sz = sizeof(te);
        if (GetTokenInformation(token, TokenElevation, &te, sz, &sz)) {
            elevated = te.TokenIsElevated;
        }
        CloseHandle(token);
    }
    return elevated != FALSE;
}

static std::wstring GetExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path);
    auto pos = s.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : s.substr(0, pos);
}

static void LaunchSiblingTester() {
    std::wstring testerPath = GetExeDir() + L"\\SkyproWinTester.exe";
    ShellExecuteW(nullptr, L"open", testerPath.c_str(), nullptr, GetExeDir().c_str(), SW_SHOWNORMAL);
}

static void RunPowerShellScript(const std::wstring& relPath, const std::wstring& extraArgs) {
    std::wstring base = GetExeDir();
    std::wstring script = base + L"\\" + relPath;
    if (GetFileAttributesW(script.c_str()) == INVALID_FILE_ATTRIBUTES) {
        // Fallback to parent directory during dev runs (build\Release -> scripts\)
        script = base + L"\\..\\..\\" + relPath;
    }
    std::wstring args = L"-NoProfile -ExecutionPolicy Bypass -File \"" + script + L"\" " + extraArgs;
    ShellExecuteW(nullptr, L"runas", L"powershell.exe", args.c_str(), base.c_str(), SW_SHOWNORMAL);
}

static void RefreshRuntimeAndUi() {
    if (!gApp) return;

    if (!gApp->vhid.IsOpen()) {
        gApp->vhid.Open();
    }
    SKYPRO_VHID_STATUS st{};
    gApp->vhidReady = gApp->vhid.IsOpen() && gApp->vhid.GetStatus(st) && st.vhfReady == 1;

    const bool hooksOk = gApp->hooks && gApp->hooks->AreHooksInstalled();
    const bool allReady = gApp->elevated && gApp->vhidReady && hooksOk;

    if (!allReady) {
        if (gApp->hooks && gApp->hooks->IsProtectionEnabled()) {
            gApp->hooks->SetProtectionEnabled(false);
        }
        if (gApp->mirror.IsEnabled()) {
            gApp->mirror.SetEnabled(false);
        }
    }

    EnableWindow(gApp->chkVhid, allReady ? TRUE : FALSE);
    EnableWindow(gApp->chkMirror, (allReady && gApp->mirror.IsSupported()) ? TRUE : FALSE);

    SendMessageW(gApp->chkVhid, BM_SETCHECK,
                 (gApp->hooks && gApp->hooks->IsProtectionEnabled()) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(gApp->chkMirror, BM_SETCHECK,
                 gApp->mirror.IsEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);

    wchar_t buf[1024]{};
    swprintf_s(
        buf,
        L"3-Prerequisite Gate:\r\n"
        L"  [1] Admin / UIPI Bypass : %ls\r\n"
        L"  [2] Kernel VHID Driver  : %ls\r\n"
        L"  [3] Real-Time LL Hooks  : %ls\r\n\r\n"
        L"Stats:\r\n"
        L"  VHID Reports Sent : %llu  (Failed: %llu)\r\n"
        L"  Swallowed Synth   : %llu  | Physical Pass: %llu\r\n"
        L"  Active Mirrors    : %llu  (%ls)\r\n"
        L"  Pipe: %ls",
        gApp->elevated ? L"READY" : L"MISSING (Run as Admin)",
        gApp->vhidReady ? L"READY" : L"NOT INSTALLED",
        hooksOk ? L"READY" : L"FAILED",
        st.reportsSent, st.reportsFailed,
        gApp->hooks ? gApp->hooks->SyntheticEventsSwallowed() : 0ULL,
        gApp->hooks ? gApp->hooks->PhysicalEventsPassed() : 0ULL,
        gApp->mirror.ActiveMirrorCount(),
        gApp->mirror.IsSupported() ? L"Supported" : L"Unsupported",
        gApp->pipe ? gApp->pipe->PipePath().c_str() : L"(none)"
    );
    SetWindowTextW(gApp->txtGate, buf);
}

static LRESULT CALLBACK TrayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        gApp->chkVhid = CreateWindowW(
            L"BUTTON", L"Enable Kernel Virtual HID Input Protection",
            WS_VISIBLE | WS_CHILD | BS_AUTOCHECKBOX,
            16, 14, 420, 24, hwnd, reinterpret_cast<HMENU>(IDC_CHK_VHID), nullptr, nullptr);
        gApp->chkMirror = CreateWindowW(
            L"BUTTON", L"Enable Experimental WDA Mirror (DwmGetDxSharedSurface)",
            WS_VISIBLE | WS_CHILD | BS_AUTOCHECKBOX,
            16, 44, 440, 24, hwnd, reinterpret_cast<HMENU>(IDC_CHK_MIRROR), nullptr, nullptr);

        gApp->txtGate = CreateWindowW(
            L"EDIT", L"",
            WS_VISIBLE | WS_CHILD | WS_BORDER | ES_MULTILINE | ES_READONLY,
            16, 78, 468, 178, hwnd, reinterpret_cast<HMENU>(IDC_TXT_GATE), nullptr, nullptr);

        CreateWindowW(L"BUTTON", L"Install VHID Driver",
                      WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
                      16, 268, 142, 30, hwnd, reinterpret_cast<HMENU>(IDC_BTN_INSTALL), nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"Uninstall Driver",
                      WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
                      168, 268, 128, 30, hwnd, reinterpret_cast<HMENU>(IDC_BTN_UNINSTALL), nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"Open Tester",
                      WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
                      306, 268, 100, 30, hwnd, reinterpret_cast<HMENU>(IDC_BTN_TESTER), nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"Exit",
                      WS_VISIBLE | WS_CHILD | BS_PUSHBUTTON,
                      416, 268, 68, 30, hwnd, reinterpret_cast<HMENU>(IDC_BTN_EXIT), nullptr, nullptr);

        SetTimer(hwnd, TIMER_REFRESH, 1000, nullptr);
        RefreshRuntimeAndUi();
        return 0;
    }

    case WM_TIMER:
        if (wParam == TIMER_REFRESH) {
            RefreshRuntimeAndUi();
        }
        return 0;

    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        if (id == IDC_CHK_VHID) {
            bool checked = (SendMessageW(gApp->chkVhid, BM_GETCHECK, 0, 0) == BST_CHECKED);
            if (gApp->hooks) {
                gApp->hooks->SetProtectionEnabled(checked);
                if (!checked && gApp->relay) {
                    gApp->relay->TriggerPhysicalTakeover();
                }
            }
            RefreshRuntimeAndUi();
        } else if (id == IDC_CHK_MIRROR) {
            bool checked = (SendMessageW(gApp->chkMirror, BM_GETCHECK, 0, 0) == BST_CHECKED);
            gApp->mirror.SetEnabled(checked);
            RefreshRuntimeAndUi();
        } else if (id == IDC_BTN_INSTALL) {
            std::wstring driverDir = GetExeDir() + L"\\driver";
            RunPowerShellScript(L"scripts\\install_vhid.ps1", L"-DriverDir \"" + driverDir + L"\"");
        } else if (id == IDC_BTN_UNINSTALL) {
            RunPowerShellScript(L"scripts\\uninstall_vhid.ps1", L"");
        } else if (id == IDC_BTN_TESTER || id == IDM_TRAY_TESTER) {
            LaunchSiblingTester();
        } else if (id == IDM_TRAY_SHOW) {
            ShowWindow(hwnd, SW_SHOW);
            SetForegroundWindow(hwnd);
        } else if (id == IDC_BTN_EXIT || id == IDM_TRAY_EXIT) {
            DestroyWindow(hwnd);
        }
        return 0;
    }

    case WM_CLOSE:
        // Minimize to system tray instead of exiting unexpectedly
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_TRAYICON:
        if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
            ShowWindow(hwnd, IsWindowVisible(hwnd) ? SW_HIDE : SW_SHOW);
            if (IsWindowVisible(hwnd)) SetForegroundWindow(hwnd);
        } else if (lParam == WM_RBUTTONUP) {
            POINT pt{};
            GetCursorPos(&pt);
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, IDM_TRAY_SHOW, L"Show SkyproWin Panel");
            AppendMenuW(menu, MF_STRING, IDM_TRAY_TESTER, L"Open Diagnostic Tester");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, IDM_TRAY_EXIT, L"Exit SkyproWin");
            SetForegroundWindow(hwnd);
            TrackPopupMenu(menu, TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd, nullptr);
            DestroyMenu(menu);
        }
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_REFRESH);
        Shell_NotifyIconW(NIM_DELETE, &gApp->nid);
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

    AppRuntime app;
    gApp = &app;
    app.elevated = CheckElevated();
    app.vhid.Open();

    app.relay = std::make_unique<HidRelay>(app.vhid);
    app.relay->Start();

    app.hooks = std::make_unique<HookManager>(*app.relay);
    app.hooks->Start();

    app.pipe = std::make_unique<ControlPipeServer>(
        app.vhid, *app.relay, *app.hooks, app.mirror, app.elevated);
    app.pipe->Start();

    WNDCLASSW wc{};
    wc.lpfnWndProc   = TrayWndProc;
    wc.hInstance     = hInst;
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon         = LoadIconW(nullptr, IDI_SHIELD);
    wc.lpszClassName = L"SkyproWinTrayClass";
    RegisterClassW(&wc);

    app.hwnd = CreateWindowW(
        wc.lpszClassName,
        L"SkyproWin - Kernel Virtual HID Control Panel",
        WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 516, 352,
        nullptr, nullptr, hInst, nullptr
    );

    app.nid.cbSize = sizeof(NOTIFYICONDATAW);
    app.nid.hWnd   = app.hwnd;
    app.nid.uID    = 1;
    app.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    app.nid.uCallbackMessage = WM_TRAYICON;
    app.nid.hIcon  = LoadIconW(nullptr, IDI_SHIELD);
    wcscpy_s(app.nid.szTip, L"SkyproWin (Kernel Virtual HID)");
    Shell_NotifyIconW(NIM_ADD, &app.nid);

    ShowWindow(app.hwnd, nCmdShow);
    UpdateWindow(app.hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    app.mirror.SetEnabled(false);
    app.hooks->SetProtectionEnabled(false);
    app.pipe->Stop();
    app.hooks->Stop();
    app.relay->Stop();
    app.vhid.Close();
    gApp = nullptr;
    return 0;
}
