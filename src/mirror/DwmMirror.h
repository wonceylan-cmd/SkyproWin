#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

struct SkyproWindowInfo {
    uint64_t hwnd = 0;
    DWORD    pid = 0;
    DWORD    affinity = 0;
    RECT     rect{};
    bool     visible = false;
    bool     mirrored = false;
    std::string title;
};

class DwmMirrorManager {
public:
    DwmMirrorManager() = default;
    ~DwmMirrorManager();

    DwmMirrorManager(const DwmMirrorManager&) = delete;
    DwmMirrorManager& operator=(const DwmMirrorManager&) = delete;

    bool IsSupported() const;
    bool SetEnabled(bool enabled);
    bool IsEnabled() const { return enabled_.load(std::memory_order_acquire); }

    uint64_t ActiveMirrorCount() const { return activeMirrors_.load(std::memory_order_relaxed); }
    std::vector<SkyproWindowInfo> InspectTopWindows() const;

private:
    void WorkerLoop();
    void DestroyAllMirrors();

    std::atomic<bool> running_{false};
    std::atomic<bool> enabled_{false};
    std::atomic<uint64_t> activeMirrors_{0};
    std::thread thread_;
};
