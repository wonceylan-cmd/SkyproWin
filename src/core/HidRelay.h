#pragma once
#include "VhidClient.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>

enum class RelayEventKind {
    MouseMoveAbs,
    MouseButton,
    MouseWheel,
    MouseHWheel,
    KeyEvent,
    ResetAll
};

struct RelayItem {
    RelayEventKind kind;
    POINT          pt{};
    uint8_t        buttonMask = 0;
    bool           pressed = false;
    int8_t         wheelDelta = 0;
    uint32_t       vkCode = 0;
    uint32_t       scanCode = 0;
    bool           extended = false;
};

struct HidAbsCoord {
    uint16_t x;
    uint16_t y;
};

// Pure helper exposed for unit testing
HidAbsCoord SkyproPixelToHidAbs(int px, int py, int vLeft, int vTop, int vWidth, int vHeight);
int8_t SkyproClampWheelSteps(int rawDelta);

class HidRelay {
public:
    explicit HidRelay(VhidClient& client);
    ~HidRelay();

    bool Start();
    void Stop();

    void Enqueue(const RelayItem& item);
    void TriggerPhysicalTakeover();

    uint64_t RelayedMouseCount() const { return relayedMouse_.load(std::memory_order_relaxed); }
    uint64_t RelayedKeyCount() const { return relayedKey_.load(std::memory_order_relaxed); }

private:
    void WorkerLoop();
    void ProcessItem(const RelayItem& item);
    void InsertKeyUsage(uint8_t usage);
    void EraseKeyUsage(uint8_t usage);

    VhidClient& client_;
    std::atomic<bool> running_{false};
    std::thread worker_;

    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<RelayItem> queue_;

    // Worker-owned HID state
    uint8_t  buttons_ = 0;
    uint16_t lastHidX_ = 16384;
    uint16_t lastHidY_ = 16384;
    uint8_t  modifiers_ = 0;
    uint8_t  keys_[6]{};

    uint64_t lastMouseActivityMs_ = 0;
    uint64_t lastKbdActivityMs_ = 0;

    std::atomic<uint64_t> relayedMouse_{0};
    std::atomic<uint64_t> relayedKey_{0};
};
