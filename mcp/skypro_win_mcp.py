#!/usr/bin/env python3
"""
skypro_win_mcp.py — Zero-dependency MCP (stdio JSON-RPC 2.0) server for SkyproWin.

Dual-mode design:
  1. Direct VHID mode (no tray app required when process is elevated):
     Opens \\\\.\\SkyproVHID directly via CreateFileW/DeviceIoControl and emits
     kernel-level virtual mouse/keyboard HID reports (INJECTED=0 in LLHook/RawInput).
  2. Pipe bridge mode (when running non-elevated alongside SkyproWinApp/SkyproWinCore):
     Reads HKCU\\Software\\SkyproWin\\ControlPipe and relays control commands
     (status, mode, mirror, inspect_windows, reset, synth_click).

Window listing and normal window screenshots work in both modes with pure stdlib.
"""

from __future__ import annotations

import ctypes
import ctypes.wintypes as wintypes
import json
import os
import struct
import sys
import tempfile
import time
import winreg
import zlib
from pathlib import Path
from typing import Any

# ---------------------------------------------------------------------------
# Constants matching src/common/hid_descriptors.h & vhid_protocol.h
# ---------------------------------------------------------------------------
SKYPRO_VHID_WIN32_PATH = r"\\.\SkyproVHID"
SKYPRO_REPORT_ID_ABS_MOUSE = 1
SKYPRO_REPORT_ID_REL_MOUSE = 2
SKYPRO_REPORT_ID_KEYBOARD = 3
SKYPRO_ABS_MAX = 32767

FILE_DEVICE_UNKNOWN = 0x00000022
METHOD_BUFFERED = 0
FILE_ANY_ACCESS = 0
FILE_WRITE_DATA = 0x0002


def ctl_code(dev_type: int, func: int, method: int, access: int) -> int:
    return (dev_type << 16) | (access << 14) | (func << 2) | method


IOCTL_SKYPRO_VHID_GET_STATUS = ctl_code(FILE_DEVICE_UNKNOWN, 0x810 + 0, METHOD_BUFFERED, FILE_ANY_ACCESS)
IOCTL_SKYPRO_VHID_SUBMIT_ABS_MOUSE = ctl_code(FILE_DEVICE_UNKNOWN, 0x810 + 1, METHOD_BUFFERED, FILE_WRITE_DATA)
IOCTL_SKYPRO_VHID_SUBMIT_REL_MOUSE = ctl_code(FILE_DEVICE_UNKNOWN, 0x810 + 2, METHOD_BUFFERED, FILE_WRITE_DATA)
IOCTL_SKYPRO_VHID_SUBMIT_KEYBOARD = ctl_code(FILE_DEVICE_UNKNOWN, 0x810 + 3, METHOD_BUFFERED, FILE_WRITE_DATA)
IOCTL_SKYPRO_VHID_RESET_ALL = ctl_code(FILE_DEVICE_UNKNOWN, 0x810 + 4, METHOD_BUFFERED, FILE_WRITE_DATA)

GENERIC_READ = 0x80000000
GENERIC_WRITE = 0x40000000
FILE_SHARE_READ = 0x00000001
FILE_SHARE_WRITE = 0x00000002
OPEN_EXISTING = 3
FILE_ATTRIBUTE_NORMAL = 0x80
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
ERROR_ACCESS_DENIED = 5
ERROR_FILE_NOT_FOUND = 2

SM_XVIRTUALSCREEN = 76
SM_YVIRTUALSCREEN = 77
SM_CXVIRTUALSCREEN = 78
SM_CYVIRTUALSCREEN = 79

CF_UNICODETEXT = 13
GMEM_MOVEABLE = 0x0002
PW_RENDERFULLCONTENT = 0x00000002

BUTTON_MAP = {
    "left": 0x01,
    "right": 0x02,
    "middle": 0x04,
    "x1": 0x08,
    "x2": 0x10,
}

MOD_MAP = {
    "ctrl": 0x01,
    "lctrl": 0x01,
    "control": 0x01,
    "shift": 0x02,
    "lshift": 0x02,
    "alt": 0x04,
    "lalt": 0x04,
    "menu": 0x04,
    "win": 0x08,
    "lwin": 0x08,
    "gui": 0x08,
    "meta": 0x08,
    "cmd": 0x08,
    "rctrl": 0x10,
    "rshift": 0x20,
    "ralt": 0x40,
    "rwin": 0x80,
}

