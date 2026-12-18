#pragma once
#include "HidRelay.h"
#include <atomic>
#include <thread>

class HookManager {
public:
    explicit HookManager(HidRelay& relay);
    ~HookManager();

    bool Start();
    void Stop();

    void SetProtectionEnabled(bool enabled) {
        protectionEnabled_.store(enabled, std::memory_order_release);
    }
    bool IsProtectionEnabled() const {
        return protectionEnabled_.load(std::memory_order_acquire);
    }
    bool AreHooksInstalled() const {
        return hooksInstalled_.load(std::memory_order_acquire);
    }

    uint64_t PhysicalEventsPassed() const { return physicalPassed_.load(std::memory_order_relaxed); }
    uint64_t SyntheticEventsSwallowed() const { return syntheticSwallowed_.load(std::memory_order_relaxed); }

private:
    void HookThreadProc();
    static LRESULT CALLBACK MouseProc(int nCode, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK KeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);

    HidRelay& relay_;
    std::atomic<bool> running_{false};
    std::atomic<bool> protectionEnabled_{false};
    std::atomic<bool> hooksInstalled_{false};
    std::atomic<DWORD> hookThreadId_{0};
    HANDLE readyEvent_ = nullptr;
    std::thread thread_;

    HHOOK mouseHook_ = nullptr;
    HHOOK kbdHook_ = nullptr;

    std::atomic<uint64_t> physicalPassed_{0};
    std::atomic<uint64_t> syntheticSwallowed_{0};

    static HookManager* sInstance_;
};
