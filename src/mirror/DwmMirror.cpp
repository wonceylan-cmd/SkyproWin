// DwmMirror.cpp — Experimental behind-window mirror for WDA_EXCLUDEFROMCAPTURE windows
// Uses undocumented user32!DwmGetDxSharedSurface + D3D11 shared surface copy onto a
// click-through WS_EX_TRANSPARENT window placed directly beneath the protected target HWND.

#include "DwmMirror.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwmapi.h>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dwmapi.lib")

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

using PFN_DwmGetDxSharedSurface = BOOL(WINAPI*)(
    HWND hwnd,
    HANDLE* phSurface,
    LUID* pAdapterLuid,
    ULONG* pFmtWindow,
    ULONG* pPresentFlags,
    ULONGLONG* pWin32kUpdateId
);

static PFN_DwmGetDxSharedSurface LoadDwmGetDxSharedSurface() {
    static PFN_DwmGetDxSharedSurface fn = []() -> PFN_DwmGetDxSharedSurface {
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        if (!u32) return nullptr;
        return reinterpret_cast<PFN_DwmGetDxSharedSurface>(
            GetProcAddress(u32, "DwmGetDxSharedSurface")
        );
    }();
    return fn;
}

static std::string WideToUtf8(const std::wstring& ws) {
    if (ws.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(), out.data(), len, nullptr, nullptr);
    return out;
}

static std::atomic<bool> gUserDraggingWindow{false};

static void CALLBACK WinEventMoveSizeProc(
    HWINEVENTHOOK, DWORD event, HWND, LONG, LONG, DWORD, DWORD
) {
    if (event == EVENT_SYSTEM_MOVESIZESTART) {
        gUserDraggingWindow.store(true, std::memory_order_release);
    } else if (event == EVENT_SYSTEM_MOVESIZEEND) {
        gUserDraggingWindow.store(false, std::memory_order_release);
    }
}

struct MirrorSlot {
    HWND target = nullptr;
    HWND mirror = nullptr;
    IDXGISwapChain* swapChain = nullptr;
    int width = 0;
    int height = 0;
    bool visible = false;
};

static const wchar_t* kMirrorClassName = L"SkyproWinMirrorClass";

static LRESULT CALLBACK MirrorWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCHITTEST) {
        return HTTRANSPARENT;
    }
    if (msg == WM_MOUSEACTIVATE) {
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ReleaseMirrorSlot(MirrorSlot& slot) {
    if (slot.swapChain) {
        slot.swapChain->Release();
        slot.swapChain = nullptr;
    }
    if (slot.mirror) {
        DestroyWindow(slot.mirror);
        slot.mirror = nullptr;
    }
    slot.visible = false;
}

DwmMirrorManager::~DwmMirrorManager() {
    SetEnabled(false);
}

bool DwmMirrorManager::IsSupported() const {
    return LoadDwmGetDxSharedSurface() != nullptr;
}

bool DwmMirrorManager::SetEnabled(bool enabled) {
    if (enabled == enabled_.load(std::memory_order_acquire)) {
        return true;
    }
    if (enabled && !IsSupported()) {
        return false;
    }
    enabled_.store(enabled, std::memory_order_release);
    if (enabled) {
        if (!running_.exchange(true)) {
            thread_ = std::thread(&DwmMirrorManager::WorkerLoop, this);
        }
    } else {
        running_.store(false, std::memory_order_release);
        if (thread_.joinable()) {
            thread_.join();
        }
        activeMirrors_.store(0, std::memory_order_relaxed);
    }
    return true;
}

std::vector<SkyproWindowInfo> DwmMirrorManager::InspectTopWindows() const {
    std::vector<SkyproWindowInfo> list;
    struct EnumCtx {
        std::vector<SkyproWindowInfo>* out;
        DWORD selfPid;
    } ctx{&list, GetCurrentProcessId()};

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<EnumCtx*>(lp);
        if (c->out->size() >= 30) return FALSE;
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

        wchar_t cls[64]{};
        GetClassNameW(hwnd, cls, 64);
        if (wcscmp(cls, kMirrorClassName) == 0) return TRUE;

        RECT rc{};
        if (!GetWindowRect(hwnd, &rc) || (rc.right - rc.left) < 40 || (rc.bottom - rc.top) < 40) {
            return TRUE;
        }

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);

        DWORD aff = 0;
        GetWindowDisplayAffinity(hwnd, &aff);

        wchar_t titleW[128]{};
        GetWindowTextW(hwnd, titleW, 128);
        if (titleW[0] == L'\0' && aff == 0) return TRUE;

        SkyproWindowInfo info{};
        info.hwnd = reinterpret_cast<uint64_t>(hwnd);
        info.pid = pid;
        info.affinity = aff;
        info.rect = rc;
        info.visible = true;
        info.mirrored = (aff == WDA_EXCLUDEFROMCAPTURE || aff == WDA_MONITOR);
        info.title = WideToUtf8(titleW);
        c->out->push_back(std::move(info));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return list;
}