KEY_USAGE_MAP: dict[str, int] = {
    **{chr(ord("a") + i): 0x04 + i for i in range(26)},
    **{str(i): 0x1E + (i - 1) for i in range(1, 10)},
    "0": 0x27,
    "enter": 0x28,
    "return": 0x28,
    "esc": 0x29,
    "escape": 0x29,
    "backspace": 0x2A,
    "back": 0x2A,
    "tab": 0x2B,
    "space": 0x2C,
    "-": 0x2D,
    "minus": 0x2D,
    "=": 0x2E,
    "equal": 0x2E,
    "[": 0x2F,
    "]": 0x30,
    "\\": 0x31,
    ";": 0x33,
    "'": 0x34,
    "`": 0x35,
    ",": 0x36,
    ".": 0x37,
    "/": 0x38,
    "capslock": 0x39,
    **{f"f{i}": 0x3A + (i - 1) for i in range(1, 13)},
    "printscreen": 0x46,
    "scrolllock": 0x47,
    "pause": 0x48,
    "insert": 0x49,
    "home": 0x4A,
    "pageup": 0x4B,
    "pgup": 0x4B,
    "delete": 0x4C,
    "del": 0x4C,
    "end": 0x4D,
    "pagedown": 0x4E,
    "pgdn": 0x4E,
    "right": 0x4F,
    "left": 0x50,
    "down": 0x51,
    "up": 0x52,
}

# ---------------------------------------------------------------------------
# Win32 bindings
# ---------------------------------------------------------------------------
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
user32 = ctypes.WinDLL("user32", use_last_error=True)
gdi32 = ctypes.WinDLL("gdi32", use_last_error=True)
shell32 = ctypes.WinDLL("shell32", use_last_error=True)

kernel32.CreateFileW.restype = wintypes.HANDLE
kernel32.CreateFileW.argtypes = [
    wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
    wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE,
]
kernel32.DeviceIoControl.restype = wintypes.BOOL
kernel32.DeviceIoControl.argtypes = [
    wintypes.HANDLE, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD,
    ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p,
]
kernel32.CloseHandle.restype = wintypes.BOOL
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.GlobalAlloc.restype = wintypes.HGLOBAL
kernel32.GlobalAlloc.argtypes = [wintypes.UINT, ctypes.c_size_t]
kernel32.GlobalLock.restype = ctypes.c_void_p
kernel32.GlobalLock.argtypes = [wintypes.HGLOBAL]
kernel32.GlobalUnlock.restype = wintypes.BOOL
kernel32.GlobalUnlock.argtypes = [wintypes.HGLOBAL]

# Enable Per-Monitor DPI v2 so coordinates match true physical pixels
try:
    user32.SetProcessDpiAwarenessContext.argtypes = [ctypes.c_void_p]
    user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
except Exception:
    pass


def is_elevated() -> bool:
    try:
        return bool(shell32.IsUserAnAdmin())
    except Exception:
        return False


def get_virtual_screen() -> dict[str, int]:
    return {
        "left": int(user32.GetSystemMetrics(SM_XVIRTUALSCREEN)),
        "top": int(user32.GetSystemMetrics(SM_YVIRTUALSCREEN)),
        "width": max(2, int(user32.GetSystemMetrics(SM_CXVIRTUALSCREEN))),
        "height": max(2, int(user32.GetSystemMetrics(SM_CYVIRTUALSCREEN))),
    }


def pixel_to_hid_abs(x: int, y: int) -> tuple[int, int]:
    vs = get_virtual_screen()
    nx = (x - vs["left"]) * SKYPRO_ABS_MAX / max(1, vs["width"] - 1)
    ny = (y - vs["top"]) * SKYPRO_ABS_MAX / max(1, vs["height"] - 1)
    hx = max(0, min(SKYPRO_ABS_MAX, int(round(nx))))
    hy = max(0, min(SKYPRO_ABS_MAX, int(round(ny))))
    return hx, hy


def read_control_pipe_path() -> str | None:
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\SkyproWin") as key:
            val, _ = winreg.QueryValueEx(key, "ControlPipe")
            if isinstance(val, str) and val.startswith("\\\\.\\pipe\\"):
                return val
    except OSError:
        return None
    return None


