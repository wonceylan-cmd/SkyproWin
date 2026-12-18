#include "HidRelay.h"
#include "../common/vk_to_hid.h"
#include <algorithm>
#include <cmath>
#include <cstring>

static uint64_t NowMs() {
    return GetTickCount64();
}

HidAbsCoord SkyproPixelToHidAbs(int px, int py, int vLeft, int vTop, int vWidth, int vHeight) {
    if (vWidth <= 1) vWidth = 2;
    if (vHeight <= 1) vHeight = 2;
    double nx = (double)(px - vLeft) * (double)SKYPRO_ABS_MAX / (double)(vWidth - 1);
    double ny = (double)(py - vTop) * (double)SKYPRO_ABS_MAX / (double)(vHeight - 1);
    nx = std::clamp(nx, 0.0, (double)SKYPRO_ABS_MAX);
    ny = std::clamp(ny, 0.0, (double)SKYPRO_ABS_MAX);
    return HidAbsCoord{
        static_cast<uint16_t>(std::lround(nx)),
        static_cast<uint16_t>(std::lround(ny))
    };
}

int8_t SkyproClampWheelSteps(int rawDelta) {
    int notches = rawDelta / WHEEL_DELTA;
    if (notches == 0 && rawDelta != 0) {
        notches = (rawDelta > 0) ? 1 : -1;
    }
    notches = std::clamp(notches, -127, 127);
    return static_cast<int8_t>(notches);
}

HidRelay::HidRelay(VhidClient& client) : client_(client) {}

HidRelay::~HidRelay() {
    Stop();
}

bool HidRelay::Start() {
    if (running_.exchange(true)) {
        return true;
    }
    worker_ = std::thread(&HidRelay::WorkerLoop, this);
    return true;
}

void HidRelay::Stop() {
    if (!running_.exchange(false)) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        queue_.clear();
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    client_.ResetAll();
}

void HidRelay::Enqueue(const RelayItem& item) {
    if (!running_.load(std::memory_order_acquire)) return;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (queue_.size() >= 1024) {
            queue_.pop_front();
        }
        queue_.push_back(item);
    }
    cv_.notify_one();
}

void HidRelay::TriggerPhysicalTakeover() {
    if (!running_.load(std::memory_order_acquire)) return;
    {
        std::lock_guard<std::mutex> lock(mu_);
        queue_.clear();
        RelayItem reset{};
        reset.kind = RelayEventKind::ResetAll;
        queue_.push_back(reset);
    }
    cv_.notify_one();
}

void HidRelay::InsertKeyUsage(uint8_t usage) {
    if (usage == 0) return;
    for (uint8_t k : keys_) {
        if (k == usage) return;
    }
    for (uint8_t& k : keys_) {
        if (k == 0) {
            k = usage;
            return;
        }
    }
    std::memmove(&keys_[0], &keys_[1], 5);
    keys_[5] = usage;
}

void HidRelay::EraseKeyUsage(uint8_t usage) {
    if (usage == 0) return;
    for (int i = 0; i < 6; ++i) {
        if (keys_[i] == usage) {
            for (int j = i; j < 5; ++j) {
                keys_[j] = keys_[j + 1];
            }
            keys_[5] = 0;
            return;
        }
    }
}