void DwmMirrorManager::WorkerLoop() {
    auto dwmGetSurface = LoadDwmGetDxSharedSurface();
    if (!dwmGetSurface) {
        enabled_.store(false, std::memory_order_release);
        running_.store(false, std::memory_order_release);
        return;
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc   = MirrorWndProc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.lpszClassName = kMirrorClassName;
    RegisterClassW(&wc);

    ID3D11Device* d3dDev = nullptr;
    ID3D11DeviceContext* d3dCtx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr, 0, D3D11_SDK_VERSION,
        &d3dDev, &fl, &d3dCtx
    );
    if (FAILED(hr) || !d3dDev || !d3dCtx) {
        enabled_.store(false, std::memory_order_release);
        running_.store(false, std::memory_order_release);
        return;
    }

    IDXGIDevice* dxgiDev = nullptr;
    IDXGIAdapter* dxgiAdapter = nullptr;
    IDXGIFactory* dxgiFactory = nullptr;
    if (SUCCEEDED(d3dDev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev)) && dxgiDev) {
        if (SUCCEEDED(dxgiDev->GetAdapter(&dxgiAdapter)) && dxgiAdapter) {
            dxgiAdapter->GetParent(__uuidof(IDXGIFactory), (void**)&dxgiFactory);
            dxgiAdapter->Release();
        }
        dxgiDev->Release();
    }
    if (!dxgiFactory) {
        d3dCtx->Release();
        d3dDev->Release();
        enabled_.store(false, std::memory_order_release);
        running_.store(false, std::memory_order_release);
        return;
    }

    HWINEVENTHOOK dragHook = SetWinEventHook(
        EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND,
        nullptr, WinEventMoveSizeProc, 0, 0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
    );

    std::unordered_map<HWND, MirrorSlot> slots;
    const DWORD selfPid = GetCurrentProcessId();

    while (running_.load(std::memory_order_acquire)) {
        // Pump thread messages for WinEventHook & mirror windows
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        const bool dragging = gUserDraggingWindow.load(std::memory_order_acquire);
        std::unordered_set<HWND> aliveTargets;

        struct ScanCtx {
            std::unordered_set<HWND>* alive;
            DWORD selfPid;
        } scanCtx{&aliveTargets, selfPid};

        EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
            auto* sc = reinterpret_cast<ScanCtx*>(lp);
            if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

            wchar_t cls[64]{};
            GetClassNameW(hwnd, cls, 64);
            if (wcscmp(cls, kMirrorClassName) == 0) return TRUE;

            DWORD aff = 0;
            if (!GetWindowDisplayAffinity(hwnd, &aff)) return TRUE;
            if (aff != WDA_EXCLUDEFROMCAPTURE && aff != WDA_MONITOR) return TRUE;

            // Skip cloaked UWP/background virtual desktop windows
            BOOL cloaked = FALSE;
            if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
                return TRUE;
            }

            sc->alive->insert(hwnd);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&scanCtx));

        // Remove stale mirrors
        for (auto it = slots.begin(); it != slots.end(); ) {
            if (aliveTargets.find(it->first) == aliveTargets.end()) {
                ReleaseMirrorSlot(it->second);
                it = slots.erase(it);
            } else {
                ++it;
            }
        }

        const HWND fgWnd = GetForegroundWindow();
        bool anyForegroundProtected = false;

        for (HWND target : aliveTargets) {
            MirrorSlot& slot = slots[target];
            slot.target = target;

            if (dragging) {
                if (slot.mirror && slot.visible) {
                    ShowWindow(slot.mirror, SW_HIDE);
                    slot.visible = false;
                }
                continue;
            }

            RECT rc{};
            if (!GetClientRect(target, &rc)) continue;
            POINT topLeft{rc.left, rc.top};
            ClientToScreen(target, &topLeft);
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            if (w <= 0 || h <= 0) continue;

            if (target == fgWnd) anyForegroundProtected = true;

            HANDLE hShared = nullptr;
            LUID adapterLuid{};
            ULONG fmt = 0, flags = 0;
            ULONGLONG updateId = 0;
            if (!dwmGetSurface(target, &hShared, &adapterLuid, &fmt, &flags, &updateId) || !hShared) {
                continue;
            }

            ID3D11Texture2D* srcTex = nullptr;
            if (FAILED(d3dDev->OpenSharedResource(hShared, __uuidof(ID3D11Texture2D), (void**)&srcTex)) || !srcTex) {
                continue;
            }

            if (!slot.mirror) {
                slot.mirror = CreateWindowExW(
                    WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                    kMirrorClassName, L"",
                    WS_POPUP | WS_DISABLED,
                    topLeft.x, topLeft.y, w, h,
                    nullptr, nullptr, GetModuleHandleW(nullptr), nullptr
                );
                if (slot.mirror) {
                    DXGI_SWAP_CHAIN_DESC scd{};
                    scd.BufferCount = 2;
                    scd.BufferDesc.Width = w;
                    scd.BufferDesc.Height = h;
                    scd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                    scd.OutputWindow = slot.mirror;
                    scd.SampleDesc.Count = 1;
                    scd.Windowed = TRUE;
                    scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
                    dxgiFactory->CreateSwapChain(d3dDev, &scd, &slot.swapChain);
                    slot.width = w;
                    slot.height = h;
                }
            }

            if (slot.mirror && slot.swapChain) {
                if (slot.width != w || slot.height != h) {
                    slot.swapChain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
                    slot.width = w;
                    slot.height = h;
                }

                // Keep mirror window anchored immediately underneath target HWND
                SetWindowPos(
                    slot.mirror, target,
                    topLeft.x, topLeft.y, w, h,
                    SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS
                );
                slot.visible = true;

                ID3D11Texture2D* backBuf = nullptr;
                if (SUCCEEDED(slot.swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&backBuf)) && backBuf) {
                    D3D11_TEXTURE2D_DESC srcDesc{};
                    srcTex->GetDesc(&srcDesc);

                    D3D11_BOX box{};
                    box.left = 0; box.top = 0; box.front = 0;
                    box.right  = (UINT)(std::min)((int)srcDesc.Width, w);
                    box.bottom = (UINT)(std::min)((int)srcDesc.Height, h);
                    box.back = 1;

                    if (box.right > 0 && box.bottom > 0) {
                        d3dCtx->CopySubresourceRegion(backBuf, 0, 0, 0, 0, srcTex, 0, &box);
                    }
                    backBuf->Release();
                    slot.swapChain->Present(0, 0);
                }
            }
            srcTex->Release();
        }

        activeMirrors_.store(slots.size(), std::memory_order_relaxed);
        // 30 FPS when foreground protected window is active, 4 FPS background power-save
        Sleep(anyForegroundProtected ? 33 : 250);
    }

    for (auto& kv : slots) {
        ReleaseMirrorSlot(kv.second);
    }
    slots.clear();

    if (dragHook) UnhookWinEvent(dragHook);
    dxgiFactory->Release();
    d3dCtx->Release();
    d3dDev->Release();
    activeMirrors_.store(0, std::memory_order_relaxed);
}