def send_pipe_command(payload: dict[str, Any]) -> dict[str, Any]:
    pipe_path = read_control_pipe_path()
    if not pipe_path:
        return {"ok": False, "error": "control_pipe_not_running"}
    try:
        with open(pipe_path, "r+b", buffering=0) as f:
            raw = (json.dumps(payload, ensure_ascii=False) + "\n").encode("utf-8")
            f.write(raw)
            resp = f.readline().decode("utf-8", errors="replace").strip()
            if not resp:
                return {"ok": False, "error": "empty_pipe_response"}
            return json.loads(resp)
    except OSError as exc:
        return {"ok": False, "error": f"pipe_io_error: {exc}"}
    except json.JSONDecodeError as exc:
        return {"ok": False, "error": f"pipe_json_error: {exc}"}


def dwm_shared_surface_available() -> bool:
    try:
        getattr(user32, "DwmGetDxSharedSurface")
        return True
    except AttributeError:
        return False


class DirectVhid:
    """Direct handle wrapper for \\\\.\\SkyproVHID (works when process is elevated)."""

    def __init__(self) -> None:
        self.handle: int | None = None
        self.last_error: int = 0

    def ensure_open(self) -> bool:
        if self.handle is not None:
            return True
        h = kernel32.CreateFileW(
            SKYPRO_VHID_WIN32_PATH,
            GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            None,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            None,
        )
        if h is None or h == INVALID_HANDLE_VALUE:
            self.last_error = ctypes.get_last_error()
            return False
        self.handle = h
        self.last_error = 0
        return True

    def close(self) -> None:
        if self.handle is not None:
            try:
                self.reset_all()
            except Exception:
                pass
            kernel32.CloseHandle(self.handle)
            self.handle = None

    def _ioctl(self, code: int, in_bytes: bytes = b"", out_size: int = 0) -> tuple[bool, bytes, int]:
        if not self.ensure_open():
            return False, b"", self.last_error
        in_buf = ctypes.create_string_buffer(in_bytes, len(in_bytes)) if in_bytes else None
        out_buf = ctypes.create_string_buffer(out_size) if out_size > 0 else None
        returned = wintypes.DWORD(0)
        ok = kernel32.DeviceIoControl(
            self.handle,
            code,
            in_buf,
            len(in_bytes),
            out_buf,
            out_size,
            ctypes.byref(returned),
            None,
        )
        if not ok:
            err = ctypes.get_last_error()
            # Re-open next time if handle went stale
            if err in (6, 22, 1167):
                kernel32.CloseHandle(self.handle)
                self.handle = None
            return False, b"", err
        data = out_buf.raw[: returned.value] if out_buf and out_size > 0 else b""
        return True, data, 0

    def get_status(self) -> dict[str, Any]:
        ok, data, err = self._ioctl(IOCTL_SKYPRO_VHID_GET_STATUS, b"", 32)
        if not ok or len(data) < 32:
            hint = ""
            if err == ERROR_ACCESS_DENIED:
                hint = "Access denied: \\\\.\\SkyproVHID requires Administrator privilege (by security design to prevent UIPI bypass)."
            elif err == ERROR_FILE_NOT_FOUND:
                hint = "Device not found: install SkyproVHID driver first using scripts/install_vhid.ps1."
            return {"ok": False, "win32_error": err, "hint": hint}
        proto, ready, sent, failed, btns, mods, *keys = struct.unpack("<IIQQBB6B", data[:32])
        return {
            "ok": True,
            "protoVersion": proto,
            "vhfReady": bool(ready),
            "reportsSent": sent,
            "reportsFailed": failed,
            "activeButtons": btns,
            "activeModifiers": mods,
            "activeKeys": list(keys),
        }

    def submit_abs_mouse(self, x: int, y: int, buttons: int = 0, wheel: int = 0, pan: int = 0) -> tuple[bool, int]:
        hx, hy = pixel_to_hid_abs(x, y)
        w = max(-127, min(127, int(wheel)))
        p = max(-127, min(127, int(pan)))
        pkt = struct.pack("<BBHHbb", SKYPRO_REPORT_ID_ABS_MOUSE, buttons & 0x1F, hx, hy, w, p)
        ok, _, err = self._ioctl(IOCTL_SKYPRO_VHID_SUBMIT_ABS_MOUSE, pkt, 0)
        return ok, err

    def submit_keyboard(self, modifiers: int, keys: list[int]) -> tuple[bool, int]:
        k6 = (list(keys) + [0] * 6)[:6]
        pkt = struct.pack("<BBB6B", SKYPRO_REPORT_ID_KEYBOARD, modifiers & 0xFF, 0, *k6)
        ok, _, err = self._ioctl(IOCTL_SKYPRO_VHID_SUBMIT_KEYBOARD, pkt, 0)
        return ok, err

    def reset_all(self) -> tuple[bool, int]:
        ok, _, err = self._ioctl(IOCTL_SKYPRO_VHID_RESET_ALL, b"", 0)
        return ok, err


