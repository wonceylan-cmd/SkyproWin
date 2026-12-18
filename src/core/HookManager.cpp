#include "HookManager.h"
#include <cstring>

HookManager* HookManager::sInstance_ = nullptr;

HookManager::HookManager(HidRelay& relay) : relay_(relay) {}

HookManager::~HookManager() {
    Stop();
}

bool HookManager::Start() {
    if (running_.exchange(true)) {
        return hooksInstalled_.load(std::memory_order_acquire);
    }
    sInstance_ = this;
    readyEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread_ = std::thread(&HookManager::HookThreadProc, this);

    if (readyEvent_) {
        WaitForSingleObject(readyEvent_, 3000);
        CloseHandle(readyEvent_);
        readyEvent_ = nullptr;
    }
    return hooksInstalled_.load(std::memory_order_acquire);
}

void HookManager::Stop() {
    if (!running_.exchange(false)) {
        return;
    }
    DWORD tid = hookThreadId_.load(std::memory_order_acquire);
    if (tid != 0) {
        PostThreadMessageW(tid, WM_QUIT, 0, 0);
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    hooksInstalled_.store(false, std::memory_order_release);
    if (sInstance_ == this) {
        sInstance_ = nullptr;
    }
}

void HookManager::HookThreadProc() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    hookThreadId_.store(GetCurrentThreadId(), std::memory_order_release);

    // Ensure Per-Monitor DPI v2 so MSLLHOOKSTRUCT.pt uses true physical screen coordinates
    using SetDpiCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        auto fn = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (fn) {
            fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        }
    }

    HINSTANCE mod = GetModuleHandleW(nullptr);
    mouseHook_ = SetWindowsHookExW(WH_MOUSE_LL, &HookManager::MouseProc, mod, 0);
    kbdHook_   = SetWindowsHookExW(WH_KEYBOARD_LL, &HookManager::KeyboardProc, mod, 0);

    hooksInstalled_.store(mouseHook_ != nullptr && kbdHook_ != nullptr, std::memory_order_release);
    if (readyEvent_) {
        SetEvent(readyEvent_);
    }

    if (hooksInstalled_.load(std::memory_order_acquire)) {
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (mouseHook_) { UnhookWindowsHookEx(mouseHook_); mouseHook_ = nullptr; }
    if (kbdHook_)   { UnhookWindowsHookEx(kbdHook_);   kbdHook_   = nullptr; }
}

LRESULT CALLBACK HookManager::MouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
    HookManager* self = sInstance_;
    if (nCode < 0 || !self || !lParam) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
    const bool isInjected = (ms->flags & LLMHF_INJECTED) != 0;

    if (!isInjected) {
        // Real hardware (including VHF kernel-originated reports!) — fast path pass-through
        self->physicalPassed_.fetch_add(1, std::memory_order_relaxed);

        // Instant human takeover on real button click when protection is active
        if (self->protectionEnabled_.load(std::memory_order_relaxed)) {
            if (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN || wParam == WM_MBUTTONDOWN) {
                self->relay_.TriggerPhysicalTakeover();
            }
        }
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    // Software-injected event (e.g. SendInput / mouse_event)
    if (!self->protectionEnabled_.load(std::memory_order_acquire)) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    RelayItem item{};
    item.pt = ms->pt;

    switch (wParam) {
    case WM_MOUSEMOVE:
        item.kind = RelayEventKind::MouseMoveAbs;
        break;
    case WM_LBUTTONDOWN:
        item.kind = RelayEventKind::MouseButton; item.buttonMask = 0x01; item.pressed = true;
        break;
    case WM_LBUTTONUP:
        item.kind = RelayEventKind::MouseButton; item.buttonMask = 0x01; item.pressed = false;
        break;
    case WM_RBUTTONDOWN:
        item.kind = RelayEventKind::MouseButton; item.buttonMask = 0x02; item.pressed = true;
        break;
    case WM_RBUTTONUP:
        item.kind = RelayEventKind::MouseButton; item.buttonMask = 0x02; item.pressed = false;
        break;
    case WM_MBUTTONDOWN:
        item.kind = RelayEventKind::MouseButton; item.buttonMask = 0x04; item.pressed = true;
        break;
    case WM_MBUTTONUP:
        item.kind = RelayEventKind::MouseButton; item.buttonMask = 0x04; item.pressed = false;
        break;
    case WM_XBUTTONDOWN:
        item.kind = RelayEventKind::MouseButton;
        item.buttonMask = (HIWORD(ms->mouseData) == XBUTTON1) ? 0x08 : 0x10;
        item.pressed = true;
        break;
    case WM_XBUTTONUP:
        item.kind = RelayEventKind::MouseButton;
        item.buttonMask = (HIWORD(ms->mouseData) == XBUTTON1) ? 0x08 : 0x10;
        item.pressed = false;
        break;
    case WM_MOUSEWHEEL:
        item.kind = RelayEventKind::MouseWheel;
        item.wheelDelta = SkyproClampWheelSteps(static_cast<short>(HIWORD(ms->mouseData)));
        break;
    case WM_MOUSEHWHEEL:
        item.kind = RelayEventKind::MouseHWheel;
        item.wheelDelta = SkyproClampWheelSteps(static_cast<short>(HIWORD(ms->mouseData)));
        break;
    default:
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    self->syntheticSwallowed_.fetch_add(1, std::memory_order_relaxed);
    self->relay_.Enqueue(item);
    return 1; // Swallow software-injected event; kernel VHF re-emits it cleanly
}

LRESULT CALLBACK HookManager::KeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    HookManager* self = sInstance_;
    if (nCode < 0 || !self || !lParam) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
    const bool isInjected = (kb->flags & LLKHF_INJECTED) != 0;
    const bool isKeyDown  = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);

    if (!isInjected) {
        self->physicalPassed_.fetch_add(1, std::memory_order_relaxed);
        if (self->protectionEnabled_.load(std::memory_order_relaxed) && isKeyDown && kb->vkCode == VK_ESCAPE) {
            self->relay_.TriggerPhysicalTakeover();
        }
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    if (!self->protectionEnabled_.load(std::memory_order_acquire)) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    // Pass through multi-byte Unicode / IME packet injection untouched
    if (kb->vkCode == VK_PACKET) {
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    RelayItem item{};
    item.kind     = RelayEventKind::KeyEvent;
    item.vkCode   = kb->vkCode;
    item.scanCode = kb->scanCode;
    item.extended = (kb->flags & LLKHF_EXTENDED) != 0;
    item.pressed  = isKeyDown;

    self->syntheticSwallowed_.fetch_add(1, std::memory_order_relaxed);
    self->relay_.Enqueue(item);
    return 1;
}
