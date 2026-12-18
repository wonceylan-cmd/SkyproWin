#include "ControlPipeServer.h"
#include "HidRelay.h"
#include <objbase.h>
#include <sddl.h>
#include <cstdio>
#include <sstream>
#include <vector>

static std::wstring BuildCurrentUserPipeSddl() {
    std::wstring sddl = L"D:(A;;GA;;;SY)(A;;GA;;;BA)";
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        DWORD needed = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
        if (needed > 0) {
            std::vector<BYTE> buf(needed);
            if (GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
                auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
                LPWSTR sidStr = nullptr;
                if (ConvertSidToStringSidW(tu->User.Sid, &sidStr) && sidStr) {
                    sddl += L"(A;;GA;;;";
                    sddl += sidStr;
                    sddl += L")";
                    LocalFree(sidStr);
                }
            }
        }
        CloseHandle(token);
    }
    return sddl;
}

static std::wstring GenerateRandomPipePath() {
    GUID guid{};
    CoCreateGuid(&guid);
    wchar_t buf[96]{};
    swprintf_s(
        buf,
        L"\\\\.\\pipe\\skypro-%08lx-%04hx-%04hx-%02hhx%02hhx-%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx",
        guid.Data1, guid.Data2, guid.Data3,
        guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
        guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]
    );
    return buf;
}

static void PublishPipePathToRegistry(const std::wstring& path, bool clear) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\SkyproWin", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        if (clear) {
            RegDeleteValueW(hKey, L"ControlPipe");
        } else {
            RegSetValueExW(
                hKey,
                L"ControlPipe",
                0,
                REG_SZ,
                reinterpret_cast<const BYTE*>(path.c_str()),
                static_cast<DWORD>((path.size() + 1) * sizeof(wchar_t))
            );
        }
        RegCloseKey(hKey);
    }
}

static std::string JsonEscape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (unsigned char c : in) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b";  break;
        case '\f': out += "\\f";  break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
            if (c < 0x20) {
                char hex[8]{};
                snprintf(hex, sizeof(hex), "\\u%04x", c);
                out += hex;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    return out;
}

static std::string ExtractJsonField(const std::string& json, const std::string& key) {
    std::string pattern = "\"" + key + "\"";
    auto pos = json.find(pattern);
    if (pos == std::string::npos) return {};
    pos = json.find(':', pos + pattern.size());
    if (pos == std::string::npos) return {};
    pos++;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) pos++;
    if (pos >= json.size()) return {};
    if (json[pos] == '"') {
        auto end = json.find('"', pos + 1);
        if (end == std::string::npos) return {};
        return json.substr(pos + 1, end - pos - 1);
    }
    auto end = json.find_first_of(",}\r\n", pos);
    return json.substr(pos, end == std::string::npos ? json.size() - pos : end - pos);
}

ControlPipeServer::ControlPipeServer(
    VhidClient& vhid, HidRelay& relay, HookManager& hooks, DwmMirrorManager& mirror, bool isElevated)
    : vhid_(vhid), relay_(relay), hooks_(hooks), mirror_(mirror), isElevated_(isElevated) {}

ControlPipeServer::~ControlPipeServer() {
    Stop();
}

bool ControlPipeServer::Start() {
    if (running_.exchange(true)) return true;
    pipePath_ = GenerateRandomPipePath();
    PublishPipePathToRegistry(pipePath_, false);
    thread_ = std::thread(&ControlPipeServer::ServerLoop, this);
    return true;
}