VHID = DirectVhid()


def set_clipboard_text(text: str) -> bool:
    if not user32.OpenClipboard(None):
        return False
    try:
        user32.EmptyClipboard()
        encoded = (text + "\0").encode("utf-16-le")
        hmem = kernel32.GlobalAlloc(GMEM_MOVEABLE, len(encoded))
        if not hmem:
            return False
        ptr = kernel32.GlobalLock(hmem)
        if not ptr:
            return False
        ctypes.memmove(ptr, encoded, len(encoded))
        kernel32.GlobalUnlock(hmem)
        return bool(user32.SetClipboardData(CF_UNICODETEXT, hmem))
    finally:
        user32.CloseClipboard()


def list_top_windows(limit: int = 40) -> list[dict[str, Any]]:
    results: list[dict[str, Any]] = []
    EnumProc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def _cb(hwnd: int, _lp: int) -> bool:
        if len(results) >= limit:
            return False
        if not user32.IsWindowVisible(hwnd) or user32.IsIconic(hwnd):
            return True
        rc = wintypes.RECT()
        if not user32.GetWindowRect(hwnd, ctypes.byref(rc)):
            return True
        if (rc.right - rc.left) < 40 or (rc.bottom - rc.top) < 40:
            return True
        title_buf = ctypes.create_unicode_buffer(256)
        user32.GetWindowTextW(hwnd, title_buf, 256)
        aff = wintypes.DWORD(0)
        user32.GetWindowDisplayAffinity(hwnd, ctypes.byref(aff))
        if not title_buf.value and aff.value == 0:
            return True
        pid = wintypes.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        results.append({
            "hwnd": int(hwnd),
            "pid": int(pid.value),
            "title": title_buf.value,
            "affinity": int(aff.value),
            "protected": aff.value in (1, 0x11),
            "rect": {
                "left": rc.left,
                "top": rc.top,
                "right": rc.right,
                "bottom": rc.bottom,
            },
        })
        return True

    user32.EnumWindows(EnumProc(_cb), 0)
    return results


def _write_png_rgba(path: str, width: int, height: int, bgra_bytes: bytes) -> None:
    def chunk(ctype: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(ctype + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + ctype + data + struct.pack(">I", crc)

    raw_rows = bytearray()
    stride = width * 4
    for y in range(height):
        raw_rows.append(0)  # filter type 0
        row = bgra_bytes[y * stride : (y + 1) * stride]
        # Convert BGRA -> RGB (opaque) for compact universal PNG
        rgb = bytearray(width * 3)
        rgb[0::3] = row[2::4]
        rgb[1::3] = row[1::4]
        rgb[2::3] = row[0::4]
        raw_rows.extend(rgb)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw_rows), 6)) + chunk(b"IEND", b"")
    Path(path).write_bytes(png)


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [
        ("biSize", wintypes.DWORD),
        ("biWidth", wintypes.LONG),
        ("biHeight", wintypes.LONG),
        ("biPlanes", wintypes.WORD),
        ("biBitCount", wintypes.WORD),
        ("biCompression", wintypes.DWORD),
        ("biSizeImage", wintypes.DWORD),
        ("biXPelsPerMeter", wintypes.LONG),
        ("biYPelsPerMeter", wintypes.LONG),
        ("biClrUsed", wintypes.DWORD),
        ("biClrImportant", wintypes.DWORD),
    ]


class BITMAPINFO(ctypes.Structure):
    _fields_ = [("bmiHeader", BITMAPINFOHEADER), ("bmiColors", wintypes.DWORD * 3)]


