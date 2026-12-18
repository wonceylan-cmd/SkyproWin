// main.cpp — SkyproWin.Core headless console/service runner

#include "ControlPipeServer.h"
#include "HidRelay.h"
#include "HookManager.h"
#include "VhidClient.h"
#include "../mirror/DwmMirror.h"
#include <atomic>
#include <cstdio>

static std::atomic<bool> gKeepRunning{true};

static BOOL WINAPI ConsoleCtrlHandler(DWORD ctrlType) {
    if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_BREAK_EVENT || ctrlType == CTRL_CLOSE_EVENT) {
        gKeepRunning.store(false, std::memory_order_release);
        return TRUE;
    }
    return FALSE;
}

static bool IsProcessElevated() {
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

int wmain(int argc, wchar_t* argv[]) {
    (void)argc; (void)argv;
    SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

    const bool elevated = IsProcessElevated();
    wprintf(L"[SkyproWinCore] Prerequisite 1 - Elevated (UIPI bypass): %ls\n",
            elevated ? L"OK" : L"MISSING (run as Administrator)");

    VhidClient vhid;
    bool vhidOk = false;
    SKYPRO_VHID_STATUS st{};
    if (vhid.Open() && vhid.GetStatus(st) && st.vhfReady == 1) {
        vhidOk = true;
    }
    wprintf(L"[SkyproWinCore] Prerequisite 2 - Kernel VHID Driver (\\\\.\\SkyproVHID): %ls\n",
            vhidOk ? L"OK" : L"MISSING (run scripts\\install_vhid.ps1 as Administrator)");

    HidRelay relay(vhid);
    relay.Start();

    HookManager hooks(relay);
    bool hooksOk = hooks.Start();
    wprintf(L"[SkyproWinCore] Prerequisite 3 - Low-Level Input Hooks: %ls\n",
            hooksOk ? L"OK" : L"FAILED");

    DwmMirrorManager mirror;
    wprintf(L"[SkyproWinCore] Experimental Mirror Support (DwmGetDxSharedSurface): %ls\n",
            mirror.IsSupported() ? L"AVAILABLE" : L"UNAVAILABLE");

    ControlPipeServer pipe(vhid, relay, hooks, mirror, elevated);
    pipe.Start();
    wprintf(L"[SkyproWinCore] Control Pipe active: %ls\n", pipe.PipePath().c_str());

    if (elevated && vhidOk && hooksOk) {
        hooks.SetProtectionEnabled(true);
        wprintf(L"[SkyproWinCore] ALL PREREQUISITES READY -> Kernel Virtual HID protection ENABLED.\n");
    } else {
        wprintf(L"[SkyproWinCore] Protection LOCKED until all prerequisites are satisfied.\n");
    }
    wprintf(L"[SkyproWinCore] Press Ctrl+C to exit safely.\n");

    while (gKeepRunning.load(std::memory_order_acquire)) {
        Sleep(250);
    }

    wprintf(L"[SkyproWinCore] Shutting down...\n");
    mirror.SetEnabled(false);
    hooks.SetProtectionEnabled(false);
    pipe.Stop();
    hooks.Stop();
    relay.Stop();
    vhid.Close();
    return 0;
}