void HidRelay::ProcessItem(const RelayItem& item) {
    const uint64_t now = NowMs();

    if (item.kind == RelayEventKind::ResetAll) {
        if (buttons_ != 0 || modifiers_ != 0 || keys_[0] != 0) {
            buttons_ = 0;
            modifiers_ = 0;
            std::memset(keys_, 0, sizeof(keys_));
            client_.ResetAll();
        }
        return;
    }

    if (item.kind == RelayEventKind::MouseMoveAbs ||
        item.kind == RelayEventKind::MouseButton ||
        item.kind == RelayEventKind::MouseWheel ||
        item.kind == RelayEventKind::MouseHWheel)
    {
        const int vLeft   = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int vTop    = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int vWidth  = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const int vHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        HidAbsCoord coord = SkyproPixelToHidAbs(item.pt.x, item.pt.y, vLeft, vTop, vWidth, vHeight);
        lastHidX_ = coord.x;
        lastHidY_ = coord.y;

        SKYPRO_HID_ABS_MOUSE_REPORT rep{};
        rep.reportId = SKYPRO_REPORT_ID_ABS_MOUSE;
        if (item.kind == RelayEventKind::MouseButton) {
            if (item.pressed) buttons_ |= item.buttonMask;
            else buttons_ &= static_cast<uint8_t>(~item.buttonMask);
        }
        rep.buttons = buttons_;
        rep.x = lastHidX_;
        rep.y = lastHidY_;
        if (item.kind == RelayEventKind::MouseWheel)  rep.wheel = item.wheelDelta;
        if (item.kind == RelayEventKind::MouseHWheel) rep.pan   = item.wheelDelta;

        if (client_.SubmitAbsMouse(rep)) {
            relayedMouse_.fetch_add(1, std::memory_order_relaxed);
            lastMouseActivityMs_ = now;
        }
        return;
    }

    if (item.kind == RelayEventKind::KeyEvent) {
        uint8_t modBit = skyproVkToModifierMask(item.vkCode, item.extended ? 1 : 0);
        if (modBit != 0) {
            if (item.pressed) modifiers_ |= modBit;
            else modifiers_ &= static_cast<uint8_t>(~modBit);
        } else {
            uint8_t usage = skyproVkToHidUsage(item.vkCode, item.scanCode, item.extended ? 1 : 0);
            if (usage == 0) return;
            if (item.pressed) InsertKeyUsage(usage);
            else EraseKeyUsage(usage);
        }

        SKYPRO_HID_KBD_REPORT kbd{};
        kbd.reportId  = SKYPRO_REPORT_ID_KEYBOARD;
        kbd.modifiers = modifiers_;
        std::memcpy(kbd.keys, keys_, sizeof(keys_));
        if (client_.SubmitKeyboard(kbd)) {
            relayedKey_.fetch_add(1, std::memory_order_relaxed);
            lastKbdActivityMs_ = now;
        }
    }
}

void HidRelay::WorkerLoop() {
    while (running_.load(std::memory_order_acquire)) {
        RelayItem item{};
        bool hasItem = false;

        {
            std::unique_lock<std::mutex> lock(mu_);
            cv_.wait_for(lock, std::chrono::milliseconds(200), [this] {
                return !queue_.empty() || !running_.load(std::memory_order_relaxed);
            });
            if (!running_.load(std::memory_order_acquire)) {
                break;
            }
            if (!queue_.empty()) {
                item = queue_.front();
                queue_.pop_front();
                hasItem = true;
            }
        }

        if (hasItem) {
            ProcessItem(item);
        }

        // Anti-stick watchdog: 1.5s mouse hold timeout, 3.0s keyboard hold timeout
        const uint64_t now = NowMs();
        if (buttons_ != 0 && (now - lastMouseActivityMs_) >= 1500) {
            buttons_ = 0;
            SKYPRO_HID_ABS_MOUSE_REPORT rep{};
            rep.reportId = SKYPRO_REPORT_ID_ABS_MOUSE;
            rep.buttons  = 0;
            rep.x        = lastHidX_;
            rep.y        = lastHidY_;
            client_.SubmitAbsMouse(rep);
        }
        bool anyKbd = (modifiers_ != 0);
        for (uint8_t k : keys_) {
            if (k != 0) { anyKbd = true; break; }
        }
        if (anyKbd && (now - lastKbdActivityMs_) >= 3000) {
            modifiers_ = 0;
            std::memset(keys_, 0, sizeof(keys_));
            SKYPRO_HID_KBD_REPORT kbd{};
            kbd.reportId = SKYPRO_REPORT_ID_KEYBOARD;
            client_.SubmitKeyboard(kbd);
        }
    }
}