def capture_screenshot(hwnd: int = 0, output_path: str = "") -> dict[str, Any]:
    if not output_path:
        output_path = os.path.join(tempfile.gettempdir(), f"skypro_cap_{int(time.time() * 1000)}.png")

    protected_warning = ""
    if hwnd:
        aff = wintypes.DWORD(0)
        user32.GetWindowDisplayAffinity(hwnd, ctypes.byref(aff))
        if aff.value in (1, 0x11):
            protected_warning = (
                "Target window has WDA_EXCLUDEFROMCAPTURE/WDA_MONITOR set. "
                "Standard GDI capture may return black; enable mirror in SkyproWinApp for DwmGetDxSharedSurface capture."
            )
        rc = wintypes.RECT()
        if not user32.GetWindowRect(hwnd, ctypes.byref(rc)):
            return {"ok": False, "error": "invalid_hwnd"}
        left, top = rc.left, rc.top
        width, height = rc.right - rc.left, rc.bottom - rc.top
    else:
        vs = get_virtual_screen()
        left, top, width, height = vs["left"], vs["top"], vs["width"], vs["height"]

    if width <= 0 or height <= 0:
        return {"ok": False, "error": "invalid_dimensions"}

    hdc_src = user32.GetDC(0)
    hdc_mem = gdi32.CreateCompatibleDC(hdc_src)
    hbmp = gdi32.CreateCompatibleBitmap(hdc_src, width, height)
    old_bmp = gdi32.SelectObject(hdc_mem, hbmp)
    try:
        captured = False
        if hwnd:
            captured = bool(user32.PrintWindow(hwnd, hdc_mem, PW_RENDERFULLCONTENT))
        if not captured:
            gdi32.BitBlt(hdc_mem, 0, 0, width, height, hdc_src, left, top, 0x00CC0020)

        bmi = BITMAPINFO()
        bmi.bmiHeader.biSize = ctypes.sizeof(BITMAPINFOHEADER)
        bmi.bmiHeader.biWidth = width
        bmi.bmiHeader.biHeight = -height  # top-down DIB
        bmi.bmiHeader.biPlanes = 1
        bmi.bmiHeader.biBitCount = 32
        bmi.bmiHeader.biCompression = 0  # BI_RGB

        buf = ctypes.create_string_buffer(width * height * 4)
        rows = gdi32.GetDIBits(hdc_mem, hbmp, 0, height, buf, ctypes.byref(bmi), 0)
        if rows == 0:
            return {"ok": False, "error": "GetDIBits_failed"}
        _write_png_rgba(output_path, width, height, buf.raw)
    finally:
        gdi32.SelectObject(hdc_mem, old_bmp)
        gdi32.DeleteObject(hbmp)
        gdi32.DeleteDC(hdc_mem)
        user32.ReleaseDC(0, hdc_src)

    res: dict[str, Any] = {"ok": True, "path": output_path, "width": width, "height": height}
    if protected_warning:
        res["warning"] = protected_warning
    return res


def parse_key_combo(combo: str) -> tuple[int, list[int], list[str]]:
    mods = 0
    usages: list[int] = []
    unknown: list[str] = []
    for raw in combo.replace("-", "+").split("+"):
        tok = raw.strip().lower()
        if not tok:
            continue
        if tok in MOD_MAP:
            mods |= MOD_MAP[tok]
        elif tok in KEY_USAGE_MAP:
            usages.append(KEY_USAGE_MAP[tok])
        else:
            unknown.append(tok)
    return mods, usages, unknown


def dispatch_abs_mouse(x: int, y: int, buttons: int = 0, wheel: int = 0, pan: int = 0) -> dict[str, Any]:
    """Send absolute mouse report via direct \\\\.\\SkyproVHID (elevated) or ControlPipe (non-elevated)."""
    ok, err = VHID.submit_abs_mouse(x, y, buttons, wheel, pan)
    if ok:
        return {"ok": True, "via": "direct_vhid"}
    if err == ERROR_ACCESS_DENIED:
        pipe_res = send_pipe_command({
            "cmd": "hid_abs",
            "x": int(x),
            "y": int(y),
            "buttons": int(buttons) & 0x1F,
            "wheel": max(-127, min(127, int(wheel))),
            "pan": max(-127, min(127, int(pan))),
        })
        if pipe_res.get("ok"):
            return {"ok": True, "via": "control_pipe"}
        return {
            "ok": False,
            "direct_error": err,
            "pipe_result": pipe_res,
            "hint": "Run MCP host as Administrator for zero-background direct VHID access, or start updated SkyproWinApp.exe/SkyproWinCore.exe.",
        }
    return {"ok": False, "win32_error": err}


