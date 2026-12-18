#pragma once
#include "HookManager.h"
#include "VhidClient.h"
#include "../mirror/DwmMirror.h"
#include <atomic>
#include <string>
#include <thread>

class ControlPipeServer {
public:
    ControlPipeServer(VhidClient& vhid, HidRelay& relay, HookManager& hooks, DwmMirrorManager& mirror, bool isElevated);
    ~ControlPipeServer();

    bool Start();
    void Stop();

    std::wstring PipePath() const { return pipePath_; }

private:
    void ServerLoop();
    std::string HandleCommand(const std::string& line);

    VhidClient& vhid_;
    HidRelay& relay_;
    HookManager& hooks_;
    DwmMirrorManager& mirror_;
    bool isElevated_;

    std::wstring pipePath_;
    std::atomic<bool> running_{false};
    std::thread thread_;
};