void ControlPipeServer::Stop() {
    if (!running_.exchange(false)) return;
    PublishPipePathToRegistry(pipePath_, true);

    if (!pipePath_.empty()) {
        HANDLE h = CreateFileW(pipePath_.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
    if (thread_.joinable()) {
        thread_.join();
    }
}

std::string ControlPipeServer::HandleCommand(const std::string& line) {
    const std::string cmd = ExtractJsonField(line, "cmd");
    SKYPRO_VHID_STATUS st{};
    const bool vhidOk = vhid_.GetStatus(st) && st.vhfReady == 1;
    const bool prereqs = isElevated_ && vhidOk && hooks_.AreHooksInstalled();

    if (cmd == "status") {
        std::ostringstream oss;
        oss << "{\"ok\":true"
            << ",\"elevated\":" << (isElevated_ ? "true" : "false")
            << ",\"vhidReady\":" << (vhidOk ? "true" : "false")
            << ",\"hooksInstalled\":" << (hooks_.AreHooksInstalled() ? "true" : "false")
            << ",\"prerequisitesReady\":" << (prereqs ? "true" : "false")
            << ",\"mode\":\"" << (hooks_.IsProtectionEnabled() ? "vhid" : "off") << "\""
            << ",\"mirrorSupported\":" << (mirror_.IsSupported() ? "true" : "false")
            << ",\"mirrorEnabled\":" << (mirror_.IsEnabled() ? "true" : "false")
            << ",\"activeMirrors\":" << mirror_.ActiveMirrorCount()
            << ",\"reportsSent\":" << st.reportsSent
            << ",\"reportsFailed\":" << st.reportsFailed
            << ",\"physicalPassed\":" << hooks_.PhysicalEventsPassed()
            << ",\"syntheticSwallowed\":" << hooks_.SyntheticEventsSwallowed()
            << "}\n";
        return oss.str();
    }

    if (cmd == "mode") {
        std::string mode = ExtractJsonField(line, "mode");
        if (mode == "vhid") {
            if (!prereqs) {
                return "{\"ok\":false,\"error\":\"prerequisites_not_ready\"}\n";
            }
            hooks_.SetProtectionEnabled(true);
            return "{\"ok\":true,\"mode\":\"vhid\"}\n";
        }
        if (mode == "off") {
            hooks_.SetProtectionEnabled(false);
            relay_.TriggerPhysicalTakeover();
            return "{\"ok\":true,\"mode\":\"off\"}\n";
        }
        return "{\"ok\":false,\"error\":\"invalid_mode\"}\n";
    }

    if (cmd == "mirror") {
        std::string en = ExtractJsonField(line, "enabled");
        bool want = (en == "true" || en == "1");
        if (want && !prereqs) {
            return "{\"ok\":false,\"error\":\"prerequisites_not_ready\"}\n";
        }
        if (!mirror_.SetEnabled(want)) {
            return "{\"ok\":false,\"error\":\"mirror_not_supported\"}\n";
        }
        return std::string("{\"ok\":true,\"mirrorEnabled\":") + (mirror_.IsEnabled() ? "true" : "false") + "}\n";
    }

    if (cmd == "inspect_windows") {
        auto wins = mirror_.InspectTopWindows();
        std::ostringstream oss;
        oss << "{\"ok\":true,\"windows\":[";
        for (size_t i = 0; i < wins.size(); ++i) {
            const auto& w = wins[i];
            if (i > 0) oss << ",";
            oss << "{\"hwnd\":" << w.hwnd
                << ",\"pid\":" << w.pid
                << ",\"affinity\":" << w.affinity
                << ",\"protected\":" << (w.mirrored ? "true" : "false")
                << ",\"rect\":{\"left\":" << w.rect.left
                << ",\"top\":" << w.rect.top
                << ",\"right\":" << w.rect.right
                << ",\"bottom\":" << w.rect.bottom << "}"
                << ",\"title\":\"" << JsonEscape(w.title) << "\"}";
        }
        oss << "]}\n";
        return oss.str();
    }

    if (cmd == "reset") {
        relay_.TriggerPhysicalTakeover();
        return "{\"ok\":true}\n";
    }

    // Direct kernel Virtual HID forwarding over user-scoped ControlPipe (for non-elevated MCP clients)
    if (cmd == "hid_abs") {
        if (!vhidOk) {
            return "{\"ok\":false,\"error\":\"vhid_not_ready\"}\n";
        }
        int x = atoi(ExtractJsonField(line, "x").c_str());
        int y = atoi(ExtractJsonField(line, "y").c_str());
        int buttons = atoi(ExtractJsonField(line, "buttons").c_str());
        int wheel = atoi(ExtractJsonField(line, "wheel").c_str());
        int pan = atoi(ExtractJsonField(line, "pan").c_str());
        const int vLeft   = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int vTop    = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int vWidth  = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const int vHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        HidAbsCoord c = SkyproPixelToHidAbs(x, y, vLeft, vTop, vWidth, vHeight);
        SKYPRO_HID_ABS_MOUSE_REPORT rep{};
        rep.reportId = SKYPRO_REPORT_ID_ABS_MOUSE;
        rep.buttons = static_cast<uint8_t>(buttons & 0x1F);
        rep.x = c.x;
        rep.y = c.y;
        rep.wheel = static_cast<int8_t>(wheel < -127 ? -127 : (wheel > 127 ? 127 : wheel));
        rep.pan   = static_cast<int8_t>(pan < -127 ? -127 : (pan > 127 ? 127 : pan));
        bool ok = vhid_.SubmitAbsMouse(rep);
        return ok ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"submit_abs_mouse_failed\"}\n";
    }

    if (cmd == "hid_key") {
        if (!vhidOk) {
            return "{\"ok\":false,\"error\":\"vhid_not_ready\"}\n";
        }
        int mods = atoi(ExtractJsonField(line, "mods").c_str());
        int k0 = atoi(ExtractJsonField(line, "k0").c_str());
        int k1 = atoi(ExtractJsonField(line, "k1").c_str());
        int k2 = atoi(ExtractJsonField(line, "k2").c_str());
        int k3 = atoi(ExtractJsonField(line, "k3").c_str());
        int k4 = atoi(ExtractJsonField(line, "k4").c_str());
        int k5 = atoi(ExtractJsonField(line, "k5").c_str());
        SKYPRO_HID_KBD_REPORT rep{};
        rep.reportId = SKYPRO_REPORT_ID_KEYBOARD;
        rep.modifiers = static_cast<uint8_t>(mods & 0xFF);
        rep.keys[0] = static_cast<uint8_t>(k0 & 0xFF);
        rep.keys[1] = static_cast<uint8_t>(k1 & 0xFF);
        rep.keys[2] = static_cast<uint8_t>(k2 & 0xFF);
        rep.keys[3] = static_cast<uint8_t>(k3 & 0xFF);
        rep.keys[4] = static_cast<uint8_t>(k4 & 0xFF);
        rep.keys[5] = static_cast<uint8_t>(k5 & 0xFF);
        bool ok = vhid_.SubmitKeyboard(rep);
        return ok ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"submit_keyboard_failed\"}\n";
    }

    if (cmd == "synth_click") {
        int x = atoi(ExtractJsonField(line, "x").c_str());
        int y = atoi(ExtractJsonField(line, "y").c_str());
        const int vLeft   = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int vTop    = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int vWidth  = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        const int vHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        LONG absX = static_cast<LONG>((double)(x - vLeft) * 65535.0 / (vWidth > 1 ? vWidth - 1 : 1));
        LONG absY = static_cast<LONG>((double)(y - vTop)  * 65535.0 / (vHeight > 1 ? vHeight - 1 : 1));

        INPUT inputs[3]{};
        inputs[0].type = INPUT_MOUSE;
        inputs[0].mi.dx = absX; inputs[0].mi.dy = absY;
        inputs[0].mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        inputs[1].type = INPUT_MOUSE;
        inputs[1].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        inputs[2].type = INPUT_MOUSE;
        inputs[2].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        SendInput(3, inputs, sizeof(INPUT));
        return "{\"ok\":true}\n";
    }

    return "{\"ok\":false,\"error\":\"unknown_cmd\"}\n";
}

void ControlPipeServer::ServerLoop() {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    PSECURITY_DESCRIPTOR pSD = nullptr;
    std::wstring sddl = BuildCurrentUserPipeSddl();
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.c_str(), SDDL_REVISION_1, &pSD, nullptr)) {
        sa.lpSecurityDescriptor = pSD;
    }

    while (running_.load(std::memory_order_acquire)) {
        HANDLE pipe = CreateNamedPipeW(
            pipePath_.c_str(),
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            4,
            16384,
            4096,
            0,
            pSD ? &sa : nullptr
        );
        if (pipe == INVALID_HANDLE_VALUE) {
            Sleep(200);
            continue;
        }

        BOOL connected = ConnectNamedPipe(pipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (connected && running_.load(std::memory_order_acquire)) {
            char buf[2048]{};
            DWORD readBytes = 0;
            if (ReadFile(pipe, buf, sizeof(buf) - 1, &readBytes, nullptr) && readBytes > 0) {
                std::string resp = HandleCommand(std::string(buf, readBytes));
                DWORD written = 0;
                WriteFile(pipe, resp.data(), static_cast<DWORD>(resp.size()), &written, nullptr);
                FlushFileBuffers(pipe);
            }
        }
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
    }

    if (pSD) LocalFree(pSD);
}