def dispatch_keyboard(modifiers: int, keys: list[int]) -> dict[str, Any]:
    """Send 6KRO keyboard report via direct \\\\.\\SkyproVHID (elevated) or ControlPipe (non-elevated)."""
    ok, err = VHID.submit_keyboard(modifiers, keys)
    if ok:
        return {"ok": True, "via": "direct_vhid"}
    if err == ERROR_ACCESS_DENIED:
        k6 = (list(keys) + [0] * 6)[:6]
        pipe_res = send_pipe_command({
            "cmd": "hid_key",
            "mods": int(modifiers) & 0xFF,
            "k0": k6[0], "k1": k6[1], "k2": k6[2],
            "k3": k6[3], "k4": k6[4], "k5": k6[5],
        })
        if pipe_res.get("ok"):
            return {"ok": True, "via": "control_pipe"}
        return {
            "ok": False,
            "direct_error": err,
            "pipe_result": pipe_res,
            "hint": "Run MCP host as Administrator for zero-background direct VHID access, or start updated SkyproWinApp.exe/SkyproWinCore.exe.",
        }
    return {"ok": False, "win32_error": err}


# ---------------------------------------------------------------------------
# MCP Tool Definitions & Dispatch
# ---------------------------------------------------------------------------
TOOLS: list[dict[str, Any]] = [
    {
        "name": "skypro_status",
        "description": "Check SkyproWin driver status (direct \\\\.\\SkyproVHID access, elevation, ControlPipe availability, virtual screen bounds, DWM mirror support).",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "skypro_move",
        "description": "Move mouse pointer to absolute screen pixel (x, y) via SkyproVHID kernel virtual HID (INJECTED=0).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "x": {"type": "integer"},
                "y": {"type": "integer"},
            },
            "required": ["x", "y"],
        },
    },
    {
        "name": "skypro_click",
        "description": "Click at absolute screen pixel (x, y) via SkyproVHID kernel virtual HID (INJECTED=0).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "x": {"type": "integer"},
                "y": {"type": "integer"},
                "button": {"type": "string", "enum": ["left", "right", "middle", "x1", "x2"], "default": "left"},
                "double": {"type": "boolean", "default": False},
            },
            "required": ["x", "y"],
        },
    },
    {
        "name": "skypro_drag",
        "description": "Drag mouse from (x1, y1) to (x2, y2) via SkyproVHID kernel virtual HID.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "x1": {"type": "integer"},
                "y1": {"type": "integer"},
                "x2": {"type": "integer"},
                "y2": {"type": "integer"},
                "button": {"type": "string", "enum": ["left", "right", "middle"], "default": "left"},
                "steps": {"type": "integer", "default": 12},
            },
            "required": ["x1", "y1", "x2", "y2"],
        },
    },
    {
        "name": "skypro_scroll",
        "description": "Scroll vertical wheel / horizontal pan at optional (x, y) via SkyproVHID kernel virtual HID.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "x": {"type": "integer"},
                "y": {"type": "integer"},
                "wheel": {"type": "integer", "default": 0, "description": "Positive=up, negative=down"},
                "pan": {"type": "integer", "default": 0, "description": "Positive=right, negative=left"},
            },
        },
    },
    {
        "name": "skypro_key",
        "description": "Press and release a key or shortcut combo (e.g. 'ctrl+c', 'alt+tab', 'enter', 'esc', 'f5') via SkyproVHID kernel virtual HID.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "keys": {"type": "string"},
                "hold_ms": {"type": "integer", "default": 30},
            },
            "required": ["keys"],
        },
    },
    {
        "name": "skypro_type",
        "description": "Type Unicode/Chinese/Emoji text by writing to clipboard and pasting with Ctrl+V via SkyproVHID kernel virtual HID (avoids LLKHF_INJECTED).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "text": {"type": "string"},
            },
            "required": ["text"],
        },
    },
    {
        "name": "skypro_reset",
        "description": "Immediately release all held virtual HID mouse buttons, modifiers, and keys.",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "skypro_list_windows",
        "description": "List visible top-level windows with hwnd, pid, display affinity (WDA_EXCLUDEFROMCAPTURE detection), rect, and title.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "limit": {"type": "integer", "default": 40},
            },
        },
    },
    {
        "name": "skypro_screenshot",
        "description": "Capture full screen or a specific window hwnd to a PNG file (zero dependencies).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "hwnd": {"type": "integer", "default": 0},
                "output_path": {"type": "string", "default": ""},
            },
        },
    },
    {
        "name": "skypro_control",
        "description": "Control a running SkyproWinApp/SkyproWinCore instance via its randomized named pipe (status/mode/mirror/inspect_windows/reset).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "cmd": {"type": "string", "enum": ["status", "mode", "mirror", "inspect_windows", "reset"]},
                "mode": {"type": "string", "enum": ["off", "vhid"]},
                "enabled": {"type": "boolean"},
            },
            "required": ["cmd"],
        },
    },
]


def call_tool(name: str, args: dict[str, Any]) -> dict[str, Any]:
    if name == "skypro_status":
        pipe_path = read_control_pipe_path()
        direct = VHID.get_status()
        pipe_status = send_pipe_command({"cmd": "status"}) if pipe_path else {"ok": False, "error": "not_running"}
        return {
            "ok": True,
            "elevated": is_elevated(),
            "direct_vhid": direct,
            "control_pipe_path": pipe_path,
            "control_pipe_status": pipe_status,
            "virtual_screen": get_virtual_screen(),
            "dwm_shared_surface_available": dwm_shared_surface_available(),
        }

    if name == "skypro_move":
        return dispatch_abs_mouse(int(args["x"]), int(args["y"]), 0)

    if name == "skypro_click":
        x, y = int(args["x"]), int(args["y"])
        btn = BUTTON_MAP.get(str(args.get("button", "left")).lower(), 0x01)
        count = 2 if args.get("double") else 1
        r = dispatch_abs_mouse(x, y, 0)
        if not r.get("ok"):
            return r
        time.sleep(0.015)
        for i in range(count):
            r = dispatch_abs_mouse(x, y, btn)
            if not r.get("ok"):
                return r
            time.sleep(0.025)
            r = dispatch_abs_mouse(x, y, 0)
            if not r.get("ok"):
                return r
            if i + 1 < count:
                time.sleep(0.06)
        return {"ok": True, "via": r.get("via"), "x": x, "y": y, "button": args.get("button", "left"), "clicks": count}

    if name == "skypro_drag":
        x1, y1 = int(args["x1"]), int(args["y1"])
        x2, y2 = int(args["x2"]), int(args["y2"])
        btn = BUTTON_MAP.get(str(args.get("button", "left")).lower(), 0x01)
        steps = max(2, min(120, int(args.get("steps", 12))))
        r = dispatch_abs_mouse(x1, y1, 0)
        if not r.get("ok"):
            return r
        time.sleep(0.015)
        r = dispatch_abs_mouse(x1, y1, btn)
        if not r.get("ok"):
            return r
        for i in range(1, steps + 1):
            cx = int(round(x1 + (x2 - x1) * i / steps))
            cy = int(round(y1 + (y2 - y1) * i / steps))
            dispatch_abs_mouse(cx, cy, btn)
            time.sleep(0.01)
        return dispatch_abs_mouse(x2, y2, 0)

    if name == "skypro_scroll":
        pt = wintypes.POINT()
        if "x" in args and "y" in args:
            x, y = int(args["x"]), int(args["y"])
        else:
            user32.GetCursorPos(ctypes.byref(pt))
            x, y = pt.x, pt.y
        return dispatch_abs_mouse(x, y, 0, int(args.get("wheel", 0)), int(args.get("pan", 0)))

    if name == "skypro_key":
        mods, usages, unknown = parse_key_combo(str(args["keys"]))
        if unknown:
            return {"ok": False, "error": "unknown_keys", "unknown": unknown}
        hold_s = max(0.01, min(1.0, int(args.get("hold_ms", 30)) / 1000.0))
        r = dispatch_keyboard(mods, usages)
        if not r.get("ok"):
            return r
        time.sleep(hold_s)
        r2 = dispatch_keyboard(0, [])
        return {"ok": r2.get("ok", False), "via": r2.get("via"), "keys": args["keys"]}

    if name == "skypro_type":
        text = str(args["text"])
        if not set_clipboard_text(text):
            return {"ok": False, "error": "clipboard_write_failed"}
        time.sleep(0.02)
        r = dispatch_keyboard(MOD_MAP["ctrl"], [KEY_USAGE_MAP["v"]])
        if not r.get("ok"):
            return r
        time.sleep(0.03)
        r2 = dispatch_keyboard(0, [])
        return {"ok": r2.get("ok", False), "via": r2.get("via"), "length": len(text)}

    if name == "skypro_reset":
        direct_ok, direct_err = VHID.reset_all()
        if direct_ok:
            return {"ok": True, "via": "direct_vhid"}
        pipe_res = send_pipe_command({"cmd": "reset"})
        return {"ok": pipe_res.get("ok", False), "direct_error": direct_err, "pipe_result": pipe_res}

    if name == "skypro_list_windows":
        wins = list_top_windows(max(1, min(100, int(args.get("limit", 40)))))
        return {"ok": True, "count": len(wins), "windows": wins}

    if name == "skypro_screenshot":
        return capture_screenshot(int(args.get("hwnd", 0)), str(args.get("output_path", "")))

    if name == "skypro_control":
        payload: dict[str, Any] = {"cmd": args["cmd"]}
        if "mode" in args:
            payload["mode"] = args["mode"]
        if "enabled" in args:
            payload["enabled"] = bool(args["enabled"])
        return send_pipe_command(payload)

    return {"ok": False, "error": f"unknown_tool: {name}"}


# ---------------------------------------------------------------------------
# Stdio MCP JSON-RPC 2.0 loop
# ---------------------------------------------------------------------------
def write_msg(msg: dict[str, Any]) -> None:
    sys.stdout.write(json.dumps(msg, ensure_ascii=False) + "\n")
    sys.stdout.flush()


def handle_request(req: dict[str, Any]) -> None:
    method = req.get("method", "")
    req_id = req.get("id")
    params = req.get("params") or {}

    if method == "initialize":
        proto = params.get("protocolVersion") or "2024-11-05"
        write_msg({
            "jsonrpc": "2.0",
            "id": req_id,
            "result": {
                "protocolVersion": proto,
                "capabilities": {"tools": {}},
                "serverInfo": {"name": "skypro-win-mcp", "version": "1.0.0"},
            },
        })
        return

    if method in ("notifications/initialized", "initialized"):
        return

    if method == "ping":
        write_msg({"jsonrpc": "2.0", "id": req_id, "result": {}})
        return

    if method == "tools/list":
        write_msg({"jsonrpc": "2.0", "id": req_id, "result": {"tools": TOOLS}})
        return

    if method == "tools/call":
        tname = params.get("name", "")
        targs = params.get("arguments") or {}
        try:
            res = call_tool(tname, targs)
            is_err = not bool(res.get("ok", True))
        except Exception as exc:
            res = {"ok": False, "error": str(exc)}
            is_err = True
        write_msg({
            "jsonrpc": "2.0",
            "id": req_id,
            "result": {
                "content": [{"type": "text", "text": json.dumps(res, ensure_ascii=False, indent=2)}],
                "isError": is_err,
            },
        })
        return

    if req_id is not None:
        write_msg({
            "jsonrpc": "2.0",
            "id": req_id,
            "error": {"code": -32601, "message": f"Method not found: {method}"},
        })


def main() -> int:
    if len(sys.argv) >= 2 and sys.argv[1] == "--status":
        print(json.dumps(call_tool("skypro_status", {}), ensure_ascii=False, indent=2))
        return 0
    if len(sys.argv) >= 2 and sys.argv[1] == "--windows":
        print(json.dumps(call_tool("skypro_list_windows", {"limit": 15}), ensure_ascii=False, indent=2))
        return 0

    try:
        for line in sys.stdin:
            line = line.strip()
            if not line:
                continue
            try:
                req = json.loads(line)
            except json.JSONDecodeError:
                continue
            handle_request(req)
    finally:
        VHID.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
