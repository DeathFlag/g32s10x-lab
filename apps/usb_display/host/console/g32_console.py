#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
G32 副屏控制台 —— USB 副屏上位机图形界面

界面场景位于 anchorage_scene.py；请将配套脚本一起分发。
需要的第三方库：pyusb / libusb-package / mss / numpy / pillow
可选：hidapi（触摸注入）

直接用 python 跑，或者用 PyInstaller 打包成 exe 双击运行。
"""
from __future__ import annotations

import ctypes
import os
import queue
import subprocess
import sys
import threading
import time
import traceback
from dataclasses import dataclass, field
from typing import Optional

import tkinter as tk
from tkinter import messagebox, ttk

# ---------- 第三方依赖：缺了给出明确提示，不要抛栈 ----------
MISSING = []

try:
    import usb.core
    import usb.util
    import usb.backend.libusb1
except Exception:
    usb = None
    MISSING.append("pyusb")

try:
    import libusb_package
    _LIBUSB_DLL = libusb_package.get_library_path()
except Exception:
    _LIBUSB_DLL = None

try:
    import numpy as np
except Exception:
    np = None
    MISSING.append("numpy")

try:
    from PIL import Image
except Exception:
    Image = None
    MISSING.append("pillow")

try:
    import cv2
except Exception:
    cv2 = None
    MISSING.append("opencv-python-headless")

try:
    import bettercam
except Exception:
    bettercam = None

try:
    import mss
except Exception:
    mss = None

try:
    import hid as _hidapi
except Exception:
    _hidapi = None


# ---------- 协议常量 ----------
HEAD = 0xAF
T_CMD = 0x20
T_RAW = 0x67
T_PAN = 0x66

CMD_FMT = 0x00
CMD_W_HI = 0x01
CMD_W_LO = 0x02
CMD_H_HI = 0x03
CMD_H_LO = 0x04
CMD_BLANK = 0x1F
CMD_TOUCH_ROT = 0x30
CMD_OSD = 0x31            # 板端 OSD：0=关 1=左上 2=右上 3=左下 4=右下

FMT_RGB565 = 1
FMT_XRGB8888 = 2
FMT_MJPEG = 3

# 板端 JPEG 码流缓冲上限（usb_display.c: USB_DISPLAY_JPEG_MAX_BYTES）
JPEG_MAX_BYTES = 512 * 1024

BLANK_ON = 1
BLANK_POWERDOWN = 2

_FMT_CODES = {"rgb565": FMT_RGB565, "xrgb8888": FMT_XRGB8888, "mjpeg": FMT_MJPEG}

RAW_MAX = 128 * 1024 - 32
HID_LOGICAL_MAX = 32767

DEFAULT_VID = 0xA108
DEFAULT_PID = 0xAD13


def get_backend():
    if usb is None:
        return None
    try:
        if _LIBUSB_DLL:
            return usb.backend.libusb1.get_backend(find_library=lambda x: _LIBUSB_DLL)
        return usb.backend.libusb1.get_backend()
    except Exception:
        return None


def fmt_size(n: float) -> str:
    if n < 1024:
        return "%d B" % n
    if n < 1024 * 1024:
        return "%.1f KB" % (n / 1024.0)
    return "%.2f MB" % (n / 1048576.0)


# ---------- 触摸注入（Windows） ----------
HID_MODE_POINTER = 0
HID_MODE_WHEEL = 1

if sys.platform.startswith("win"):
    _ULONG_PTR = ctypes.c_ulonglong if ctypes.sizeof(ctypes.c_void_p) == 8 else ctypes.c_ulong
    _INPUT_MOUSE = 0
    _MOVE = 0x0001
    _LDOWN = 0x0002
    _LUP = 0x0004
    _RDOWN = 0x0008
    _RUP = 0x0010
    _WHEEL = 0x0800
    _VDESK = 0x4000
    _ABS = 0x8000
    _WHEEL_DELTA = 120

    class _MOUSEINPUT(ctypes.Structure):
        _fields_ = [("dx", ctypes.c_long), ("dy", ctypes.c_long),
                    ("mouseData", ctypes.c_ulong), ("dwFlags", ctypes.c_ulong),
                    ("time", ctypes.c_ulong), ("dwExtraInfo", _ULONG_PTR)]

    class _INPUTUNION(ctypes.Union):
        _fields_ = [("mi", _MOUSEINPUT)]

    class _INPUT(ctypes.Structure):
        _fields_ = [("type", ctypes.c_ulong), ("u", _INPUTUNION)]


class TouchInjector(threading.Thread):
    """从板子的 HID 端点读 6 字节报表，用 SendInput 注入鼠标事件。"""

    def __init__(self, vid, pid, region, out_w, out_h, rotate, keep_aspect,
                 on_log, stop_event, report_queue=None, fill=False):
        super().__init__(daemon=True)
        self.vid = vid
        self.pid = pid
        self.region = region
        self.out_w = out_w
        self.out_h = out_h
        self.rotate = rotate
        self.keep_aspect = keep_aspect
        self.log = on_log
        self.stop_event = stop_event
        self.dev = None
        self._mouse_down = False
        self._active = False
        self._start_ts = 0.0
        self._start_pos = (0, 0)
        self._pending = False
        self._long_done = False
        self._err = None
        self.report_queue = report_queue
        self.fill = fill

    def run(self):
        try:
            self._run()
        finally:
            if self._mouse_down:
                self._button(False)
                self._mouse_down = False
            if self.dev is not None:
                self.dev.close()
                self.dev = None

    # --- 坐标映射 ---
    def _map(self, hx, hy):
        if self.out_w <= 1 or self.out_h <= 1:
            return None
        px = int(round(hx * (self.out_w - 1) / HID_LOGICAL_MAX))
        py = int(round(hy * (self.out_h - 1) / HID_LOGICAL_MAX))
        px = max(0, min(self.out_w - 1, px))
        py = max(0, min(self.out_h - 1, py))

        src_w = self.region["width"]
        src_h = self.region["height"]

        if self.fill and not self.rotate:
            ratio = self.out_w / self.out_h
            if src_w / src_h > ratio:
                crop_w, crop_h = int(src_h * ratio), src_h
            else:
                crop_w, crop_h = src_w, int(src_w / ratio)
            sx = (src_w - crop_w) // 2 + round(px * (crop_w - 1) / max(1, self.out_w - 1))
            sy = (src_h - crop_h) // 2 + round(py * (crop_h - 1) / max(1, self.out_h - 1))
            return self.region["left"] + sx, self.region["top"] + sy

        # 面板坐标 -> 旋转后的图像坐标
        if self.rotate in (90, 270):
            rot_w, rot_h = src_h, src_w
        else:
            rot_w, rot_h = src_w, src_h

        if self.keep_aspect:
            sc = min(self.out_w / rot_w, self.out_h / rot_h)
            dw, dh = max(1, int(round(rot_w * sc))), max(1, int(round(rot_h * sc)))
            left, top = (self.out_w - dw) // 2, (self.out_h - dh) // 2
            if px < left or px >= left + dw or py < top or py >= top + dh:
                return None      # 点在黑边上，不映射
            rx = int(round((px - left) / sc))
            ry = int(round((py - top) / sc))
        else:
            rx = int(round(px * (rot_w - 1) / max(1, self.out_w - 1)))
            ry = int(round(py * (rot_h - 1) / max(1, self.out_h - 1)))

        rx = max(0, min(rot_w - 1, rx))
        ry = max(0, min(rot_h - 1, ry))

        # 旋转后的坐标 -> 原始截图坐标（顺时针旋转的逆变换）
        if self.rotate == 90:
            sx, sy = ry, src_h - 1 - rx
        elif self.rotate == 180:
            sx, sy = src_w - 1 - rx, src_h - 1 - ry
        elif self.rotate == 270:
            sx, sy = src_w - 1 - ry, rx
        else:
            sx, sy = rx, ry

        sx = max(0, min(src_w - 1, sx))
        sy = max(0, min(src_h - 1, sy))
        return int(self.region["left"]) + sx, int(self.region["top"]) + sy

    def _send(self, flags, dx=0, dy=0, data=0):
        if not sys.platform.startswith("win"):
            return
        mi = _MOUSEINPUT(dx, dy, data, flags, 0, 0)
        inp = _INPUT(_INPUT_MOUSE, _INPUTUNION(mi))
        ctypes.windll.user32.SendInput(1, ctypes.byref(inp), ctypes.sizeof(inp))

    def _abs(self, x, y):
        vs = ctypes.windll.user32.GetSystemMetrics
        vx, vy, vw, vh = vs(76), vs(77), vs(78), vs(79)
        if vw <= 1 or vh <= 1:
            return 0, 0
        ax = int(round((x - vx) * 65535 / (vw - 1)))
        ay = int(round((y - vy) * 65535 / (vh - 1)))
        return max(0, min(65535, ax)), max(0, min(65535, ay))

    def _move(self, x, y):
        ax, ay = self._abs(x, y)
        self._send(_MOVE | _ABS | _VDESK, ax, ay)

    def _button(self, down, right=False):
        if right:
            self._send(_RDOWN if down else _RUP)
        else:
            self._send(_LDOWN if down else _LUP)

    def _run(self):
        if self.report_queue is None:
            try:
                self.dev = _hidapi.device()
                self.dev.open(self.vid, self.pid)
                self.log("触摸 HID 已打开")
            except Exception as e:
                self._err = str(e)
                self.log("触摸 HID 打开失败: %s" % e)
                return

        while not self.stop_event.is_set():
            try:
                if self.report_queue is None:
                    data = self.dev.read(8, timeout_ms=20)
                else:
                    try:
                        data = self.report_queue.get(timeout=0.02)
                    except queue.Empty:
                        continue
                    if data is None:
                        if self._mouse_down:
                            self._button(False)
                        self._mouse_down = self._active = self._pending = False
                        continue
            except Exception as e:
                self.log("HID 读失败: %s" % e)
                break
            if not data:
                continue
            if len(data) >= 7 and data[0] == 0x00:
                data = data[1:]
            if len(data) < 6:
                continue
            if data[0] not in (0, 1) or data[1] != 0:
                continue

            flags = int(data[0])
            pressed = (flags & 0x01) != 0
            hx = data[2] | (data[3] << 8)
            hy = data[4] | (data[5] << 8)

            pt = self._map(hx, hy)
            if pt is None:
                if self._mouse_down:
                    self._button(False)
                    self._mouse_down = False
                continue

            self._move(pt[0], pt[1])

            now = time.perf_counter()
            if not pressed:
                if self._active:
                    if self._pending and not self._long_done:
                        self._button(True)
                        self._button(False)
                    elif self._mouse_down:
                        self._button(False)
                    self._mouse_down = False
                    self._active = False
                    self._pending = False
                continue

            if not self._active:
                self._active = True
                self._start_ts = now
                self._start_pos = pt
                self._pending = True
                self._long_done = False
                continue

            if self._pending and not self._long_done:
                dx = abs(pt[0] - self._start_pos[0])
                dy = abs(pt[1] - self._start_pos[1])
                if max(dx, dy) >= 18:
                    self._button(True)
                    self._mouse_down = True
                    self._pending = False
                elif (now - self._start_ts) * 1000.0 >= 550:
                    self._button(True, right=True)
                    self._button(False, right=True)
                    self._long_done = True
                    self._pending = False

        try:
            if self.dev:
                self.dev.close()
                self.dev = None
        except Exception:
            pass
        self.log("触摸注入已停止")


# ---------- 鼠标光标合成 ----------
# DXGI Desktop Duplication 默认只给"桌面表面"，不含硬件光标图层。
# DXGI 和默认 MSS BitBlt 均需单独合成光标。
# 保留 Win32 的预乘 alpha 或 AND/XOR 语义，不能把反色光标当透明图。

_CURSOR_DLL_READY = False


class _CURSORINFO(ctypes.Structure):
    _fields_ = [
        ("cbSize", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
        ("hCursor", ctypes.c_void_p),
        ("ptScreenPos", ctypes.c_long * 2),
    ]


class _ICONINFO(ctypes.Structure):
    _fields_ = [
        ("fIcon", ctypes.c_int),
        ("xHotspot", ctypes.c_uint32),
        ("yHotspot", ctypes.c_uint32),
        ("hbmMask", ctypes.c_void_p),
        ("hbmColor", ctypes.c_void_p),
    ]


class _BITMAP(ctypes.Structure):
    _fields_ = [
        ("bmType", ctypes.c_long),
        ("bmWidth", ctypes.c_long),
        ("bmHeight", ctypes.c_long),
        ("bmWidthBytes", ctypes.c_long),
        ("bmPlanes", ctypes.c_uint16),
        ("bmBitsPixel", ctypes.c_uint16),
        ("bmBits", ctypes.c_void_p),
    ]


_CURSOR_SHOWING = 0x00000001


class _CURSOR_BMIH(ctypes.Structure):
    _fields_ = [("biSize", ctypes.c_uint32), ("biWidth", ctypes.c_int32),
                ("biHeight", ctypes.c_int32), ("biPlanes", ctypes.c_uint16),
                ("biBitCount", ctypes.c_uint16), ("biCompression", ctypes.c_uint32),
                ("biSizeImage", ctypes.c_uint32), ("biXPelsPerMeter", ctypes.c_int32),
                ("biYPelsPerMeter", ctypes.c_int32), ("biClrUsed", ctypes.c_uint32),
                ("biClrImportant", ctypes.c_uint32)]


def _init_cursor_api():
    global _CURSOR_DLL_READY
    if _CURSOR_DLL_READY:
        return
    u = ctypes.windll.user32
    g = ctypes.windll.gdi32
    u.GetCursorInfo.argtypes = [ctypes.c_void_p]
    u.GetCursorInfo.restype = ctypes.c_int
    u.GetIconInfo.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    u.GetIconInfo.restype = ctypes.c_int
    g.CreateCompatibleDC.argtypes = [ctypes.c_void_p]
    g.CreateCompatibleDC.restype = ctypes.c_void_p
    g.DeleteObject.argtypes = [ctypes.c_void_p]
    g.DeleteObject.restype = ctypes.c_int
    g.DeleteDC.argtypes = [ctypes.c_void_p]
    g.DeleteDC.restype = ctypes.c_int
    g.GetDIBits.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint,
                            ctypes.c_uint, ctypes.c_void_p, ctypes.c_void_p,
                            ctypes.c_uint]
    g.GetDIBits.restype = ctypes.c_int
    g.GetObjectW.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p]
    g.GetObjectW.restype = ctypes.c_int
    g.CreateDIBSection.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint,
                                  ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint]
    g.CreateDIBSection.restype = ctypes.c_void_p
    g.SelectObject.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    g.SelectObject.restype = ctypes.c_void_p
    g.GdiFlush.argtypes = []
    g.GdiFlush.restype = ctypes.c_int
    u.DrawIconEx.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int,
                            ctypes.c_void_p, ctypes.c_int, ctypes.c_int,
                            ctypes.c_uint, ctypes.c_void_p, ctypes.c_uint]
    u.DrawIconEx.restype = ctypes.c_int
    _CURSOR_DLL_READY = True


def _cursor_bitmap(hcursor):
    """Return (BGRA, AND mask or None, hot_x, hot_y); never draw on the desktop.

    None mask means premultiplied alpha. Otherwise Win32 composites
    (destination AND mask) XOR color, including the inverted I-beam.
    """
    _init_cursor_api()
    u, g = ctypes.windll.user32, ctypes.windll.gdi32

    ii = _ICONINFO()
    if not u.GetIconInfo(hcursor, ctypes.byref(ii)):
        return None
    dc = None
    try:
        def dimensions(bitmap):
            bm = _BITMAP()
            if not bitmap or not g.GetObjectW(bitmap, ctypes.sizeof(bm), ctypes.byref(bm)):
                return None
            return bm

        bm = dimensions(ii.hbmMask)
        if bm is None:
            return None
        w, h = bm.bmWidth, bm.bmHeight
        if w <= 0 or h <= 0 or w > 1024 or h > 2048:
            return None
        dc = g.CreateCompatibleDC(None)
        if not dc:
            return None

        def pixels(bitmap, width, height):
            bi = _CURSOR_BMIH()
            bi.biSize = ctypes.sizeof(bi)
            bi.biWidth, bi.biHeight = width, -height
            bi.biPlanes, bi.biBitCount = 1, 32
            buf = ctypes.create_string_buffer(width * height * 4)
            # GetIconInfo copies are NOT selected into a DC (GetDIBits contract).
            if g.GetDIBits(dc, bitmap, 0, height, buf, ctypes.byref(bi), 0) != height:
                return None
            return np.frombuffer(buf.raw, np.uint8).reshape(height, width, 4).copy()

        mask = pixels(ii.hbmMask, w, h)
        if mask is None:
            return None
        if not ii.hbmColor:
            if h % 2:
                return None
            h //= 2
            color, and_mask = mask[h:].copy(), mask[:h, :, :1].copy()
        else:
            color_bm = dimensions(ii.hbmColor)
            if color_bm is None or (color_bm.bmWidth, color_bm.bmHeight) != (w, h):
                return None
            color = pixels(ii.hbmColor, w, h)
            if color is None:
                return None
            and_mask = None if color_bm.bmBitsPixel == 32 and np.any(color[:, :, 3]) else mask[:, :, :1].copy()
            if and_mask is None:
                # Normalize native alpha cursors on a zeroed *memory* DIB.
                # GetIconInfo's raw color bitmap is not a reliable premultiplied
                # drawing result. Let DrawIconEx produce premultiplied BGR once.
                bi = _CURSOR_BMIH()
                bi.biSize, bi.biWidth, bi.biHeight = ctypes.sizeof(bi), w, -h
                bi.biPlanes, bi.biBitCount = 1, 32
                ptr = ctypes.c_void_p()
                dib = g.CreateDIBSection(dc, ctypes.byref(bi), 0, ctypes.byref(ptr), None, 0)
                if not dib:
                    return None
                old = g.SelectObject(dc, dib)
                try:
                    if not old or old == ctypes.c_void_p(-1).value:
                        return None
                    ctypes.memset(ptr, 0, w * h * 4)
                    if not u.DrawIconEx(dc, 0, 0, hcursor, w, h, 0, None, 3):
                        return None
                    g.GdiFlush()
                    premult = np.ctypeslib.as_array((ctypes.c_ubyte * (w*h*4)).from_address(ptr.value)).reshape(h,w,4).copy()
                    premult[:, :, 3] = color[:, :, 3]
                    color = premult
                finally:
                    if old and old != ctypes.c_void_p(-1).value:
                        g.SelectObject(dc, old)
                    g.DeleteObject(dib)
        return color, and_mask, ii.xHotspot, ii.yHotspot
    finally:
        if dc:
            g.DeleteDC(dc)
        if ii.hbmMask:
            g.DeleteObject(ii.hbmMask)
        if ii.hbmColor:
            g.DeleteObject(ii.hbmColor)


def _blend_cursor_bitmap(bgra, bitmap, sx, sy):
    """Blend a cached shape at its top-left, preserving destination alpha."""
    cur, and_mask, _, _ = bitmap
    ch, cw = cur.shape[:2]
    fh, fw = bgra.shape[:2]
    x0, y0, x1, y1 = max(0, sx), max(0, sy), min(fw, sx + cw), min(fh, sy + ch)
    if x0 >= x1 or y0 >= y1:
        return
    ys, xs = slice(y0 - sy, y1 - sy), slice(x0 - sx, x1 - sx)
    sub, dst = cur[ys, xs], bgra[y0:y1, x0:x1, :3]
    if and_mask is not None:
        dst[:] = np.bitwise_xor(np.bitwise_and(dst, and_mask[ys, xs]), sub[:, :, :3])
    else:
        alpha = sub[:, :, 3:4].astype(np.uint16)
        # Win32 color cursors already contain premultiplied BGR.
        dst[:] = np.minimum(255, sub[:, :, :3].astype(np.uint16) +
                            (dst.astype(np.uint16) * (255 - alpha) + 127) // 255)


def _get_cursor_state():
    """Read the pointer independently of desktop damage; None means retry."""
    if not sys.platform.startswith("win"):
        return (0, 0, 0)
    _init_cursor_api()
    ci = _CURSORINFO()
    ci.cbSize = ctypes.sizeof(_CURSORINFO)
    if not ctypes.windll.user32.GetCursorInfo(ctypes.byref(ci)):
        return None
    if not (ci.flags & _CURSOR_SHOWING) or not ci.hCursor:
        return (0, 0, 0)
    return (ci.hCursor, ci.ptScreenPos[0], ci.ptScreenPos[1])


def compose_cursor(bgra, region_left, region_top, cache, state=None,
                   save_background=False):
    """Draw a cached shape; optionally save only its covered pixels for reuse.

    Return False on a transient native failure, so the next poll can retry.
    """
    if state is None:
        state = _get_cursor_state()
    if state is None:
        return False
    handle, x, y = state
    if not handle:
        return True

    if cache.get("h") != handle:
        got = _cursor_bitmap(handle)
        if got is None:
            # A transient GDI failure must not cache an invisible shape forever.
            return False
        cache["h"] = handle
        cache["bmp"] = got

    bmp = cache.get("bmp")
    if bmp is None:
        return False
    _, _, hx, hy = bmp

    # 屏幕坐标 -> 帧内坐标
    sx = x - region_left - hx
    sy = y - region_top - hy
    if save_background:
        ch, cw = bmp[0].shape[:2]
        fh, fw = bgra.shape[:2]
        x0, y0 = max(0, sx), max(0, sy)
        x1, y1 = min(fw, sx + cw), min(fh, sy + ch)
        if x0 < x1 and y0 < y1:
            cache['restore'] = (x0, y0, bgra[y0:y1, x0:x1].copy())
    _blend_cursor_bitmap(bgra, bmp, sx, sy)
    return True


# ---------- 虚拟显示器（VDD）----------
VDD_INSTANCE_ID = r"ROOT\DISPLAY\0000"
VDD_CONFIG_DIR = r"C:\VirtualDisplayDriver"
VDD_CONFIG_XML = VDD_CONFIG_DIR + r"\vdd_settings.xml"


def is_admin():
    try:
        return bool(ctypes.windll.shell32.IsUserAnAdmin())
    except Exception:
        return False


def _run_ps(script, timeout=90):
    """执行 PowerShell，返回 (ok, stdout)。不弹窗。"""
    if not sys.platform.startswith("win"):
        return False, "仅支持 Windows"
    try:
        flags = 0x08000000  # CREATE_NO_WINDOW
        p = subprocess.run(
            ["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script],
            capture_output=True, text=True, timeout=timeout,
            creationflags=flags,
            encoding="utf-8", errors="replace")
        return p.returncode == 0, (p.stdout or "") + (p.stderr or "")
    except Exception as e:
        return False, str(e)


def run_elevated(cmd_args):
    """以管理员身份运行一个命令（会弹 UAC）。

    cmd_args 是列表，例如 ["pnputil", "/enable-device", "..." ]。
    返回 True 表示用户点了「是」。
    """
    try:
        SW_SHOWNORMAL = 1
        exe = cmd_args[0]
        params = subprocess.list2cmdline(cmd_args[1:])
        r = ctypes.windll.shell32.ShellExecuteW(
            None, "runas", exe, params, None, SW_SHOWNORMAL)
        return r > 32
    except Exception:
        return False


def elevated_powershell(script):
    """以管理员身份执行 PowerShell 脚本（会弹 UAC，异步）。"""
    try:
        params = '-NoProfile -Command "%s"' % script.replace('"', '\"')
        r = ctypes.windll.shell32.ShellExecuteW(
            None, "runas", "powershell.exe", params, None, 1)
        return r > 32
    except Exception:
        return False


def vdd_status():
    """返回 (installed, enabled)。

    installed: VDD 显示设备在系统里存在
    enabled:   设备状态是 OK（不是 CM_PROB_DISABLED）
    """
    ok, out = _run_ps(
        "Get-PnpDevice -Class Display -EA SilentlyContinue | "
        "Where-Object { $_.FriendlyName -match 'Virtual Display Driver' } | "
        "ForEach-Object { $_.Status }")
    if not ok:
        return False, False
    s = (out or "").strip().lower()
    if "ok" in s:
        return True, True
    if "error" in s or "unknown" in s:
        return True, False
    return False, False


def vdd_enable():
    """启用 VDD 设备（需要管理员权限）。"""
    return _run_ps(
        "Enable-PnpDevice -InstanceId '%s' -Confirm:$false -EA Stop; "
        "Start-Sleep -Seconds 3; 'OK'" % VDD_INSTANCE_ID)


def vdd_restart():
    _run_ps("Disable-PnpDevice -InstanceId '%s' -Confirm:$false -EA SilentlyContinue; "
            "Start-Sleep -Seconds 2; "
            "Enable-PnpDevice -InstanceId '%s' -Confirm:$false -EA SilentlyContinue; "
            "Start-Sleep -Seconds 4; 'OK'" % (VDD_INSTANCE_ID, VDD_INSTANCE_ID))


VDD_XML_TEMPLATE = """<?xml version='1.0' encoding='utf-8'?>
<vdd_settings>
    <monitors><count>1</count></monitors>
    <gpu><friendlyname>default</friendlyname></gpu>
    <global>
        <g_refresh_rate>60</g_refresh_rate>
        <g_refresh_rate>50</g_refresh_rate>
    </global>
    <resolutions>
        <resolution><width>480</width><height>854</height><refresh_rate>60</refresh_rate></resolution>
        <resolution><width>854</width><height>480</height><refresh_rate>60</refresh_rate></resolution>
        <resolution><width>960</width><height>1708</height><refresh_rate>60</refresh_rate></resolution>
        <resolution><width>1708</width><height>960</height><refresh_rate>60</refresh_rate></resolution>
        <resolution><width>480</width><height>854</height><refresh_rate>50</refresh_rate></resolution>
        <resolution><width>854</width><height>480</height><refresh_rate>50</refresh_rate></resolution>
    </resolutions>
    <options>
        <CustomEdid>false</CustomEdid>
        <PreventSpoof>false</PreventSpoof>
        <EdidCeaOverride>false</EdidCeaOverride>
        <HardwareCursor>true</HardwareCursor>
        <SDR10bit>false</SDR10bit>
        <HDRPlus>false</HDRPlus>
        <logging>false</logging>
        <debuglogging>false</debuglogging>
    </options>
</vdd_settings>
"""


def vdd_current_mode():
    """Return (width, height, hz) of the active VDD display, or (0, 0, 0)."""
    dev = find_vdd_device()
    if not dev:
        return 0, 0, 0
    dm = _DEVMODE()
    dm.dmSize = ctypes.sizeof(_DEVMODE)
    if ctypes.windll.user32.EnumDisplaySettingsW(dev, -1, ctypes.byref(dm)):
        return int(dm.dmPelsWidth), int(dm.dmPelsHeight), int(dm.dmDisplayFrequency)
    return 0, 0, 0


def vdd_has_mode(width, height, hz):
    """Check whether VDD currently advertises (width, height, hz)."""
    dev = find_vdd_device()
    if not dev:
        return False
    dm = _DEVMODE()
    dm.dmSize = ctypes.sizeof(_DEVMODE)
    i = 0
    while ctypes.windll.user32.EnumDisplaySettingsW(dev, i, ctypes.byref(dm)):
        if dm.dmPelsWidth == width and dm.dmPelsHeight == height and dm.dmDisplayFrequency == hz:
            return True
        i += 1
    return False


def vdd_write_config():
    """写入 480x854 + 854x480 两种分辨率的配置。"""
    try:
        os.makedirs(VDD_CONFIG_DIR, exist_ok=True)
        with open(VDD_CONFIG_XML, "w", encoding="utf-8") as f:
            f.write(VDD_XML_TEMPLATE)
        return True, VDD_CONFIG_XML
    except Exception as e:
        return False, str(e)


class _DEVMODE(ctypes.Structure):
    _fields_ = [
        ("dmDeviceName", ctypes.c_wchar * 32),
        ("dmSpecVersion", ctypes.c_uint16), ("dmDriverVersion", ctypes.c_uint16),
        ("dmSize", ctypes.c_uint16), ("dmDriverExtra", ctypes.c_uint16),
        ("dmFields", ctypes.c_uint32),
        ("dmPositionX", ctypes.c_int32), ("dmPositionY", ctypes.c_int32),
        ("dmDisplayOrientation", ctypes.c_uint32), ("dmDisplayFixedOutput", ctypes.c_uint32),
        ("dmColor", ctypes.c_int16), ("dmDuplex", ctypes.c_int16),
        ("dmYResolution", ctypes.c_int16), ("dmTTOption", ctypes.c_int16),
        ("dmCollate", ctypes.c_int16), ("dmFormName", ctypes.c_wchar * 32),
        ("dmLogPixels", ctypes.c_uint16), ("dmBitsPerPel", ctypes.c_uint32),
        ("dmPelsWidth", ctypes.c_uint32), ("dmPelsHeight", ctypes.c_uint32),
        ("dmDisplayFlags", ctypes.c_uint32), ("dmDisplayFrequency", ctypes.c_uint32),
        ("dmICMMethod", ctypes.c_uint32), ("dmICMIntent", ctypes.c_uint32),
        ("dmMediaType", ctypes.c_uint32), ("dmDitherType", ctypes.c_uint32),
        ("dmReserved1", ctypes.c_uint32), ("dmReserved2", ctypes.c_uint32),
        ("dmPanningWidth", ctypes.c_uint32), ("dmPanningHeight", ctypes.c_uint32),
    ]


def _enum_devices():
    """返回 [(device_name, device_string, attached), ...]"""
    class DISPLAY_DEVICE(ctypes.Structure):
        _fields_ = [("cb", ctypes.c_uint32),
                    ("DeviceName", ctypes.c_wchar * 32),
                    ("DeviceString", ctypes.c_wchar * 128),
                    ("StateFlags", ctypes.c_uint32),
                    ("DeviceID", ctypes.c_wchar * 128),
                    ("DeviceKey", ctypes.c_wchar * 128)]

    out = []
    i = 0
    while True:
        dd = DISPLAY_DEVICE()
        dd.cb = ctypes.sizeof(DISPLAY_DEVICE)
        if not ctypes.windll.user32.EnumDisplayDevicesW(None, i, ctypes.byref(dd), 0):
            break
        out.append((dd.DeviceName, dd.DeviceString, bool(dd.StateFlags & 0x1)))
        i += 1
    return out


def find_vdd_device():
    """找 VDD 的显示设备名，比如 \\.\\DISPLAY9。"""
    for name, desc, attached in _enum_devices():
        if "virtual display driver" in desc.lower() and attached:
            return name
    return None


_CDS_ERR = {
    0: "成功", 1: "需要重启",
    -1: "Windows 或显示驱动拒绝切换",
    -2: "该分辨率不支持",
    -3: "显示驱动未更新",
    -4: "标志无效",
    -5: "参数无效",
}


def _cds_err(code):
    return "%s (ret=%d)" % (_CDS_ERR.get(code, "未知错误"), code)


def process_integrity_level():
    """读取实际进程完整性；管理员组成员身份不等于可以修改显示设置。"""
    from ctypes import wintypes as wt
    adv = ctypes.WinDLL("advapi32", use_last_error=True)
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.GetCurrentProcess.restype = wt.HANDLE
    kernel.CloseHandle.argtypes = [wt.HANDLE]
    adv.OpenProcessToken.argtypes = [wt.HANDLE, wt.DWORD, ctypes.POINTER(wt.HANDLE)]
    adv.GetTokenInformation.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p,
                                        wt.DWORD, ctypes.POINTER(wt.DWORD)]
    adv.GetSidSubAuthorityCount.argtypes = [ctypes.c_void_p]
    adv.GetSidSubAuthorityCount.restype = ctypes.POINTER(ctypes.c_ubyte)
    adv.GetSidSubAuthority.argtypes = [ctypes.c_void_p, wt.DWORD]
    adv.GetSidSubAuthority.restype = ctypes.POINTER(wt.DWORD)
    token = wt.HANDLE()
    if not adv.OpenProcessToken(kernel.GetCurrentProcess(), 8, ctypes.byref(token)):
        return None
    try:
        needed = wt.DWORD()
        adv.GetTokenInformation(token, 25, None, 0, ctypes.byref(needed))
        if not needed.value:
            return None
        data = ctypes.create_string_buffer(needed.value)
        if not adv.GetTokenInformation(token, 25, data, len(data), ctypes.byref(needed)):
            return None
        sid = ctypes.cast(data, ctypes.POINTER(ctypes.c_void_p))[0]
        count = adv.GetSidSubAuthorityCount(sid)[0]
        return adv.GetSidSubAuthority(sid, count - 1)[0] if count else None
    finally:
        kernel.CloseHandle(token)


def _display_api():
    api = ctypes.WinDLL("user32", use_last_error=True)
    api.EnumDisplaySettingsW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32,
                                         ctypes.POINTER(_DEVMODE)]
    api.EnumDisplaySettingsW.restype = ctypes.c_int
    api.ChangeDisplaySettingsExW.argtypes = [ctypes.c_wchar_p, ctypes.POINTER(_DEVMODE),
                                            ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p]
    api.ChangeDisplaySettingsExW.restype = ctypes.c_long
    return api


def _read_display_mode(api, device, index=-1):
    mode = _DEVMODE()
    mode.dmSize = ctypes.sizeof(mode)
    return mode if api.EnumDisplaySettingsW(device, index, ctypes.byref(mode)) else None


def _resized_vdd_position(current, width, height, neighbors):
    """保留副屏与相邻屏的接边；在主屏左边变宽时，左上角也须向左移。"""
    x, y = current.dmPositionX, current.dmPositionY
    right, bottom = x + current.dmPelsWidth, y + current.dmPelsHeight
    for mon in neighbors:
        if right == mon["left"] and y < mon["top"] + mon["height"] and bottom > mon["top"]:
            x = right - width
        if bottom == mon["top"] and current.dmPositionX < mon["left"] + mon["width"] and right > mon["left"]:
            y = bottom - height
    return x, y


_vdd_mode_lock = threading.Lock()


def set_vdd_resolution(width, height, hz=60, retries=6, delay=0.35):
    """选取驱动支持的模式，并确认 Windows 桌面实际生效后才返回成功。"""
    with _vdd_mode_lock:
        dev = find_vdd_device()
        if dev is None:
            return False, "找不到已连接的虚拟显示器"
        api = _display_api()
        current = _read_display_mode(api, dev)
        if current is None:
            return False, "枚举当前模式失败"
        modes = []
        index = 0
        while True:
            mode = _read_display_mode(api, dev, index)
            if mode is None:
                break
            if (mode.dmPelsWidth, mode.dmPelsHeight) == (width, height):
                modes.append(mode)
            index += 1
        if not modes:
            return False, "虚拟显示驱动未提供 %d×%d 模式" % (width, height)
        has_target_hz = any(m.dmDisplayFrequency == hz for m in modes)
        if ((current.dmPelsWidth, current.dmPelsHeight) == (width, height)
                and (current.dmDisplayFrequency == hz or not has_target_hz)):
            return (True, "已经是 %dx%d @ %dHz" % (width, height, current.dmDisplayFrequency)) if wait_vdd_size(width, height) else (
                False, "显示模式与桌面采集区域尚未同步")
        integrity = process_integrity_level()
        if integrity is not None and integrity < 0x2000:
            return False, ("当前进程为低完整性，Windows 不允许更改分辨率。"
                           "请关闭此窗口，使用桌面「G32 副屏控制台」启动正常安装版。")
        mode = min(modes, key=lambda m: (abs(m.dmDisplayFrequency - hz),
                                         m.dmBitsPerPel != current.dmBitsPerPel))
        neighbors = [m for m in _enum_monitors_win32()[1:] if m.get("name") != dev]
        mode.dmPositionX, mode.dmPositionY = _resized_vdd_position(current, width, height, neighbors)
        mode.dmFields |= 0x20  # DM_POSITION；保留驱动枚举返回的其余有效字段。
        for attempt in range(max(1, retries)):
            result = api.ChangeDisplaySettingsExW(dev, ctypes.byref(mode), None, 2, None)
            if result == 0:
                result = api.ChangeDisplaySettingsExW(dev, ctypes.byref(mode), None, 1, None)
                if result == 0:
                    if wait_vdd_size(width, height, 3.5):
                        return True, "已确认 %d×%d @ %dHz" % (width, height, mode.dmDisplayFrequency)
                    return False, "Windows 接受请求，但桌面未变为 %d×%d" % (width, height)
            if result != -1 or attempt == max(1, retries) - 1:
                return False, _cds_err(result)
            time.sleep(delay)
        return False, "切换未完成"


_PS_SETRES = r'''
$code = @"
using System;
using System.Runtime.InteropServices;
public class G32Disp {
    [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)]
    public struct DEVMODE {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst=32)] public string dmDeviceName;
        public ushort dmSpecVersion, dmDriverVersion, dmSize, dmDriverExtra;
        public uint dmFields;
        public int dmPositionX, dmPositionY;
        public uint dmDisplayOrientation, dmDisplayFixedOutput;
        public short dmColor, dmDuplex, dmYResolution, dmTTOption, dmCollate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst=32)] public string dmFormName;
        public ushort dmLogPixels;
        public uint dmBitsPerPel, dmPelsWidth, dmPelsHeight, dmDisplayFlags, dmDisplayFrequency;
        public uint dmICMMethod, dmICMIntent, dmMediaType, dmDitherType, dmReserved1, dmReserved2, dmPanningWidth, dmPanningHeight;
    }
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern int EnumDisplaySettings(string dev, int mode, ref DEVMODE dm);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern int ChangeDisplaySettingsEx(string dev, ref DEVMODE dm, IntPtr hwnd, uint flags, IntPtr param);
}
"@
Add-Type -TypeDefinition $code -ErrorAction Stop
$dev = '__DEV__'
$dm = New-Object G32Disp+DEVMODE
$dm.dmSize = [System.Runtime.InteropServices.Marshal]::SizeOf($dm)
if ([G32Disp]::EnumDisplaySettings($dev, -1, [ref]$dm) -eq 0) { Write-Output 'ERR:enum'; exit }
if ($dm.dmPelsWidth -eq __W__ -and $dm.dmPelsHeight -eq __H__) { Write-Output 'OK:already'; exit }
$dm.dmPelsWidth = __W__
$dm.dmPelsHeight = __H__
$dm.dmDisplayFrequency = __HZ__
$dm.dmFields = 0x00080000 -bor 0x00100000 -bor 0x00400000
$t = [G32Disp]::ChangeDisplaySettingsEx($dev, [ref]$dm, [IntPtr]::Zero, 0x02, [IntPtr]::Zero)
if ($t -ne 0) { Write-Output ('ERR:test=' + $t); exit }
$u = [G32Disp]::ChangeDisplaySettingsEx($dev, [ref]$dm, [IntPtr]::Zero, 0x01, [IntPtr]::Zero)
if ($u -ne 0) { Write-Output ('ERR:upd=' + $u); exit }
Write-Output 'OK:done'
'''


def _set_vdd_via_powershell(width, height, hz=60, timeout=90):
    """用 PowerShell 改分辨率（ctypes 走不通时的兜底）。

    用 -EncodedCommand 传脚本，不写临时文件 —— 某些受限环境写 TEMP 会失败。
    """
    dev = find_vdd_device()
    if dev is None:
        return False, "找不到已连接的虚拟显示器"
    if not sys.platform.startswith("win"):
        return False, "仅 Windows"

    script = (_PS_SETRES
              .replace("__DEV__", dev.replace("'", "''"))
              .replace("__W__", str(int(width)))
              .replace("__H__", str(int(height)))
              .replace("__HZ__", str(int(hz))))

    try:
        import base64
        enc = base64.b64encode(script.encode("utf-16-le")).decode("ascii")
        flags = 0x08000000  # CREATE_NO_WINDOW
        p = subprocess.run(
            ["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass",
             "-EncodedCommand", enc],
            capture_output=True, text=True, timeout=timeout,
            creationflags=flags, encoding="utf-8", errors="replace")
        out = ((p.stdout or "") + (p.stderr or "")).strip()
        if "OK:done" in out:
            return True, "已切换到 %d×%d @ %dHz" % (width, height, hz)
        if "OK:already" in out:
            return True, "已经是 %dx%d" % (width, height)
        if "ERR:" in out:
            return False, "切换失败: %s" % out[out.index("ERR:"):][:80]
        return False, "PowerShell 无有效输出"
    except Exception as e:
        return False, "PowerShell 调用失败: %s" % e


# ---------- bettercam 单例清理 ----------
def wait_vdd_size(width, height, timeout=3.0):
    """等虚拟屏真的变成指定分辨率。

    ChangeDisplaySettingsEx 返回 SUCCESS 只代表请求被接受，
    实际生效有几十到几百毫秒延迟。抢跑会采到旧尺寸的画面。
    """
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        _idx, mon = find_virtual_screen(width, height, strict=True)
        if mon is not None:
            return True
        time.sleep(0.1)
    return find_virtual_screen(width, height, strict=True)[1] is not None


def _enum_monitors_win32():
    """用 Win32 EnumDisplayMonitors 枚举显示器（不依赖 mss）。

    返回 mss 风格的列表：[{"left","top","width","height"}, ...]，0 号是全集。
    """
    import ctypes as _ct
    import ctypes.wintypes as wt

    user32 = _ct.windll.user32
    user32.SetProcessDPIAware()

    class MONITORINFOEXW(_ct.Structure):
        _fields_ = [
            ("cbSize", _ct.c_uint32),
            ("rcMonitor", wt.RECT),
            ("rcWork", wt.RECT),
            ("dwFlags", _ct.c_uint32),
            ("szDevice", _ct.c_wchar * 32),
        ]

    out = []
    proc = _ct.WINFUNCTYPE(_ct.c_int, _ct.c_void_p, _ct.c_void_p,
                           _ct.POINTER(wt.RECT), _ct.c_ssize_t)
    user32.GetMonitorInfoW.argtypes = [_ct.c_void_p, _ct.POINTER(MONITORINFOEXW)]
    user32.GetMonitorInfoW.restype = _ct.c_int

    def cb(hmon, hdc, lprect, data):
        mi = MONITORINFOEXW()
        mi.cbSize = _ct.sizeof(MONITORINFOEXW)
        if user32.GetMonitorInfoW(hmon, _ct.byref(mi)):
            rc = mi.rcMonitor
            out.append({
                "left": rc.left, "top": rc.top,
                "width": rc.right - rc.left,
                "height": rc.bottom - rc.top,
                "name": mi.szDevice,
                "primary": bool(mi.dwFlags & 1),
            })
        return 1

    try:
        user32.EnumDisplayMonitors(None, None, proc(cb), 0)
    except Exception:
        return []

    if not out:
        return []

    left = min(m["left"] for m in out)
    top = min(m["top"] for m in out)
    right = max(m["left"] + m["width"] for m in out)
    bottom = max(m["top"] + m["height"] for m in out)
    return [{"left": left, "top": top,
             "width": right - left, "height": bottom - top}] + out


def list_monitors():
    """统一的显示器列表。优先 mss，没有就用 Win32。"""
    if mss is not None:
        try:
            with mss.mss() as sct:
                return list(sct.monitors)
        except Exception:
            pass
    return _enum_monitors_win32()


def find_virtual_screen(target_w, target_h, strict=False):
    """按 VDD 设备身份定位，再映射到采集列表；不拿同尺寸物理屏冒充。"""
    dev = find_vdd_device()
    named = next((m for m in _enum_monitors_win32()[1:] if m.get("name") == dev), None)
    if named is None:
        return None, None
    if strict and (named["width"], named["height"]) != (target_w, target_h):
        return None, None
    mons = list_monitors()
    keys = ("left", "top", "width", "height")
    for index, mon in enumerate(mons[1:], 1):
        if all(mon[k] == named[k] for k in keys):
            return index, mon
    return None, None


def _bc_factory():
    """拿到 bettercam 的单例工厂（它持有 _camera_instances 缓存）。"""
    if bettercam is None:
        return None
    try:
        mod = __import__("bettercam", fromlist=["x"])
        for name in dir(mod):
            obj = getattr(mod, name, None)
            if hasattr(obj, "_camera_instances"):
                return obj
    except Exception:
        pass
    return None


def _evict_bettercam(device_idx=0, output_idx=None, target=None):
    """从 bettercam 缓存里移除条目。

    bettercam 用 WeakValueDictionary 缓存 (device, output) -> camera，
    release() 后对象若还被别处引用，缓存不失效，下次 create 原样返回
    旧实例 —— 分辨率还是老的。切换 VDD 分辨率后重新采集会拿到错误
    尺寸的画面（表现为拉伸）。

    target 不为 None 时只移除身份完全相同的那个对象，
    避免误删正在被使用的实例。
    """
    factory = _bc_factory()
    if factory is None:
        return
    try:
        for k in [k for k in list(factory._camera_instances.keys())
                  if k[0] == device_idx and (output_idx is None or k[1] == output_idx)]:
            entry = factory._camera_instances.get(k)
            if target is not None and entry is not target:
                continue
            try:
                factory._camera_instances.pop(k, None)
            except Exception:
                pass
    except Exception:
        pass


# ---------- 抓屏后端 ----------
class DesktopCapture:
    """统一抓屏封装。

    优先 bettercam（DXGI Desktop Duplication，GPU 纹理直拷）：
      - grab() 是非阻塞的，桌面没变化时返回 None，耗时 ~0.05 ms
      - 桌面有变化时才真正拷一份，2560x1440 约 4 ms
    回退 mss（GDI BitBlt），它每帧都要全量拷贝，且固定开销约 20 ms。

    grab() 返回 None 表示桌面和光标均未更新。仅光标移动也会出新帧。
    返回缓冲仅供当前采集线程消费；下一次 grab() 可以复用它。
    """

    def __init__(self, monitor_index, log):
        self.log = log
        self.kind = "?"
        self.w = 0
        self.h = 0
        self._cam = None
        self._sct = None
        self._mon = None
        self._monitor_index = monitor_index
        self.left = 0
        self.top = 0
        self._cursor_cache = {}
        self.want_cursor = True
        self._desktop = None
        self._cursor_state = None
        self._cursor_error = None

    def open(self):
        # 1) 首选 DXGI
        if bettercam is not None:
            try:
                # mss 的 1 号是主屏；bettercam 的 output_idx 是 0 基，
                # 传 None 让它自己选主输出。
                out_idx = None if self._monitor_index <= 1 else self._monitor_index - 1
                # 先清掉可能残留的旧实例，否则拿到的是旧分辨率的对象。
                # 这里 target=None 是安全的：调用 open() 时本对象还没有
                # 活跃采集器，别的 capture 若在用会自己持有强引用。
                _evict_bettercam(0, out_idx, target=None)
                cam = bettercam.create(output_color="BGRA", output_idx=out_idx)
                if cam is not None:
                    self._cam = cam
                    self.w = cam.width
                    self.h = cam.height
                    self.kind = "DXGI"
                    # DXGI 不含光标，需要知道这块屏在虚拟桌面里的原点
                    self._locate_region()
                    self.log("抓屏后端: DXGI Desktop Duplication (%dx%d) @(%d,%d)" % (
                        self.w, self.h, self.left, self.top))
                    return
                self.log("DXGI 不可用（可能被 GPU 驱动拒绝），回退 GDI")
            except Exception as e:
                self.log("DXGI 初始化失败: %s，回退 GDI" % e)
                self._cam = None

        # 2) 回退 mss
        if mss is None:
            raise RuntimeError(
                "没有可用的抓屏后端。\n"
                "请安装: python -m pip install bettercam opencv-python-headless\n"
                "或至少: python -m pip install mss")
        sct = mss.mss()
        mons = sct.monitors
        idx = self._monitor_index
        if idx < 1 or idx >= len(mons):
            raise RuntimeError("显示器 %d 不存在（共 %d 个）" % (idx, len(mons) - 1))
        self._sct = sct
        self._mon = mons[idx]
        self.w = self._mon["width"]
        self.h = self._mon["height"]
        self.left = self._mon["left"]
        self.top = self._mon["top"]
        self.kind = "GDI"
        self.log("抓屏后端: GDI BitBlt (%dx%d)" % (self.w, self.h))

    def _locate_region(self):
        """用 mss 找出当前这块屏在虚拟桌面里的 (left, top)。"""
        try:
            for i, mon in enumerate(list_monitors()):
                if i == 0:
                    continue
                if mon["width"] == self.w and mon["height"] == self.h:
                    self.left = mon["left"]
                    self.top = mon["top"]
                    return
        except Exception:
            pass

    def grab(self):
        """Keep owned pixels; refresh the pointer even without a new DXGI frame."""
        if self._cam is not None:
            raw = self._cam.grab()
        else:
            shot = self._sct.grab(self._mon)
            raw = np.frombuffer(shot.bgra, dtype=np.uint8).reshape(shot.height, shot.width, 4)
        fresh = raw is not None
        if fresh:
            # Bettercam BGRA can be a view of its mapped staging surface.
            # Own the pixels and never paint into that borrowed GPU memory.
            self._desktop = np.array(raw, copy=True, order='C')
            self._cursor_cache.pop('restore', None)
            self._cursor_state = None
        if self._desktop is None:
            return None
        try:
            state = _get_cursor_state() if self.want_cursor else (0, 0, 0)
            if state is None:
                raise RuntimeError('GetCursorInfo 暂时失败')
            if not fresh and state == self._cursor_state:
                return None
            # Restore only the old pointer rectangle, not a second full frame.
            previous = self._cursor_cache.pop('restore', None)
            if previous is not None:
                x, y, pixels = previous
                self._desktop[y:y+pixels.shape[0], x:x+pixels.shape[1]] = pixels
            if not compose_cursor(self._desktop, self.left, self.top,
                                  self._cursor_cache, state=state, save_background=True):
                raise RuntimeError('光标位图暂时不可读')
            self._cursor_state = state
            self._cursor_error = None
        except Exception as error:
            self._cursor_state = None  # retry; never disable the cursor forever
            message = str(error)
            if message != self._cursor_error:
                self.log('光标暂未更新，将自动重试: ' + message)
                self._cursor_error = message
        return self._desktop

    def close(self):
        self._desktop = None
        self._cursor_cache.pop('restore', None)
        cam = self._cam
        if cam is not None:
            self._cam = None
            try:
                cam.release()
            except Exception:
                pass
            # 只把「自己释放的这个」从缓存摘掉，别动别人的
            _evict_bettercam(0, None, target=cam)
            del cam
        if self._sct is not None:
            try:
                self._sct.close()
            except Exception:
                pass
            self._sct = None


# ---------- 发送线程 ----------
@dataclass
class JobConfig:
    vid: int = DEFAULT_VID
    pid: int = DEFAULT_PID
    width: int = 480
    height: int = 854
    fmt: str = "rgb565"
    fps: float = 12.0
    chunk: int = 131040
    rotate: int = 0
    keep_aspect: bool = False
    test_pattern: bool = False
    monitor: int = 1
    touch: bool = False
    swap_bytes: bool = False
    with_cursor: bool = False
    fast: bool = False          # True=INTER_LINEAR（极速）, False=INTER_AREA（高质量缩小）
    jpeg_quality: int = 95      # fmt=mjpeg 时的 JPEG 质量（1..95；G32S107 JPEGD 在 Q>=96 QT_Y[0]=1 时纯黑 DC=-1024 会回卷变白）
    jpeg_422: bool = True       # fmt=mjpeg 时启用 4:2:2 高色度采样（匹配板端硬件 YUYV）
    sharpen: bool = True        # 动态微锐化（轻量 3x3 滤波，消除缩放发糊）
    osd: int = 0                # 板端 OSD 位置，0 表示关
    fill: bool = False          # 主屏模式：裁剪铺满 vs 等比加黑边
    source: str = "main"        # "main"=主屏缩放, "virtual"=虚拟屏 1:1
    vdd_index: int = 0          # 虚拟屏在 mss 里的索引（运行时探测）
    source_width: int = 0       # Windows 桌面尺寸，与物理面板尺寸分开
    source_height: int = 0


class Sender(threading.Thread):
    _interp = 0          # 占位，run() 里按 cfg.fast 覆盖

    def __init__(self, cfg: JobConfig, on_log, on_stats, stop_event,
                 on_preview=None, hub_bridge=None):
        super().__init__(daemon=True)
        self.cfg = cfg
        self.log = on_log
        self.stats = on_stats
        self.stop_event = stop_event
        self.on_preview = on_preview
        self.hub_bridge = hub_bridge
        self.music = getattr(hub_bridge, 'music', None)
        self._music_claimed = False
        self._touch_reports = None
        self._hub_clock_at = 0.0
        self._last_frame = None
        self._prev_ts = 0.0
        self.cap_closed = False     # 采集器是否已释放（切换分辨率前要等它）
        self.dev = None
        self.ep_out = None
        self.injector = None
        self._frames = 0
        self._bytes = 0
        self._t0 = 0.0
        self._last_stat = 0.0
        self._last_frames = 0
        self._last_bytes = 0

        self._interp = 0          # 占位
        self._next_deadline = 0.0
        self.cap = None
        self._last_fb = None      # 上一帧已打包好的字节
        self._n_fresh = 0         # 桌面真变了的帧
        self._n_reuse = 0         # 复用上一帧的帧

        self._tx_queue = None     # 抓屏线程 -> 发送线程
        self._tx_thread = None
        self._tx_error = None

    # --- USB ---
    def _open(self):
        backend = get_backend()
        dev = usb.core.find(idVendor=self.cfg.vid, idProduct=self.cfg.pid, backend=backend)
        if dev is None:
            raise RuntimeError(
                "找不到设备 %04x:%04x\n\n"
                "检查：\n"
                "  1. USB 是否插好、板子是否已 usb_display start\n"
                "  2. 设备管理器里 USB Display (Interface 0) 是否正常（没有黄色感叹号）"
                % (self.cfg.vid, self.cfg.pid))
        try:
            cfg = dev.get_active_configuration()
        except Exception:
            dev.set_configuration()
            cfg = dev.get_active_configuration()

        intf = None
        for i in cfg:
            if i.bInterfaceNumber == 0:
                intf = i
                break
        if intf is None:
            raise RuntimeError("Interface 0 不存在")

        ep_out = None
        for e in intf:
            if usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_OUT:
                ep_out = e.bEndpointAddress
                break
        if ep_out is None:
            raise RuntimeError("Interface 0 没有 OUT 端点")

        try:
            if dev.is_kernel_driver_active(0):
                dev.detach_kernel_driver(0)
        except Exception:
            pass
        try:
            usb.util.claim_interface(dev, 0)
        except NotImplementedError:
            raise RuntimeError(
                "Interface 0 无法 claim：WinUSB 驱动没绑上。\n\n"
                "设备管理器里如果显示黄色感叹号（代码 28），\n"
                "用 Zadig 给 USB Display (Interface 0) 装 WinUSB 驱动。")

        self.dev = dev
        self.ep_out = ep_out
        self.log("已连接 %04x:%04x  OUT=0x%02x" % (self.cfg.vid, self.cfg.pid, ep_out))

    def _cmd(self, cmd, val):
        self.dev.write(self.ep_out, bytes((HEAD, T_CMD, cmd & 0xFF, val & 0xFF)), timeout=3000)

    def send_osd(self, mode):
        """运行中实时改板端 OSD 位置，不用断开重连。"""
        if self.dev is None or self.ep_out is None:
            return False
        try:
            self.dev.write(self.ep_out,
                           bytes((HEAD, T_CMD, CMD_OSD, max(0, min(4, int(mode))) & 0xFF)),
                           timeout=2000)
            return True
        except Exception:
            return False

    def _raw(self, off, data):
        n = len(data)
        hdr = bytes((HEAD, T_RAW,
                     (off >> 16) & 0xFF, (off >> 8) & 0xFF, off & 0xFF,
                     (n >> 16) & 0xFF, (n >> 8) & 0xFF, n & 0xFF))
        packet = hdr + data
        if len(packet) % 64 == 0:
            packet += b'\0'
        self._write_packet(packet, timeout=8000)

    def _write_packet(self, packet, timeout=8000):
        if self.dev.write(self.ep_out, packet, timeout=timeout) != len(packet):
            raise OSError("副屏 USB 报文未完整写入")

    def _setup_auto(self):
        from usb_display_stream import AutoStream, supports_auto

        event = getattr(self.hub_bridge, 'video_auto', None)
        supported = (event.wait(2.0) if event is not None else
                     bool(self.hub_bridge is None and _hidapi is not None and
                          supports_auto(_hidapi, self.cfg.vid, self.cfg.pid)))
        if supported:
            speed = getattr(self.dev, 'speed', 0) or 0
            allow_rgb565 = (speed >= 3 or speed == 0)
            self._auto_stream = AutoStream(
                self._write_packet,
                lambda rgb: self._encode_jpeg(rgb[..., ::-1]),
                chunk=self.cfg.chunk,
                allow_rgb565=allow_rgb565,
            )
            if allow_rgb565:
                self.log("AUTO 模式已启用（高速链路：动态 MJPEG + 静止无损局部锐化）")
            else:
                self.log("AUTO 模式已启用（全速保护：保持轻量 MJPEG，避免 819KB 顿挫）")
        else:
            self.cfg.fmt = "mjpeg"
            self.log("未收到 AUTO 能力，使用兼容 MJPEG")

    def _configure(self):
        c = self.cfg
        if c.fmt == "auto":
            self._setup_auto()
        if self.hub_bridge is not None:
            self.hub_bridge.set_rotation(c.rotate)
        self._cmd(CMD_FMT, 4 if c.fmt == "auto" else _FMT_CODES.get(c.fmt, FMT_RGB565))
        self._cmd(CMD_W_HI, (c.width >> 8) & 0xFF)
        self._cmd(CMD_W_LO, c.width & 0xFF)
        self._cmd(CMD_H_HI, (c.height >> 8) & 0xFF)
        self._cmd(CMD_H_LO, c.height & 0xFF)
        self._cmd(CMD_TOUCH_ROT, (0 if c.touch else c.rotate) // 90 & 0x03)
        self._cmd(CMD_OSD, max(0, min(4, int(c.osd))))
        self._cmd(CMD_BLANK, BLANK_ON)
        self.log("已配置 %dx%d %s" % (c.width, c.height, c.fmt))

    # --- 出图 ---
    def _bars(self):
        """生成彩条测试图。返回 BGRA（与抓屏后端一致的通道顺序）。"""
        w, h = self.cfg.width, self.cfg.height
        img = np.zeros((h, w, 4), dtype=np.uint8)
        # BGR 顺序：白 黄 青 绿 洋红 红 蓝 黑（与旧版视觉一致）
        colors = [(255, 255, 255), (0, 255, 255), (255, 255, 0), (0, 255, 0),
                  (255, 0, 255), (0, 0, 255), (255, 0, 0), (0, 0, 0)]
        bw = max(1, w // 8)
        for i, col in enumerate(colors):
            img[:, i * bw:(i + 1) * bw, :3] = col
        img[0:max(1, h // 40), :, :3] = (40, 40, 40)          # 顶部深灰 = 画面正上方
        img[h - max(1, h // 40):h, :, :3] = (0, 0, 160)       # 底部暗红 = 画面正下方
        img[:, :, 3] = 0xFF
        return img

    _CAS_CROSS = (np.array([[0, 1, 0], [1, 1, 1], [0, 1, 0]], dtype=np.uint8)
                  if np is not None else None)
    _SHARP_KERNEL = (np.array([[0.0, -0.08, 0.0],
                               [-0.08, 1.32, -0.08],
                               [0.0, -0.08, 0.0]], dtype=np.float32)
                     if np is not None else None)
    _JPEG_SOFT_BUDGET = 220 * 1024  # 60 FPS 满帧安全码流上限，超标自动微调质量不掉帧

    def _encode_jpeg(self, bgr):
        if cv2 is not None and bgr.ndim == 3 and bgr.shape[2] == 4:
            # 转连续 3 通道 BGR，让 OpenCV SIMD 路径快约 2 倍
            src = cv2.cvtColor(bgr, cv2.COLOR_BGRA2BGR)
        else:
            src = bgr[:, :, :3] if bgr.ndim == 3 and bgr.shape[2] == 4 else bgr
        if (self.cfg.sharpen and cv2 is not None and
                self._SHARP_KERNEL is not None and self._CAS_CROSS is not None):
            # 整数 SIMD 局部 min/max 钳位版无振铃 CAS（~2.8 ms/帧）：
            # 数学上限制锐化结果不越出 3x3 十字邻域 [mn, mx]，彻底消除文字/硬边白边与振铃
            mn = cv2.erode(src, self._CAS_CROSS)
            mx = cv2.dilate(src, self._CAS_CROSS)
            sharp = cv2.filter2D(src, -1, self._SHARP_KERNEL)
            src = cv2.min(cv2.max(sharp, mn), mx)
        # G32S107 硬件 JPEGD 芯片特性：Q>=96 时亮度 DC 量化步长 QT_Y[0]=1，
        # 纯黑块 (Y=0, DC=-1024) 会触发 Huffman DC Category 11 导致硬件累加器回卷成纯白块。
        # 上限锁在 Q95 (QT_Y[0]=2) 可从数学上杜绝 Category 11（max |ΔDC|=1020 < 1024），同时 AC 仍为 1。
        q = max(1, min(95, int(self.cfg.jpeg_quality)))
        use_422 = bool(self.cfg.jpeg_422 and hasattr(cv2, "IMWRITE_JPEG_SAMPLING_FACTOR")
                       and hasattr(cv2, "IMWRITE_JPEG_SAMPLING_FACTOR_422"))
        def _enc(qual):
            params = [int(cv2.IMWRITE_JPEG_QUALITY), int(qual)]
            if use_422:
                params += [int(cv2.IMWRITE_JPEG_SAMPLING_FACTOR),
                           int(cv2.IMWRITE_JPEG_SAMPLING_FACTOR_422)]
            ok, buf = cv2.imencode(".jpg", src, params)
            if not ok:
                raise RuntimeError("JPEG 编码失败")
            return buf.tobytes()

        data = _enc(q)
        # 极端复杂/噪点画面超出 220 KB 时静默小幅降档，稳锁 60 FPS 不丢帧
        if len(data) > self._JPEG_SOFT_BUDGET and q > 92:
            data = _enc(min(q - 4, 94))
            if len(data) > 260 * 1024:
                data = _enc(90)
        if len(data) > JPEG_MAX_BYTES:
            data = _enc(82)
        if len(data) > JPEG_MAX_BYTES:
            raise RuntimeError(
                "JPEG 帧 %d 字节超过板端上限 %d，请降低质量"
                % (len(data), JPEG_MAX_BYTES))
        return data

    def _pack(self, bgra):
        """BGRA -> 目标格式的字节串（mjpeg 时是完整 JPEG 码流）。"""
        self._last_frame = bgra      # 供 UI 预览缩略图使用
        if self.cfg.fmt == "auto":
            # Capture can reuse its backing buffer. The USB thread needs a
            # stable, already-rotated physical raster for dirty comparisons.
            return cv2.cvtColor(bgra, cv2.COLOR_BGRA2RGB)
        if self.cfg.fmt == "mjpeg":
            return self._encode_jpeg(bgra)
        if self.cfg.fmt == "xrgb8888":
            # 内存布局就是 B,G,R,A，直接补 0xFF 即可，几乎零成本
            out = bgra
            if not out.flags.writeable:
                out = out.copy()
            out[:, :, 3] = 0xFF
            return out.tobytes()
        if cv2 is not None:
            # OpenCV 的 SIMD 实现，比 numpy 手算快 12 倍（0.68 ms vs 8.7 ms）
            return cv2.cvtColor(bgra, cv2.COLOR_BGRA2BGR565).tobytes()
        a16 = bgra[:, :, :3].astype(np.uint16)
        return (((a16[:, :, 2] & 0xF8) << 8) |
                ((a16[:, :, 1] & 0xFC) << 3) |
                (a16[:, :, 0] >> 3)).astype(np.uint16).tobytes()

    def _build(self, bgra):
        """把一帧原始 BGRA 处理成要发送的字节。

        铁律：**永远不拉伸画面**。宽高比不匹配时加黑边（letterbox），
        绝不为了填满而变形。这样即使虚拟屏尺寸临时不对，
        最坏情况也只是有黑边，不会出现画面被拉扁/拉长。

        路径：
          1:1 直通   —— 虚拟屏尺寸恰好等于面板、且不需旋转，零处理
          等比缩放   —— 缩放到能完整放下的最大尺寸，居中，四周补黑
        """
        c = self.cfg
        W, H = c.width, c.height
        src_h, src_w = bgra.shape[:2]

        # ---- 1:1 直通：唯一可以跳过全部处理的情况 ----
        if (c.source == "virtual" and src_w == W and src_h == H
                and not c.rotate):
            return self._pack(bgra)

        # ---- 旋转后的有效尺寸 ----
        if c.rotate in (90, 270):
            rot_w, rot_h = src_h, src_w
        else:
            rot_w, rot_h = src_w, src_h

        # ---- 铺满模式：先裁成目标宽高比，再缩放 ----
        # 好处是面板 100% 用上，同样的缩放比例下细节多 3 倍。
        # 坏处是桌面两侧（或上下）被裁掉，所以默认关，由用户勾选。
        if getattr(c, "fill", False) and not c.rotate:
            tgt_ar = W / float(H)
            src_ar = src_w / float(src_h)
            if src_ar > tgt_ar:
                # 源更宽：左右各裁掉一些
                keep_w = int(round(src_h * tgt_ar))
                x0 = max(0, (src_w - keep_w) // 2)
                view = bgra[:, x0:x0 + keep_w]
            else:
                # 源更高：上下各裁掉一些
                keep_h = int(round(src_w / tgt_ar))
                y0 = max(0, (src_h - keep_h) // 2)
                view = bgra[y0:y0 + keep_h, :]
            return self._pack(self._resize(view, W, H))

        # ---- 等比缩放：取能完整放下的最大比例 ----
        sc = min(W / rot_w, H / rot_h)
        dst_rw = max(1, int(round(rot_w * sc)))
        dst_rh = max(1, int(round(rot_h * sc)))

        # 反推「旋转前」的尺寸
        if c.rotate in (90, 270):
            pre_w, pre_h = dst_rh, dst_rw
        else:
            pre_w, pre_h = dst_rw, dst_rh

        small = self._resize(bgra, pre_w, pre_h)
        small = self._rotate(small, c.rotate)

        # 刚好铺满就直接发（常见于虚拟屏尺寸正确时）
        if small.shape[0] == H and small.shape[1] == W:
            return self._pack(small)

        # 否则居中 + 黑边
        canvas = np.zeros((H, W, 4), dtype=np.uint8)
        canvas[:, :, 3] = 0xFF
        ox = max(0, (W - small.shape[1]) // 2)
        oy = max(0, (H - small.shape[0]) // 2)
        canvas[oy:oy + small.shape[0], ox:ox + small.shape[1]] = small
        return self._pack(canvas)

    def _resize(self, img, w, h):
        if img.shape[1] == w and img.shape[0] == h:
            return img
        if cv2 is not None:
            if self.cfg.fast:
                interp = cv2.INTER_LINEAR
            elif w < img.shape[1] or h < img.shape[0]:
                # 缩小场景用 INTER_AREA，抗锯齿且细节最锐利
                interp = cv2.INTER_AREA
            else:
                interp = cv2.INTER_CUBIC
            return cv2.resize(img, (w, h), interpolation=interp)
        im = Image.frombuffer("RGB", (img.shape[1], img.shape[0]),
                              img.tobytes(), "raw", "BGRX", 0, 1)
        im = im.resize((w, h), Image.Resampling.BILINEAR)
        arr = np.asarray(im, dtype=np.uint8)
        return np.dstack((arr[:, :, 2], arr[:, :, 1], arr[:, :, 0],
                          np.full(arr.shape[:2], 255, np.uint8)))

    @staticmethod
    def _rotate(img, deg):
        if deg == 90:
            if cv2 is not None:
                return cv2.rotate(img, cv2.ROTATE_90_CLOCKWISE)
            return np.ascontiguousarray(np.rot90(img, k=-1))
        if deg == 180:
            if cv2 is not None:
                return cv2.rotate(img, cv2.ROTATE_180)
            return np.ascontiguousarray(np.rot90(img, k=2))
        if deg == 270:
            if cv2 is not None:
                return cv2.rotate(img, cv2.ROTATE_90_COUNTERCLOCKWISE)
            return np.ascontiguousarray(np.rot90(img, k=1))
        return img

    def _maybe_preview(self):
        """每 0.6 秒给 UI 发一张缩略图，让用户看到 G32 实际显示什么。"""
        if self.on_preview is None or self._last_frame is None:
            return
        now = time.perf_counter()
        if now - self._prev_ts < 0.6:
            return
        self._prev_ts = now
        try:
            img = self._last_frame
            h, w = img.shape[:2]
            tw = 240
            th = max(1, int(round(h * tw / float(w))))
            if cv2 is not None:
                small = cv2.resize(img[:, :, :3], (tw, th),
                                   interpolation=cv2.INTER_AREA)
                rgb = cv2.cvtColor(small, cv2.COLOR_BGR2RGB)
            else:
                ys = (np.arange(th) * h // th).astype(int)
                xs = (np.arange(tw) * w // tw).astype(int)
                rgb = img[np.ix_(ys, xs)][:, :, 2::-1]
            self.on_preview(rgb)
        except Exception:
            pass

    def _push(self, fb):
        off = 0
        total = len(fb)
        while off < total:
            k = min(self.cfg.chunk, total - off)
            self._raw(off, fb[off:off + k])
            off += k
        self._write_packet(bytes((HEAD, T_PAN)), timeout=3000)

    # --- 发送线程 ---
    def _send_loop(self):
        """独占 USB，只负责把队列里的帧推出去。

        这样 CPU 处理（抓屏/缩放/打包）和 USB 传输可以重叠：
        串行时两者相加 5 + 36 = 41 ms -> 24 fps；
        重叠后取较慢的那个 36 ms -> 27.8 fps，已经超过面板 25 Hz。
        """
        last_sent = None
        last_full_at = 0.0
        auto = getattr(self, '_auto_stream', None)
        while True:
            try:
                fb = self._tx_queue.get(timeout=0.05)
            except queue.Empty:
                if self.stop_event.is_set():
                    break
                continue
            if fb is None:
                break
            try:
                now = time.monotonic()
                # The board advertises protocol v1 over HID first. Older
                # firmware receives no unknown commands and remains compatible.
                if (self.hub_bridge is not None and self.hub_bridge.supported.is_set()
                        and getattr(self.hub_bridge, 'protocol_version', 1) < 2
                        and now - self._hub_clock_at >= 1.0):
                    clock = time.localtime()
                    self._cmd(0x32, self.cfg.rotate // 90 & 0x03)
                    self._cmd(0x33, 1)
                    self._cmd(0x34, clock.tm_hour)
                    self._cmd(0x35, clock.tm_min)
                    self._cmd(0x36, clock.tm_sec)
                    self._hub_clock_at = now
                # Compare with the last COMPLETED transfer, never with an
                # enqueued frame which may have been replaced. PAN-only keeps
                # the stream alive without decoding unchanged video again.
                # A full refresh every 200 ms recovers from a rejected frame
                # and refreshes board diagnostics/overlays without user input.
                if auto is not None:
                    kind, sent = auto.send(fb, now)
                    repeat = kind is None
                else:
                    repeat = last_sent is not None and fb == last_sent and now - last_full_at < 0.2
                    self._push(b'' if repeat else fb)
                    sent = len(fb)
                if self.music is not None:
                    self.music.pump(self.dev, self.ep_out)
                if not repeat and auto is None:
                    last_sent = fb
                    last_full_at = time.monotonic()
            except Exception as e:
                self._tx_error = str(e)
                self.log("发送失败: %s" % e)
                break
            if not repeat:
                self._frames += 1
                self._bytes += sent

    def _enqueue(self, fb):
        """塞进发送队列。队列满时丢掉最旧的一帧，保证低延迟。"""
        try:
            self._tx_queue.put_nowait(fb)
            return
        except queue.Full:
            pass
        try:
            self._tx_queue.get_nowait()
        except queue.Empty:
            pass
        try:
            self._tx_queue.put_nowait(fb)
        except queue.Full:
            pass

    # --- 主循环 ---
    def run(self):
        timer_hi = False
        try:
            # 启用 Windows 1ms 高精度多媒体定时器，避免默认 15.6ms sleep 粒度把 50/60FPS 压到 ~32FPS
            try:
                if ctypes.windll.winmm.timeBeginPeriod(1) == 0:
                    timer_hi = True
            except Exception:
                pass
            # 插值方式：fast=True 极速双线性，fast=False 缩小走 INTER_AREA
            self._interp = cv2.INTER_LINEAR if self.cfg.fast else cv2.INTER_AREA

            if self.music is not None:
                self.music.claim_video()
                self._music_claimed = True
            self._open()
            self._configure()
            if self.cfg.fmt == "auto":
                self.log('AUTO：静止 300 ms 后补 RGB565，局部变化发送矩形')
            elif self.cfg.fmt == "mjpeg":
                sub = "4:2:2" if self.cfg.jpeg_422 else "4:2:0"
                sh = " + CAS 锐化" if self.cfg.sharpen else ""
                ss = ""
                if self.cfg.source == "virtual" and (self.cfg.source_width > 900 or self.cfg.source_height > 900):
                    ss = " + 2× SSAA"
                self.log(f'动态画质引擎：MJPEG {sub} Q{min(95, int(self.cfg.jpeg_quality))}{ss}{sh} · 全量程色彩')
            else:
                self.log('投屏引擎：独立光标刷新，静止画面复用')

            region = None
            if not self.cfg.test_pattern:
                # 采集源选择：
                #   virtual -> 探测虚拟屏（优先精确尺寸匹配）
                #   main    -> 用「显示器」框里的编号
                if self.cfg.source == "virtual":
                    want = (self.cfg.source_width, self.cfg.source_height)
                    if not all(want):
                        want = ((self.cfg.height, self.cfg.width) if self.cfg.rotate in (90, 270)
                                else (self.cfg.width, self.cfg.height))
                    mon_idx, mon = find_virtual_screen(*want, strict=True)
                    if mon is None:
                        raise RuntimeError(
                            "虚拟桌面没有处于 %d×%d，已停止投屏；请重新切换布局。" % want)
                    self.log("虚拟屏: 显示器 %d  %dx%d" % (
                        mon_idx, mon["width"], mon["height"]))
                else:
                    mon_idx = self.cfg.monitor

                self.cap = DesktopCapture(mon_idx, self.log)
                self.cap.open()

                # 采集尺寸必须和期望一致，否则画面会被缩放/加黑边。
                # 虚拟屏模式下这里不一致 = 分辨率没切成功，要明确告警。
                if self.cfg.source == "virtual":
                    need_w, need_h = want
                    if (self.cap.w, self.cap.h) != (need_w, need_h):
                        raise RuntimeError("采集区域尚未更新：%dx%d，期望 %dx%d；已停止投屏。" % (
                            self.cap.w, self.cap.h, need_w, need_h))
                region = {"left": self.cap.left, "top": self.cap.top,
                          "width": self.cap.w, "height": self.cap.h}
            else:
                # 测试图案：只生成一次，之后每帧直接复用
                self._last_fb = self._pack(self._bars())
                self.log("测试图案 %dx%d %s" % (
                    self.cfg.width, self.cfg.height, self.cfg.fmt))

            if self.cfg.touch:
                if _hidapi is None:
                    self.log("缺 hidapi，触摸注入不可用：pip install hidapi")
                elif not self.cfg.test_pattern and region is not None:
                    if self.hub_bridge is not None:
                        self._touch_reports = queue.SimpleQueue()
                        self.hub_bridge.set_touch_queue(self._touch_reports)
                    self.injector = TouchInjector(
                        self.cfg.vid, self.cfg.pid, region,
                        self.cfg.width, self.cfg.height,
                        self.cfg.rotate, not self.cfg.fill,
                        self.log, self.stop_event, report_queue=self._touch_reports,
                        fill=self.cfg.fill)
                    self.injector.start()

            # 起发送线程：它独占 USB，主线程只负责抓屏+处理
            # One pending frame: the producer replaces stale waiting work.
            # The frame already being written to USB is completed intact.
            self._tx_queue = queue.Queue(maxsize=1)
            self._tx_thread = threading.Thread(target=self._send_loop, daemon=True)
            self._tx_thread.start()

            self._t0 = time.perf_counter()
            self._last_stat = self._t0
            stat_hist = [(self._t0, 0, 0)]
            interval = 1.0 / max(0.1, self.cfg.fps)
            self._next_deadline = time.perf_counter()

            while not self.stop_event.is_set():
                t0 = time.perf_counter()

                if self._tx_error is not None:
                    break

                if self.cfg.test_pattern:
                    fb = self._last_fb
                else:
                    raw = self.cap.grab()
                    if raw is not None:
                        # 桌面真的变了：走完整流水线
                        fb = self._build(raw)
                        self._last_fb = fb
                        self._n_fresh += 1
                        self._maybe_preview()
                    elif self._last_fb is not None:
                        # 桌面没变：直接复用上一次的字节，CPU 几乎零开销
                        fb = self._last_fb
                        self._n_reuse += 1
                    else:
                        time.sleep(0.002)
                        continue

                self._enqueue(fb)

                now = time.perf_counter()
                if now - self._last_stat >= 0.5:
                    cur_f, cur_b = self._frames, self._bytes
                    stat_hist.append((now, cur_f, cur_b))
                    while len(stat_hist) > 2 and now - stat_hist[0][0] > 1.25:
                        stat_hist.pop(0)
                    t_old, f_old, b_old = stat_hist[0]
                    dt = max(1e-3, now - t_old)
                    df = cur_f - f_old
                    db = cur_b - b_old
                    self.stats(df / dt, db / dt, cur_f,
                               fresh=self._n_fresh, reuse=self._n_reuse,
                               backend=(self.cap.kind if self.cap else "图案"),
                               fsize=(db // max(1, df)) if df > 0 else (cur_b // max(1, cur_f)))
                    self._last_stat = now
                    self._last_frames = cur_f
                    self._last_bytes = cur_b

                # 用绝对时间基准 + 1ms 混合精确定时：
                # 大部分剩余时间 sleep，最后 ~1.5ms 短让出，彻底消除 Windows 15.6ms 节拍上限。
                self._next_deadline += interval
                wait = self._next_deadline - time.perf_counter()
                if wait > 0.0025:
                    time.sleep(wait - 0.0015)
                if wait > 0:
                    while time.perf_counter() < self._next_deadline and not self.stop_event.is_set():
                        time.sleep(0)
                elif wait < -interval:
                    # 落后超过一整帧，说明追不上了，重新对齐而不是无限追赶
                    self._next_deadline = time.perf_counter()

        except Exception as e:
            self.log("错误: %s" % e)
            if "找不到设备" not in str(e) and "claim" not in str(e):
                self.log(traceback.format_exc())
        finally:
            if timer_hi:
                try:
                    ctypes.windll.winmm.timeEndPeriod(1)
                except Exception:
                    pass
            if self.hub_bridge is not None and self._touch_reports is not None:
                self.hub_bridge.clear_touch_queue(self._touch_reports)
            if self.injector:
                self.stop_event.set()
                self.injector.join(timeout=2.0)
            if self._tx_queue is not None:
                try:
                    self._tx_queue.put_nowait(None)   # 哨兵
                except queue.Full:
                    pass
            if self._tx_thread is not None:
                self._tx_thread.join(timeout=10.0)
                self._tx_thread = None
            if self._tx_error:
                self.log("发送线程异常结束: %s" % self._tx_error)
            if self.cap is not None:
                self.cap.close()
                self.cap = None
            self.cap_closed = True
            if self.dev is not None:
                try:
                    self.dev.write(self.ep_out, bytes((HEAD, T_CMD, CMD_BLANK, BLANK_POWERDOWN)),
                                   timeout=2000)
                except Exception:
                    pass
                try:
                    usb.util.release_interface(self.dev, 0)
                except Exception:
                    pass
                try:
                    usb.util.dispose_resources(self.dev)
                except Exception:
                    pass
            self.log("发送已停止，共 %d 帧" % self._frames)
            if self._music_claimed:
                self.music.release_video()
                self._music_claimed = False
            self.log("共 %d 帧（新画面 %d / 复用 %d）" % (
                self._frames, self._n_fresh, self._n_reuse))
            self.stats(0.0, 0.0, self._frames, done=True)


# ---------- 视觉主题：深邃曜石 × 暖香槟金（Obsidian & Champagne） ----------

class TH:
    BG0 = "#0c1016"
    BG1 = "#090c11"
    BG2 = "#131922"
    BG3 = "#19222e"
    BG4 = "#212c3b"
    BG5 = "#2b394c"
    LINE = "#253243"
    LINE_HI = "#58c4dc"
    LINE_YL = "#d8b46c"
    TXT = "#edf2f7"
    TXT_MID = "#b8c5d4"
    TXT_DIM = "#7f92a6"
    TXT_OFF = "#566778"
    YEL = "#e4c27a"
    YEL_HI = "#f5dc9f"
    YEL_DK = "#9e8146"
    RED = "#e86e5c"
    TEAL = "#58c4dc"
    PAPER = "#e2e8f0"
    INK = "#0e131a"
    F_UI = "Microsoft YaHei UI"
    F_MONO = "Consolas"
    F_DISPLAY = "Bahnschrift"


def chamfer_pts(x0, y0, x1, y1, c=0, corners="rb"):
    return [(x0, y0), (x1, y0), (x1, y1-c), (x1-c, y1), (x0, y1)]


def draw_chamfer(cv, x0, y0, x1, y1, c=0, corners="rb",
                 fill="", outline="", width=1, tags=()):
    return cv.create_polygon(chamfer_pts(x0, y0, x1, y1, c, corners),
        fill=fill, outline=outline, width=width, tags=tags)


def draw_corners(cv, x0, y0, x1, y1, color, size=8, tick=1, tags=()):
    for x, y, dx, dy in ((x0,y0,1,1),(x1,y0,-1,1),(x0,y1,1,-1),(x1,y1,-1,-1)):
        cv.create_line(x+dx*size,y,x,y,x,y+dy*size,fill=color,width=tick,tags=tags)


def draw_ticks(cv, x0, y, x1, color, step=6, length=3, tags=()):
    for x in range(int(x0), int(x1), step):
        cv.create_line(x,y,x,y-length,fill=color,tags=tags)


def draw_icon(c, kind, x, y, size, color):
    """用矢量图形绘制功能徽记，避免图标字体缺字。"""
    u = size / 32
    def line(*p, **kw):
        return c.create_line(*[x+v*u if i%2==0 else y+v*u for i,v in enumerate(p)],
                             fill=color, width=max(2, 2*u), **kw)
    def rect(a,b,d,e,fill=False):
        c.create_rectangle(x+a*u,y+b*u,x+d*u,y+e*u,
                           outline=color,fill=color if fill else '',width=max(2,2*u))
    if kind in ('screen','mirror'):
        rect(-13,-10,9,5)
        line(-2,5,-2,11,-10,11,6,11)
        if kind == 'screen':
            rect(5,-4,15,13,True)
        else:
            line(-7,-5,4,-5,4,0,8,-4,4,-8)
    elif kind in ('portrait','land_rot','land_flat'):
        if kind == 'portrait':
            rect(-8,-14,8,14); line(-3,10,3,10)
        elif kind == 'land_rot':
            rect(-14,-6,14,10); line(-10,-12,9,-12,5,-16); line(9,-12,5,-8)
        else:
            rect(-10,-14,10,14); rect(-7,-4,7,4,True)
    elif kind == 'test':
        for i,h in enumerate((12,18,25,18,12)):
            rect(-14+i*6,12-h,-11+i*6,12,True)
    elif kind == 'advanced':
        for yy,xx in ((-10,5),(0,-6),(10,7)):
            line(-14,yy,14,yy); rect(xx-2,yy-3,xx+2,yy+3,True)
    elif kind == 'repair':
        line(-10,12,10,-8); line(10,-8,14,-7,15,-14,8,-12,10,-8)
        line(-12,9,-8,13)
    elif kind == 'log':
        rect(-11,-14,11,14)
        for yy in (-7,0,7): line(-6,yy,6,yy)
    else:
        c.create_oval(x-size*.4,y-size*.4,x+size*.4,y+size*.4,outline=color,width=2)
        line(-6,0,-1,5,8,-6)


class HudPanel(tk.Frame):
    def __init__(self, parent, index, title, en=""):
        super().__init__(parent, bg=TH.BG2)
        head = tk.Frame(self,bg=TH.BG2)
        head.pack(fill='x',pady=(12,8))
        tk.Label(head,text=' / '+index+'  '+title,font=(TH.F_UI,-16,'bold'),
                 fg=TH.YEL,bg=TH.BG2).pack(side='left')
        tk.Label(head,text=en,font=(TH.F_MONO,-10),fg=TH.TXT_DIM,
                 bg=TH.BG2).pack(side='right',padx=10)
        tk.Frame(self,bg=TH.LINE,height=1).pack(fill='x')
        self.body=tk.Frame(self,bg=TH.BG2)
        self.body.pack(fill='both',expand=True,padx=16,pady=12)


class HudButton(tk.Canvas):
    """主菜单功能牌：双层错位边框、几何徽记、选中黄条。"""
    def __init__(self,parent,title,sub,command,height=106,cut=12,
                 accent=TH.YEL,big=False,icon='screen',compact=False):
        super().__init__(parent,bg=TH.BG0,highlightthickness=0,bd=0,
                         width=120,height=height,cursor='hand2',takefocus=True)
        self._title,self._sub,self._cmd=title,sub,command
        self._sel=self._hover=False
        self._icon,self._compact=icon,compact
        self.bind('<Button-1>',self._activate)
        self.bind('<Return>',self._activate)
        self.bind('<space>',self._activate)
        for ev,on in (('<Enter>',True),('<Leave>',False),('<FocusIn>',True),('<FocusOut>',False)):
            self.bind(ev,lambda e,on=on:self._highlight(on))
        self.bind('<Configure>',lambda e:self.redraw())

    def _activate(self,e=None):
        self.focus_set()
        self._cmd()
        return 'break'

    def _highlight(self,on):
        self._hover=on
        self.redraw()

    def set_selected(self,on):
        self._sel=bool(on)
        self.redraw()

    def redraw(self):
        self.delete('all')
        w,h=self.winfo_width(),self.winfo_height()
        if w<10 or h<10:return
        paper='#eef0e6' if self._hover else TH.PAPER
        edge=TH.YEL if self._sel or self._hover else '#929b96'
        # 左上斜入，右下切口；双层边缘模仿主菜单的悬浮功能牌。
        self.create_polygon(13,3,w-5,3,w-5,h-14,w-17,h-4,3,h-4,3,15,
                            fill='',outline=edge,width=1)
        self.create_polygon(18,8,w-10,8,w-10,h-18,w-21,h-10,9,h-10,9,20,
                            fill=paper,outline=edge,width=2 if self._sel else 1)
        for xx in range(w-49,w-17,5):
            self.create_line(xx,12,xx-12,24,fill='#c0c6bf')
        if self._sel:
            self.create_rectangle(10,h-16,w-22,h-10,fill=TH.YEL,outline='')
            self.create_polygon(0,h/2-7,0,h/2+7,7,h/2,fill=TH.YEL)
        if self._compact:
            draw_icon(self,self._icon,w/2,34,27,TH.INK)
            self.create_text(w/2,65,text=self._title,font=(TH.F_UI,-14,'bold'),fill=TH.INK)
            self.create_text(w/2,83,text=self._sub,font=(TH.F_MONO,-9),fill='#59625d')
        else:
            draw_icon(self,self._icon,45,h/2-5,36,TH.INK)
            self.create_text(79,h/2-12,text=self._title,anchor='w',font=(TH.F_UI,-20,'bold'),fill=TH.INK)
            self.create_text(80,h/2+15,text=self._sub,anchor='w',font=(TH.F_MONO,-10),fill='#59625d')
        if self._sel:
            self.create_text(w-25,23,text='◆',font=(TH.F_UI,-11),fill=TH.INK)


class HudChip(tk.Canvas):
    def __init__(self,parent,text,command,width=48,height=30,cut=0):
        super().__init__(parent,bg=parent.cget('bg'),highlightthickness=0,bd=0,
                         width=width,height=height,cursor='hand2',takefocus=True)
        self._text,self._cmd=text,command
        self._sel=self._hover=False
        self.bind('<Button-1>',lambda e:self._activate())
        self.bind('<Return>',lambda e:self._activate())
        self.bind('<space>',lambda e:self._activate())
        for ev,on in (('<Enter>',True),('<Leave>',False),('<FocusIn>',True),('<FocusOut>',False)):
            self.bind(ev,lambda e,on=on:self._highlight(on))
        self.bind('<Configure>',lambda e:self.redraw())

    def _activate(self):
        self.focus_set(); self._cmd()
        return 'break'

    def _highlight(self,on):
        self._hover=on; self.redraw()

    def set_selected(self,on):
        self._sel=on; self.redraw()

    def redraw(self):
        self.delete('all'); w,h=self.winfo_width(),self.winfo_height()
        fill=TH.YEL if self._sel else (TH.BG4 if self._hover else TH.BG2)
        self.create_rectangle(1,1,w-2,h-2,fill=fill,outline=TH.YEL if self._hover or self._sel else TH.LINE_HI)
        self.create_text(w/2,h/2,text=self._text,font=(TH.F_UI,-12),fill=TH.INK if self._sel else TH.TXT)


class HudToggle(HudChip):
    def __init__(self,parent,text,var,width=150,height=30):
        self.var=var
        super().__init__(parent,text,self._toggle,width,height)
        self.var.trace_add('write',lambda *args:self.sync())
        self.sync()

    def _toggle(self):
        self.var.set(not self.var.get())

    def sync(self):
        self.set_selected(bool(self.var.get()))


class PulseDot(tk.Canvas):
    def __init__(self,parent,size=14,bg=TH.BG1):
        super().__init__(parent,bg=bg,highlightthickness=0,width=size,height=size)
        self._size=size
        self.set_color(TH.TXT_DIM)

    def set_color(self,color,animated=False):
        self.delete('all')
        n=self._size/2
        self.create_polygon(n,2,self._size-2,n,n,self._size-2,2,n,fill=color)



def setup_style(root):
    """把 ttk 拉到 clam 再统一改色（默认 vista 主题颜色写死，改不动）。"""
    root.option_add("*TCombobox*Listbox.background", TH.BG3)
    root.option_add("*TCombobox*Listbox.foreground", TH.TXT)
    root.option_add("*TCombobox*Listbox.selectBackground", TH.YEL)
    root.option_add("*TCombobox*Listbox.selectForeground", TH.BG0)
    root.option_add("*TCombobox*Listbox.font", (TH.F_MONO, -13))

    st = ttk.Style(root)
    try:
        st.theme_use("clam")
    except Exception:
        pass

    st.configure("TFrame", background=TH.BG2)
    st.configure("TLabel", background=TH.BG2, foreground=TH.TXT)

    st.configure("TCombobox",
                 fieldbackground=TH.BG3, background=TH.BG3,
                 foreground=TH.TXT, arrowcolor=TH.YEL,
                 bordercolor=TH.LINE, lightcolor=TH.LINE, darkcolor=TH.LINE,
                 relief="flat", padding=3)
    st.map("TCombobox",
           fieldbackground=[("readonly", TH.BG3)],
           foreground=[("readonly", TH.TXT)],
           bordercolor=[("focus", TH.YEL), ("active", TH.LINE_YL)],
           arrowcolor=[("active", TH.YEL_HI)])

    st.configure("TScrollbar",
                 background=TH.BG3, troughcolor=TH.BG1,
                 bordercolor=TH.BG1, arrowcolor=TH.TXT_DIM,
                 lightcolor=TH.BG3, darkcolor=TH.BG3, relief="flat", width=9)
    st.map("TScrollbar", background=[("active", TH.LINE_YL)])


def tech_entry(parent, var, width=8):
    """等宽数值输入框，带斜切外框。"""
    box = tk.Frame(parent, bg=TH.LINE, highlightthickness=0)
    e = tk.Entry(box, textvariable=var, width=width,
                 font=(TH.F_MONO, -14), bg=TH.BG3, fg=TH.TXT,
                 insertbackground=TH.YEL, relief="flat", bd=0,
                 highlightthickness=1, highlightbackground=TH.BG3,
                 highlightcolor=TH.YEL)
    e.pack(padx=1, pady=1)
    return box


# ---------- 界面 ----------
def _bundle_dir():
    """Read-only bundled assets directory (supports PyInstaller --onefile _MEIPASS)."""
    return getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(__file__)))


def _app_dir():
    """Directory where the executable or main script lives."""
    if getattr(sys, "frozen", False):
        return os.path.dirname(os.path.abspath(sys.executable))
    return os.path.dirname(os.path.abspath(__file__))


class App:
    """任务导向的界面。

    设计原则：用户不需要知道什么是 chunk、什么是 RGB565。
    只呈现三件事：选模式 → 选方向 → 点开始。
    所有底层参数折叠进「高级设置」。
    """

    MODES = (
        ("screen", "副屏模式", "拖窗口到虚拟屏\n逐像素清晰"),
        ("mirror", "全屏镜像", "缩小整个桌面\n看全局但字小"),
        ("test",   "测试图案", "彩条画面\n验证链路"),
    )

    def __init__(self, root: tk.Tk):
        self.root = root
        root.title("THE HUB · 副屏控制台 V3")
        root.geometry("1440x810")
        root.minsize(1120, 630)
        icon = os.path.join(_bundle_dir(), 'app.ico')
        if not os.path.isfile(icon):
            icon = os.path.join(_app_dir(), 'app.ico')
        if os.path.isfile(icon):
            try:
                root.iconbitmap(icon)
            except tk.TclError:
                pass
        setup_style(root)

        self.q = queue.Queue()
        self.stop_event = threading.Event()
        self.sender = None
        self._running = False
        self._stopping = False
        self._switching = False
        self._adv_open = False

        # ---- 底层参数（高级设置里才看得到）----
        self.v_vid = tk.StringVar(value="A108")
        self.v_pid = tk.StringVar(value="AD13")
        self.v_w = tk.StringVar(value="480")
        self.v_h = tk.StringVar(value="854")
        self.v_fmt = tk.StringVar(value="mjpeg")
        self.v_quality = tk.StringVar(value="95")
        self.v_fps = tk.StringVar(value="60")
        self.v_chunk = tk.StringVar(value="131040")
        self.v_rotate = tk.StringVar(value="0")
        self._land_rot_deg = 90
        self.v_rot = tk.BooleanVar(value=False)
        self._preview_photo = None
        self._last_prev_rgb = None
        self.v_monitor = tk.StringVar(value="1")
        self.v_aspect = tk.BooleanVar(value=False)
        self.v_test = tk.BooleanVar(value=False)   # 默认关！
        self.v_touch = tk.BooleanVar(value=False)
        self.v_swap = tk.BooleanVar(value=False)
        self.v_fast = tk.BooleanVar(value=False)
        self.v_fill = tk.BooleanVar(value=False)   # 主屏镜像时裁剪铺满
        self.v_jpeg422 = tk.BooleanVar(value=True) # 4:2:2 硬件 YUYV 高色度
        self.v_sharpen = tk.BooleanVar(value=True) # 无振铃 CAS 自适应锐化
        self.v_ssaa = tk.BooleanVar(value=True)    # 2x 超采样虚拟屏 (1708x960 / 960x1708)
        self.v_source = tk.StringVar(value="virtual")
        self.v_osd = tk.IntVar(value=0)    # 0=关 1=左上 2=右上 3=左下 4=右下

        # ---- 界面状态 ----
        self.v_mode = tk.StringVar(value="screen")
        self.v_orient = tk.StringVar(value="portrait")
        self.v_hint = tk.StringVar(value="")
        self.v_vdd = tk.StringVar(value="检测中…")
        self.v_state = tk.StringVar(value="未启动")
        self.v_stat = tk.StringVar(value="")
        self.v_usb_speed = tk.StringVar(value="检测中…")
        self.v_board_theme = tk.StringVar(value="ANCHOR")
        self.v_board_orb = tk.StringVar(value="显示中")

        self._build()
        self._refresh_ui()
        self.v_osd.set(0)
        self._paint_osd_btns(0)
        from hub_bridge import HubBridge
        self._hub_bridge = HubBridge(
            _hidapi,
            lambda action: self._post(lambda: self._hub_action(action)),
            self.log,
            on_state=lambda k, v: self._post(lambda k=k, v=v: self._on_hub_state(k, v)),
        )
        from hub_music import MusicService
        self._music = MusicService(self.log, get_backend)
        self._music.bridge = self._hub_bridge
        self._hub_bridge.music = self._music
        self._music.start()
        self._hub_bridge.start()
        self._tick()
        root.after(400, self.check_vdd)
        if not self._load_console_state().get("first_run_done", False):
            root.after(950, self._open_onboarding_wizard)

    # ---------- 构建界面 ----------
    def _build(self):
        from anchorage_scene import AnchorageScene
        self.root.configure(bg=TH.BG0)
        self.root.protocol('WM_DELETE_WINDOW', self._close)
        self.v_fps_readout=tk.StringVar(value='—')
        self.v_rate_readout=tk.StringVar(value='—')
        self.v_frame_readout=tk.StringVar(value='—')
        self.v_latest_event=tk.StringVar(value='◆  THE HUB V3 · 等待建立连接')
        self.hub=AnchorageScene(self.root,self,TH)
        self.hub.pack(fill='both',expand=True)
        self.lbl_preview=tk.Label(self.hub,bg=TH.BG1,bd=0)
        self._prev_size=(250,430)
        self._preview_center=(665,345)

        # 参数、日志是独立窗口；主菜单不会因展开而被挤出屏幕。
        self.adv=tk.Toplevel(self.root)
        self.adv.withdraw(); self.adv.title('G32 / 高级设置')
        self.adv.configure(bg=TH.BG0); self.adv.geometry('720x510'); self.adv.minsize(680,490)
        self.adv.transient(self.root)
        self.adv.protocol('WM_DELETE_WINDOW',self._toggle_adv)
        self.adv.bind('<Escape>',lambda e:self._toggle_adv())
        self.adv_open=False
        self._build_adv(self.adv)
        tk.Label(self.adv,text='参数沿用现有行为：停止后修改，再开始投屏。',font=(TH.F_UI,-12),fg=TH.TXT_DIM,bg=TH.BG0).pack(anchor='w',padx=26,pady=15)
        self.log_window=tk.Toplevel(self.root)
        self.log_window.withdraw(); self.log_window.title('G32 / 运行日志')
        self.log_window.geometry('760x420'); self.log_window.configure(bg=TH.BG2)
        self.log_window.transient(self.root)
        self.log_window.protocol('WM_DELETE_WINDOW',self.log_window.withdraw)
        self.log_window.bind('<Escape>',lambda e:self.log_window.withdraw())
        p=HudPanel(self.log_window,'03','运行日志','EVENT LOG')
        p.pack(fill='both',expand=True,padx=12,pady=12)
        self.log_panel=p
        self.logbox=tk.Text(p.body,state='disabled',wrap='word',font=(TH.F_MONO,-13),bg=TH.BG1,fg=TH.TXT_MID,relief='flat',bd=0,padx=14,pady=12,selectbackground=TH.BG5)
        sb=ttk.Scrollbar(p.body,command=self.logbox.yview)
        self.logbox.configure(yscrollcommand=sb.set)
        sb.pack(side='right',fill='y'); self.logbox.pack(fill='both',expand=True)
        self.logbox.tag_configure('ts',foreground=TH.TXT_DIM)
        self.logbox.tag_configure('msg',foreground=TH.TXT)

        self.osd_window=tk.Toplevel(self.root)
        self.osd_window.withdraw()
        self.osd_window.title('G32 / 屏显信息')
        self.osd_window.geometry('440x190')
        self.osd_window.resizable(False,False)
        self.osd_window.configure(bg=TH.BG2)
        self.osd_window.transient(self.root)
        self.osd_window.protocol('WM_DELETE_WINDOW',self.osd_window.withdraw)
        self.osd_window.bind('<Escape>',lambda e:self.osd_window.withdraw())
        p=HudPanel(self.osd_window,'04','屏显信息位置','OSD POSITION')
        p.pack(fill='both',expand=True,padx=12,pady=8)
        self.osd_btns={}
        row=tk.Frame(p.body,bg=TH.BG2);row.pack(anchor='w')
        for mode,title in self.OSD_NAMES.items():
            chip=HudChip(row,title,lambda m=mode:self._set_osd(m),width=64,height=34)
            chip.pack(side='left',padx=4)
            self.osd_btns[mode]=chip
        tk.Label(p.body,text='在副屏画面上显示帧率、CPU 和内存信息。',
                 font=(TH.F_UI,-12),fg=TH.TXT_MID,bg=TH.BG2).pack(anchor='w',pady=(15,0))

    def _small_btn(self,parent,text,command):
        return HudChip(parent,text,command,width=len(text)*12+20,height=30)

    def _paint_run(self):
        self.hub.schedule()

    def _draw_hub(self):
        self.hub.schedule()

    def _toggle_osd(self):
        if self.osd_window.state()=='withdrawn':self._open_dialog(self.osd_window)
        else:self.osd_window.withdraw()

    def _toggle_log(self):
        if self.log_window.state()=='withdrawn':
            self._open_dialog(self.log_window)
        else:self.log_window.withdraw()

    def _open_dialog(self, window):
        window.deiconify()
        self.root.update_idletasks()
        x=self.root.winfo_x()+(self.root.winfo_width()-window.winfo_width())//2
        y=self.root.winfo_y()+(self.root.winfo_height()-window.winfo_height())//2
        window.geometry('+%d+%d' % (max(0,x),max(0,y)))
        window.lift()
        window.focus_set()

    def _close(self):
        self.stop_event.set()
        music = getattr(self, '_music', None)
        if music is not None:
            music.stop.set()
        bridge = getattr(self, '_hub_bridge', None)
        if bridge is not None:
            bridge.stop_event.set()
        self.root.destroy()

    def _toggle_music(self):
        from hub_music import open_music_window
        open_music_window(self)
        self._music.request_page(1)

    def _hub_action(self, action):
        from hub_bridge import perform_action
        try:
            shortcut_path = os.path.join(_app_dir(), 'hub_shortcuts.json')
            if not os.path.isfile(shortcut_path):
                alt = os.path.join(os.path.dirname(self._console_state_path()), 'hub_shortcuts.json')
                if os.path.isfile(alt):
                    shortcut_path = alt
            perform_action(action, shortcut_path, self.log)
        except Exception as exc:
            self.log('THE HUB 快捷操作失败: %s' % exc)

    def _on_hub_state(self, kind, value):
        if kind == "theme":
            label = "AETHER" if value == "steampunk" else "ANCHOR"
            self.v_board_theme.set(label)
            self.log("板端主题已同步：%s" % label)
        elif kind == "orb":
            label = "显示中" if value else "已隐藏"
            self.v_board_orb.set(label)
            self.log("板端悬浮球已同步：%s" % label)

    def _toggle_board_theme(self):
        bridge = getattr(self, "_hub_bridge", None)
        if not bridge or bridge.protocol_version < 2:
            self.log("尚未连接到板端快捷控制，请先确认 USB 已接入。")
            return
        cur = self.v_board_theme.get()
        nxt = "AETHER" if cur != "AETHER" else "ANCHOR"
        bridge.request_theme("steampunk" if nxt == "AETHER" else "anchor")
        self.v_board_theme.set(nxt)
        self.log("已发送板端主题切换：%s" % nxt)

    def _toggle_board_orb(self):
        bridge = getattr(self, "_hub_bridge", None)
        if not bridge or bridge.protocol_version < 2:
            self.log("尚未连接到板端快捷控制，请先确认 USB 已接入。")
            return
        cur_on = (self.v_board_orb.get() != "已隐藏")
        bridge.request_orb("off" if cur_on else "on")
        self.v_board_orb.set("已隐藏" if cur_on else "显示中")
        self.log("已切换板端悬浮球：%s" % ("隐藏" if cur_on else "显示"))

    def _toggle_ssaa(self):
        """主界面实时切换 2× 超采样虚拟屏，点击后立即生效。"""
        nxt = not bool(self.v_ssaa.get())
        self.v_ssaa.set(nxt)
        if nxt:
            base = (854, 480) if self.v_orient.get() == "landscape" else (480, 854)
            hi = (base[0] * 2, base[1] * 2)
            if not (vdd_has_mode(*hi, 60) or vdd_has_mode(*hi, 50)):
                vdd_write_config()
                self.log("已开启 2× 超采样（当前虚拟屏驱动尚未载入 %d×%d，请点一次「修复启用」激活）" % hi)
            else:
                self.log("已开启 2× 超采样（%d×%d @ 60Hz → 480×854）" % hi)
        else:
            self.log("已切换为 1× 原生分辨率虚拟屏")
        self._refresh_ui()
        if self._running:
            self._apply_live()
        elif self.v_source.get() == "virtual" and self.v_mode.get() == "screen":
            threading.Thread(target=self._ensure_vdd_matches, daemon=True).start()

    def _toggle_cas(self):
        """主界面实时切换无振铃 CAS 锐化，下一帧立即生效无需重启投屏。"""
        nxt = not bool(self.v_sharpen.get())
        self.v_sharpen.set(nxt)
        if self.sender is not None:
            self.sender.cfg.sharpen = nxt
        self.log("实时画质：CAS 锐化 → %s（下一帧立即生效）" % ("开启" if nxt else "关闭"))
        self._refresh_ui()

    def _toggle_jpeg422(self):
        """主界面实时切换 4:2:2 YUYV / 4:2:0 NV12 色度编码，下一帧立即生效无需重启。"""
        nxt = not bool(self.v_jpeg422.get())
        self.v_jpeg422.set(nxt)
        if self.sender is not None:
            self.sender.cfg.jpeg_422 = nxt
        self.log("实时画质：色度编码 → %s（下一帧立即生效）" % ("4:2:2 YUYV" if nxt else "4:2:0 NV12"))
        self._refresh_ui()

    def _parse_vid_pid(self):
        try:
            return int(self.v_vid.get(), 16), int(self.v_pid.get(), 16)
        except Exception:
            return 0xA108, 0xAD13

    def _probe_usb_status(self, vid=0xA108, pid=0xAD13):
        """Non-intrusive USB link check (VID/PID + HS/FS speed + WinUSB visibility)."""
        try:
            dev = usb.core.find(idVendor=vid, idProduct=pid, backend=get_backend())
        except Exception as exc:
            return False, "检测异常", str(exc)
        if dev is None:
            return False, "未连接", "未检测到 THE HUB 设备（VID %04X / PID %04X）" % (vid, pid)
        spd = getattr(dev, "speed", 0) or 0
        spd_map = {1: "USB 低速", 2: "USB 1.1 全速", 3: "USB 2.0 高速", 4: "USB 3.0 超速"}
        label = spd_map.get(spd, "USB 已连接")
        try:
            usb.util.dispose_resources(dev)
        except Exception:
            pass
        return True, label, "设备在线 · %s（MS OS 1.0 自动 WinUSB 免驱）" % label

    def _console_state_path(self):
        base = os.environ.get("LOCALAPPDATA") or os.path.dirname(os.path.abspath(__file__))
        return os.path.join(base, "G32_Console", "console_state.json")

    def _load_console_state(self):
        import json
        try:
            with open(self._console_state_path(), "r", encoding="utf-8") as f:
                return json.load(f)
        except Exception:
            return {}

    def _save_console_state(self, **updates):
        import json
        path = self._console_state_path()
        data = self._load_console_state()
        data.update(updates)
        try:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="utf-8") as f:
                json.dump(data, f, ensure_ascii=False, indent=2)
        except Exception:
            pass

    def _install_or_download_vdd(self):
        """优先运行同目录或随包附带的 VDD 安装程序；否则打开官方下载页并给出清晰指引。"""
        import glob, webbrowser
        candidates = []
        for root_dir in (_app_dir(), _bundle_dir()):
            for pat in ("drivers/VDD/*.exe", "drivers/VDD/*.msi", "drivers/VDD/*.bat",
                        "drivers/*.exe", "drivers/*.msi"):
                candidates.extend(glob.glob(os.path.join(root_dir, pat)))
        if candidates:
            installer = candidates[0]
            self.log("正在启动本地虚拟屏驱动安装包：%s" % os.path.basename(installer))
            try:
                os.startfile(installer)
                messagebox.showinfo(
                    "虚拟屏驱动安装中",
                    "已启动本地安装包：%s\n\n"
                    "安装完成后，回到向导点击「修复 / 启用虚拟屏 (VDD)」，\n"
                    "即可自动写入 480×854 / 854×480 分辨率并启用。" % os.path.basename(installer))
                return
            except Exception as exc:
                self.log("启动本地安装包失败：%s" % exc)
        url = "https://github.com/VirtualDrivers/Virtual-Display-Driver/releases"
        try:
            webbrowser.open(url)
        except Exception:
            pass
        messagebox.showinfo(
            "安装虚拟显示器驱动 (Virtual Display Driver)",
            "已为您在浏览器打开官方开源 Virtual Display Driver 下载页：\n"
            "%s\n\n"
            "全新电脑 3 步安装：\n"
            "1. 下载并运行最新版 Virtual.Display.Driver.exe 安装向导；\n"
            "2. 安装完成后，回到本向导点击「修复 / 启用虚拟屏 (VDD)」\n"
            "   （会自动写入 480×854 / 854×480 60Hz 分辨率）；\n"
            "3. 按 Win+P 选择「扩展」，即可使用独立扩展副屏！\n\n"
            "提示：如果暂时不想装虚拟屏，直接点「免驱桌面镜像开始」即可零驱动立刻投屏。" % url)

    def _open_onboarding_wizard(self):
        """首次接入与安装向导：自动诊断运行环境/USB/WinUSB/VDD，并提供一键引导。"""
        old = getattr(self, "_wizard_win", None)
        if old is not None and old.winfo_exists():
            old.deiconify()
            old.lift()
            self._refresh_wizard()
            return

        w = tk.Toplevel(self.root)
        self._wizard_win = w
        w.title("THE HUB V3 · 首次接入与安装向导")
        w.geometry("720x640")
        w.minsize(680, 580)
        w.configure(bg=TH.BG0)
        w.transient(self.root)

        def _finish_wizard():
            if getattr(self, "_wiz_dont_show", None) is not None:
                self._save_console_state(first_run_done=bool(self._wiz_dont_show.get()))
            w.withdraw()

        w.protocol("WM_DELETE_WINDOW", _finish_wizard)
        w.bind("<Escape>", lambda e: _finish_wizard())

        head = tk.Frame(w, bg=TH.BG1, padx=20, pady=12)
        head.pack(fill="x")
        tk.Label(head, text="THE HUB V3 · 首次接入与安装向导",
                 font=(TH.F_UI, -18, "bold"), fg=TH.YEL, bg=TH.BG1).pack(anchor="w")
        tk.Label(head, text="全新电脑免装 Python / 免 Zadig；固件内置 MS OS 1.0 描述符，Win10/11 插线自动免驱。",
                 font=(TH.F_UI, -12), fg=TH.TXT_MID, bg=TH.BG1).pack(anchor="w", pady=(4, 0))

        body = tk.Frame(w, bg=TH.BG0, padx=18, pady=8)
        body.pack(fill="both", expand=True)

        self._wiz_vars = {}
        steps = [
            ("env", "00 · 运行环境自检（免装 Python）",
             "已内置完整 Python 运行时、DXGI/GDI 采集、OpenCV、USB/HID 与音频采集组件，单文件双击即用。"),
            ("usb", "01 · USB 硬件与高速链路（免 Zadig）",
             "插上 USB 2.0/3.0 数据线后自动识别为 USB 2.0 高速（480 Mbps），Win10/11 自动绑定 WinUSB。"),
            ("hid", "02 · 板端快捷控制 & 音频/触摸通道",
             "固件自带标准 HID 触摸与 UAC1 音频，连接后自动校准时间、音量，并支持远程切换双主题与悬浮球。"),
            ("vdd", "03 · 桌面镜像（免驱即用）vs 虚拟扩展副屏 (VDD)",
             "• 「桌面镜像」：无需装任何额外驱动，点下方按钮即可立刻投屏。\n"
             "• 「扩展副屏」：独立副屏桌面 + 精准副屏触摸，首次使用请点下方「下载/安装 VDD」再点「修复/启用」。"),
            ("extra", "04 · 双主题与横屏操作提示",
             "板端内置 ANCHOR（默认）与 AETHER 4.2 实拍双主题；横屏旋转按钮可反复点击在 90° / 270° 之间切换。"),
        ]
        for key, title, desc in steps:
            card = tk.Frame(body, bg=TH.BG2, padx=14, pady=8,
                            highlightthickness=1, highlightbackground=TH.LINE)
            card.pack(fill="x", pady=4)
            top = tk.Frame(card, bg=TH.BG2)
            top.pack(fill="x")
            tk.Label(top, text=title, font=(TH.F_UI, -12, "bold"),
                     fg=TH.TXT, bg=TH.BG2).pack(side="left")
            st_var = tk.StringVar(value="检测中…")
            lbl = tk.Label(top, textvariable=st_var, font=(TH.F_MONO, -11, "bold"),
                           fg=TH.YEL, bg=TH.BG2)
            lbl.pack(side="right")
            tk.Label(card, text=desc, font=(TH.F_UI, -11), fg=TH.TXT_DIM,
                     bg=TH.BG2, justify="left", wraplength=640).pack(anchor="w", pady=(3, 0))
            self._wiz_vars[key] = (st_var, lbl)

        opt = tk.Frame(w, bg=TH.BG0, padx=20, pady=4)
        opt.pack(fill="x")
        self._wiz_dont_show = tk.BooleanVar(value=True)
        tk.Checkbutton(opt, text="下次启动不再自动弹出（随时可点主界面右侧「首次向导」重新打开）",
                       variable=self._wiz_dont_show, bg=TH.BG0, fg=TH.TXT_MID,
                       selectcolor=TH.BG2, activebackground=TH.BG0, activeforeground=TH.YEL,
                       font=(TH.F_UI, -11)).pack(anchor="w")

        foot = tk.Frame(w, bg=TH.BG1, padx=16, pady=10)
        foot.pack(fill="x", side="bottom")
        ttk.Button(foot, text="重新扫描", command=self._refresh_wizard).pack(side="left", padx=(0, 6))
        ttk.Button(foot, text="下载 / 安装 VDD", command=self._install_or_download_vdd).pack(side="left", padx=(0, 6))
        ttk.Button(foot, text="修复 / 启用虚拟屏", command=self.enable_vdd).pack(side="left", padx=(0, 6))
        ttk.Button(foot, text="免驱「桌面镜像」开始",
                   command=lambda: (self._set_mode("mirror"), _finish_wizard())).pack(side="left", padx=(0, 6))
        ttk.Button(foot, text="完成并返回", command=_finish_wizard).pack(side="right")

        self._open_dialog(w)
        self._refresh_wizard()

    def _refresh_wizard(self):
        if not hasattr(self, "_wiz_vars"):
            return
        vid, pid = self._parse_vid_pid()
        def work():
            ok_usb, spd_lbl, _ = self._probe_usb_status(vid, pid)
            idx, mon = find_virtual_screen(0, 0)
            inst, en = vdd_status()
            bridge = getattr(self, "_hub_bridge", None)
            hid_ok = bool(bridge and bridge.protocol_version >= 2)
            cap_tag = "DXGI" if bettercam is not None else ("GDI" if mss is not None else "缺失")
            env_ok = (usb is not None and np is not None and Image is not None and (bettercam is not None or mss is not None))
            def apply():
                self.v_usb_speed.set(spd_lbl)
                if not hasattr(self, "_wiz_vars"):
                    return
                v, l = self._wiz_vars["env"]
                if env_ok:
                    v.set("● 完整就绪 · 采集 %s" % cap_tag); l.configure(fg="#5cd69a")
                else:
                    v.set("○ 缺少依赖：%s" % ",".join(MISSING)); l.configure(fg=TH.RED)

                v, l = self._wiz_vars["usb"]
                if ok_usb:
                    v.set("● 已就绪 · %s" % spd_lbl); l.configure(fg="#5cd69a")
                else:
                    v.set("○ 未检测到设备"); l.configure(fg=TH.RED)

                v, l = self._wiz_vars["hid"]
                if hid_ok:
                    v.set("● 快捷控制在线 (v%d)" % bridge.protocol_version); l.configure(fg="#5cd69a")
                else:
                    v.set("○ 等待 HID 连接"); l.configure(fg=TH.YEL)

                v, l = self._wiz_vars["vdd"]
                if idx is not None and mon is not None:
                    v.set("● 虚拟屏已就绪 (%dx%d)" % (mon["width"], mon["height"])); l.configure(fg="#5cd69a")
                elif inst and not en:
                    v.set("▲ 已安装但被禁用 · 点下方修复"); l.configure(fg=TH.YEL)
                elif inst:
                    v.set("▲ 驱动就绪 · 按 Win+P 选扩展"); l.configure(fg=TH.YEL)
                else:
                    v.set("○ 未装 VDD（点下方下载或用镜像）"); l.configure(fg=TH.TEAL)

                v, l = self._wiz_vars["extra"]
                v.set("● 主题 %s / 浮球 %s" % (self.v_board_theme.get(), self.v_board_orb.get()))
                l.configure(fg=TH.TEAL)
            self._post(apply)
        threading.Thread(target=work, daemon=True).start()

    def _build_adv(self, parent):
        p = HudPanel(parent, "05", "底层参数", "RAW PARAMETERS")
        p.pack(fill="x", padx=12, pady=(6, 0))

        g = tk.Frame(p.body, bg=TH.BG2)
        g.pack(fill="x")

        def field(r, c, label, var, width=8):
            tk.Label(g, text=label, font=(TH.F_UI, -12), bg=TH.BG2,
                     fg=TH.TXT_DIM).grid(row=r, column=c * 2, sticky="e",
                                         padx=(0, 7), pady=4)
            tech_entry(g, var, width).grid(row=r, column=c * 2 + 1,
                                           sticky="w", pady=4)

        field(0, 0, "VID", self.v_vid)
        field(0, 1, "PID", self.v_pid)
        field(1, 0, "宽", self.v_w)
        field(1, 1, "高", self.v_h)
        field(2, 0, "JPEG 质量", self.v_quality)
        field(2, 1, "帧率", self.v_fps)
        field(3, 0, "块大小", self.v_chunk)
        field(3, 1, "显示器", self.v_monitor)

        tk.Label(g, text="格式", font=(TH.F_UI, -12), bg=TH.BG2,
                 fg=TH.TXT_DIM).grid(row=4, column=0, sticky="e",
                                     padx=(0, 7), pady=4)
        ttk.Combobox(g, textvariable=self.v_fmt, width=8, state="readonly",
                     font=(TH.F_MONO, -13),
                     values=("auto", "mjpeg", "rgb565", "xrgb8888")).grid(
            row=4, column=1, sticky="w", pady=4)
        tk.Label(g, text="旋转", font=(TH.F_UI, -12), bg=TH.BG2,
                 fg=TH.TXT_DIM).grid(row=4, column=2, sticky="e",
                                     padx=(14, 7), pady=4)
        ttk.Combobox(g, textvariable=self.v_rotate, width=8, state="readonly",
                     font=(TH.F_MONO, -13),
                     values=("0", "90", "180", "270")).grid(
            row=4, column=3, sticky="w", pady=4)

        # 分隔线 + 刻度
        sep = tk.Canvas(p.body, bg=TH.BG2, highlightthickness=0, bd=0, height=12)
        sep.pack(fill="x", pady=(8, 4))
        sep.configure(height=12)
        sep.bind("<Configure>", lambda _e: (
            sep.delete("all"),
            sep.create_line(0, 6, sep.winfo_width(), 6, fill=TH.LINE, width=1),
            draw_ticks(sep, 0, 6, min(120, sep.winfo_width()), TH.LINE_HI, 6, 3),
        ))

        opts = tk.Frame(p.body, bg=TH.BG2)
        opts.pack(fill="x", anchor="w", pady=(0, 2))
        self.toggles = []
        for text, var in (("触摸注入", self.v_touch),
                          ("保持宽高比", self.v_aspect),
                          ("交换字节", self.v_swap),
                          ("快速缩放", self.v_fast),
                          ("裁剪铺满", self.v_fill)):
            t = HudToggle(opts, text, var, width=len(text) * 14 + 36, height=26)
            t.grid(row=len(self.toggles)//3, column=len(self.toggles)%3, sticky="w", padx=(0, 12), pady=4)
            self.toggles.append(t)


    LOG_H_NORMAL = 3
    LOG_H_COMPACT = 2

    def _toggle_adv(self):
        self.adv_open=not self.adv_open
        if self.adv_open:
            self._open_dialog(self.adv)
        else:self.adv.withdraw()

    # ---------- 模式 / 方向 ----------
    def _apply_live(self):
        """运行中改了模式或方向：自动重启，让改动立刻生效。

        否则用户点完按钮毫无反应，只能自己先停再开，很容易以为是 bug。
        """
        if not self._running:
            return
        self.log("设置已改变，正在重新开始…")
        self._restart()

    def _restart(self):
        self._queue_reconfigure(restart=True)

    def _restart_now(self):
        """释放旧采集器、确认桌面模式后重新开始。"""
        self._queue_reconfigure(restart=True)

    def _queue_reconfigure(self, restart):
        """UI 线程发起；后台只做释放/切模式，完成后回 UI 线程启动。"""
        if self._switching:
            return
        self._switching = True
        old = self.sender
        virtual = self.v_mode.get() == "screen"
        want = self._want_vdd_size()
        if old is not None:
            self.log("切换布局：停止投屏并释放采集器…")
            self.stop()

        def finish(ok, message):
            self._switching = False
            if message:
                self.log(message)
            self.check_vdd()
            if not ok:
                self.v_hint.set(message)
                return
            if restart:
                self.start()

        def work():
            try:
                if old is not None:
                    old.join(timeout=12.0)
                    if old.is_alive() or not old.cap_closed:
                        self._post(lambda: finish(False, "旧投屏尚未完全停止，请稍后重试。"))
                        return
                ok, message = (set_vdd_resolution(*want, 60) if virtual else (True, ""))
            except Exception as exc:
                ok, message = False, "切换失败：%s" % exc
            self._post(lambda ok=ok, message=message: finish(ok, message))

        threading.Thread(target=work, daemon=True).start()

    def _set_mode(self, key):
        if self._switching:
            self.log("正在切换布局，请稍候…")
            return
        if key == self.v_mode.get():
            return
        self.v_mode.set(key)
        if key == "test":
            self.v_test.set(True)
            self.v_source.set("main")
            self.v_fmt.set("rgb565")
            self.v_aspect.set(False)
        elif key == "mirror":
            self.v_test.set(False)
            self.v_source.set("main")
            self.v_fmt.set("mjpeg")
            self.v_aspect.set(True)
        else:
            self.v_test.set(False)
            self.v_source.set("virtual")
            self.v_fmt.set("mjpeg")
            self.v_aspect.set(False)
        self._refresh_ui()

        if key == "screen" or self.sender is not None:
            self._queue_reconfigure(restart=self.sender is not None)

    # 面板物理分辨率，永远不变。方向只影响「虚拟屏怎么排」+「要不要旋转」。
    PANEL_W = 480
    PANEL_H = 854

    # 三种布局的完整定义
    LAYOUT_PRESETS = {
        "portrait":  dict(orient="portrait",  vdd=(480, 854), rotate=0,  vrot=False),
        "land_rot":  dict(orient="landscape", vdd=(854, 480), rotate=90, vrot=True),
        "land_flat": dict(orient="landscape", vdd=(854, 480), rotate=0,  vrot=False),
    }

    LAYOUT_NOTES = {
        "portrait":  "竖屏桌面 · 480 × 854\n窗口拖入虚拟屏，原生比例显示。",
        "land_rot":  "横屏桌面 · 854 × 480\n画面旋转 90°，请将设备横向摆放。",
        "land_flat": "横屏桌面 · 854 × 480\n等比缩入竖屏，上下保留黑边。",
    }

    def _set_layout(self, key):
        """按预设切换布局。横屏旋转支持反复点击在 90° ↔ 270° 之间切换。"""
        if self._switching:
            self.log("正在切换布局，请稍候…")
            return
        p = self.LAYOUT_PRESETS.get(key)
        if p is None:
            return

        if key == "land_rot":
            already_land_rot = (self.v_orient.get() == "landscape"
                                and self.v_rotate.get() in ("90", "270"))
            deg = (270 if self.v_rotate.get() == "90" else 90) if already_land_rot else 90
            self._land_rot_deg = deg
        else:
            deg = p["rotate"]

        self.v_orient.set(p["orient"])
        self.v_rotate.set(str(deg))
        self.v_rot.set(p["vrot"])
        self.v_w.set(str(self.PANEL_W))
        self.v_h.set(str(self.PANEL_H))
        self.v_aspect.set(False)

        if key == "land_rot":
            note = "横屏桌面 · 854 × 480 · 旋转 %d°\n再点「横屏旋转」可切换至 %d°。" % (
                deg, 270 if deg == 90 else 90)
        else:
            note = self.LAYOUT_NOTES[key]
        self.lbl_orient_note.configure(text=note)
        self._refresh_ui()
        self.log("布局：%s" % {
            "portrait": "竖屏摆放",
            "land_rot": "横屏 + 旋转 %d°（再点可切 %d°）" % (deg, 270 if deg == 90 else 90),
            "land_flat": "横屏 不旋转",
        }[key])

        mode = self.v_mode.get()
        if mode == "test":
            return

        self._queue_reconfigure(restart=self.sender is not None)

    # ---------- 板端 OSD ----------
    OSD_NAMES = {0: "关", 1: "左上", 2: "右上", 3: "左下", 4: "右下"}

    def _osd_mode(self):
        try:
            return max(0, min(4, int(self.v_osd.get())))
        except Exception:
            return 0

    def _paint_osd_btns(self, mode):
        for k, b in self.osd_btns.items():
            b.set_selected(k == mode)

    def _set_osd(self, mode):
        """切换板端 OSD。运行中直接下发命令，立刻生效。"""
        self.v_osd.set(mode)
        self._paint_osd_btns(mode)
        if self.sender is not None and self._running:
            ok = self.sender.send_osd(mode)
            self.log("板端 OSD：%s%s" % (
                self.OSD_NAMES.get(mode, "?"), "" if ok else "（下发失败）"))
        elif mode:
            self.log("板端 OSD：%s（开始投屏后生效）" % self.OSD_NAMES.get(mode, "?"))
        else:
            self.log("板端 OSD：关")

    def _relaunch_as_admin(self):
        """以管理员身份重新启动自己。"""
        if sys.platform != "win32":
            return
        try:
            import subprocess as _sp
            if getattr(sys, "frozen", False):
                exe = sys.executable
                params = _sp.list2cmdline(sys.argv[1:])
            else:
                exe = sys.executable
                params = _sp.list2cmdline(sys.argv)
            r = ctypes.windll.shell32.ShellExecuteW(
                None, "runas", exe, params, None, 1)
            if r > 32:
                self.log("正在以管理员身份重启…")
                self.root.after(400, self.root.destroy)
            else:
                self.log("提权被取消（返回 %d）" % r)
        except Exception as e:
            self.log("提权失败：%s" % e)

    def _on_rot_toggle(self):
        """勾选/取消「旋转铺满」。"""
        deg = getattr(self, "_land_rot_deg", 90)
        self.v_rotate.set(str(deg) if self.v_rot.get() else "0")
        self._refresh_ui()
        self.log("画面旋转：%s" % ("%d°（铺满，需把屏幕横过来）" % deg if self.v_rot.get() else "关闭（等比缩放，画面正）"))
        if self._running:
            self._restart_now()

    def _set_orient(self, key):
        """兼容旧调用：转成 layout key。"""
        if key == "portrait":
            return self._set_layout("portrait")
        return self._set_layout("land_rot")

    def _want_vdd_size(self):
        """当前方向与超采样开关需要的虚拟屏分辨率（若驱动尚未注册 2× 模式则平滑回退 1×）。"""
        base = (854, 480) if self.v_orient.get() == "landscape" else (480, 854)
        if getattr(self, "v_ssaa", None) is not None and self.v_ssaa.get():
            hi = (base[0] * 2, base[1] * 2)
            if vdd_has_mode(*hi, 60) or vdd_has_mode(*hi, 50):
                return hi
        return base

    def _ensure_vdd_matches(self):
        """真实桌面尺寸或刷新率不匹配时自动切到目标分辨率 @ 60Hz。"""
        if self.v_mode.get() == "test" or self.v_source.get() != "virtual":
            return True
        base = (854, 480) if self.v_orient.get() == "landscape" else (480, 854)
        want = self._want_vdd_size()
        if getattr(self, "v_ssaa", None) is not None and self.v_ssaa.get() and want == base:
            vdd_write_config()
            self.log("提示：虚拟屏尚未载入 2× 超采样分辨率 (%d×%d)，当前暂用 1×；点一次「修复虚拟屏」即可激活 2× 超采样。" % (base[0] * 2, base[1] * 2))
        cw, ch, chz = vdd_current_mode()
        if (cw, ch) == want and (chz >= 60 or not vdd_has_mode(*want, 60)):
            return True
        ok, message = set_vdd_resolution(*want, 60)
        self.log("虚拟屏 → %d×%d @ 60Hz：%s" % (*want, message))
        if not ok:
            self.v_hint.set(message)
            return False
        self._post(self.check_vdd)
        return find_virtual_screen(*want, strict=True)[1] is not None

    def _refresh_ui(self):
        bridge = getattr(self, '_hub_bridge', None)
        if bridge is not None:
            bridge.set_rotation(int(self.v_rotate.get()))
        mode = self.v_mode.get()
        orient = self.v_orient.get()

        for k, b in self.mode_btns.items():
            b.set_selected(k == mode)

        # 由 orient + rotate 反推当前属于哪种布局
        rot = self.v_rotate.get() in ("90", "270")
        if orient == "portrait":
            cur = "portrait"
        else:
            cur = "land_rot" if rot else "land_flat"

        for k, b in self.orient_btns.items():
            b.set_selected(k == cur)

        if hasattr(self, "lbl_orient_note"):
            ww, wh = self._want_vdd_size()
            if cur == "land_rot":
                deg = int(self.v_rotate.get())
                ss_tag = " · 2×超采样" if ww > 900 else ""
                self.lbl_orient_note.configure(
                    text="横屏桌面 · %d × %d%s · 旋转 %d°\n再点「横屏旋转」可切换至 %d°。" % (
                        ww, wh, ss_tag, deg, 270 if deg == 90 else 90))
            else:
                self.lbl_orient_note.configure(text=self.LAYOUT_NOTES.get(cur, ""))
        if hasattr(self, "hub"):
            self.hub.schedule()

        # 变量可能被代码直接改（比如 _set_mode 里 v_test.set(True)），
        # 自定义 Toggle 不会自己刷新，统一在这里同步一次。
        for t in getattr(self, "toggles", ()):
            t.sync()

        if self._running:
            if mode == "screen":
                self.v_hint.set("正在投屏。把任意窗口拖到「虚拟屏」（显示器 2）上，"
                                "G32 就会显示它。")
            elif mode == "mirror":
                self.v_hint.set("正在投屏。整个桌面缩小后显示，适合看全局。")
            else:
                self.v_hint.set("正在发送彩条。用于验证 USB 链路，不代表实际画面。")
        else:
            if mode == "screen":
                self.v_hint.set("点击「开始投屏」，"
                                "然后把窗口拖到虚拟屏上即可。")
            elif mode == "mirror":
                self.v_hint.set("把整个桌面缩小显示。文字会比较小，"
                                "想要清晰请用「副屏模式」。")
            else:
                self.v_hint.set("只发彩条测试图，不采集桌面。联调排障时用。")

    # ---------- 主操作 ----------
    def _toggle_run(self):
        if self._running:
            self.stop()
        else:
            self.start()

    def _set_running(self, running):
        self._running = running
        self._paint_run()
        if running:
            self.v_state.set("正在投屏")
        else:
            self.v_state.set("未启动")
            self.v_stat.set("")
            for v in (self.v_fps_readout,self.v_rate_readout,self.v_frame_readout):
                v.set("—")
            self._last_prev_rgb = None
            try:
                self.lbl_preview.place_forget()
            except Exception:
                pass
        self._draw_hub()
        self._refresh_ui()

    # ---------- 虚拟屏 ----------
    def check_vdd(self):
        """检测虚拟屏状态与 USB 链路速度。

        以「显示列表里有没有这块屏」为准 —— 这才是用户能否使用它的
        真实判据。设备管理器查询（vdd_status）在某些权限/环境下会失败，
        不能因为查不到设备就断言「驱动不存在」。
        """
        vid, pid = self._parse_vid_pid()
        def work():
            _, spd_lbl, _ = self._probe_usb_status(vid, pid)
            self._post(lambda s=spd_lbl: self.v_usb_speed.set(s))

            # 1) 先看显示列表（最可靠）
            idx, mon = find_virtual_screen(0, 0)

            # 2) 再看设备状态（仅供参考，不作为唯一判据）
            inst, en = vdd_status()

            if idx is not None and mon is not None:
                dev = find_vdd_device()
                freq = ""
                if dev:
                    dm = _DEVMODE()
                    dm.dmSize = ctypes.sizeof(_DEVMODE)
                    if ctypes.windll.user32.EnumDisplaySettingsW(
                            dev, -1, ctypes.byref(dm)):
                        freq = " @ %dHz" % dm.dmDisplayFrequency
                name = dev if dev else "虚拟屏"
                self._set_vdd("就绪    %s    %d × %d%s" % (
                    name, mon["width"], mon["height"], freq))
                return

            # 显示列表里没有，再判断到底是什么原因
            if not inst:
                self._set_vdd("未检测到虚拟显示器驱动 —— 点「修复 / 启用」")
                return
            if not en:
                self._set_vdd("驱动已安装但被禁用 —— 点「修复 / 启用」")
                return
            self._set_vdd("驱动正常，但虚拟屏未接入桌面。"
                          "请按 Win+P → 扩展，或到显示设置里选「扩展这些显示器」")

        threading.Thread(target=work, daemon=True).start()

    def enable_vdd(self):
        """修复虚拟屏：写配置 + 启用驱动。

        这两步都需要管理员权限。如果当前不是管理员，
        会弹出 UAC 让用户确认，而不是静默失败。
        """
        self.v_vdd.set("正在修复…")
        self.log("开始修复虚拟显示器…")

        want = self._want_vdd_size()
        def work():
            admin = is_admin()

            # --- 1) 写配置（优先 60Hz；先直接尝试写，无权限再走提权）---
            ok, msg = vdd_write_config()
            self.log("写入 60Hz 分辨率配置：%s" % ("成功" if ok else msg))

            # --- 2) 启用并重启设备使 60Hz XML 生效 ---
            if admin:
                ok2, out = vdd_enable()
                self.log("启用驱动：%s" % ("成功" if ok2 else "失败"))
                vdd_restart()
            else:
                # 非管理员：一次性提权，同时写入配置并重启驱动
                self.log("需要管理员权限，正在请求提权（请点「是」）…")
                script = (
                    "$ErrorActionPreference='SilentlyContinue'; "
                    "Enable-PnpDevice -InstanceId '%s' -Confirm:$false; "
                    "Start-Sleep -Seconds 2; "
                    "Disable-PnpDevice -InstanceId '%s' -Confirm:$false; "
                    "Start-Sleep -Seconds 1; "
                    "Enable-PnpDevice -InstanceId '%s' -Confirm:$false; "
                    "Start-Sleep -Seconds 3"
                ) % (VDD_INSTANCE_ID, VDD_INSTANCE_ID, VDD_INSTANCE_ID)
                launched = elevated_powershell(script)
                if launched:
                    self.log("已发起提权请求。请在 UAC 窗口点「是」，"
                             "然后等 6 秒自动切换至 60Hz。")
                    time.sleep(5.5)
                else:
                    self.log("提权被取消。")

            time.sleep(1.5)
            # --- 3) 主动把虚拟屏切换到目标分辨率 @ 60Hz ---
            dev = find_vdd_device()
            if dev is not None:
                ok_hz, msg_hz = set_vdd_resolution(*want, 60)
                self.log("应用 60Hz 模式：%s" % msg_hz)
            self._post(self.check_vdd)

            # 给用户明确的下一步
            dev = find_vdd_device()
            if dev is None:
                self.log("如果虚拟屏仍未出现：按 Win+P → 选「扩展这些显示器」。")
            else:
                self.log("虚拟屏已就绪。")

        threading.Thread(target=work, daemon=True).start()

    # ---------- 日志 / 状态 ----------
    def log(self, msg):
        self.q.put(("log", msg))

    def on_stats(self, fps, rate, frames, done=False, fresh=0, reuse=0,
                 backend="", fsize=0):
        self.q.put(("stats", (fps, rate, frames, done, fresh, reuse, backend, fsize)))

    def _post_preview(self, rgb):
        """Sender 线程调用，把缩略图丢进队列。"""
        self._last_prev_rgb = rgb
        self._post(self._show_preview)

    def _show_preview(self):
        rgb=self._last_prev_rgb
        if rgb is None or not self._running:return
        try:
            from PIL import Image as _Img, ImageTk as _ImgTk
            im=_Img.fromarray(rgb)
            bw,bh=self._prev_size
            im.thumbnail((max(1,bw-4),max(1,bh-4)),_Img.Resampling.LANCZOS)
            self._preview_photo=_ImgTk.PhotoImage(im)
            self.lbl_preview.configure(image=self._preview_photo,text='')
            self.lbl_preview.place(x=self._preview_center[0],y=self._preview_center[1],anchor='center')
        except Exception:
            pass

    def _post(self, fn):
        self.q.put(("call", fn))

    def _set_vdd(self, text):
        self.q.put(("vdd", text))

    def _tick(self):
        try:
            while True:
                kind, payload = self.q.get_nowait()
                if kind == "vdd":
                    self.v_vdd.set(payload)
                elif kind == "call":
                    try:
                        payload()
                    except Exception as e:
                        self.log("回调异常: %s" % e)
                elif kind == "log":
                    ts = time.strftime("%H:%M:%S")
                    summary = str(payload).replace('\n', ' ')
                    self.v_latest_event.set(ts + '  /  ' + summary[:48] + ('…' if len(summary)>48 else ''))
                    self.logbox.configure(state="normal")
                    self.logbox.insert("end", "%s " % ts, ("ts",))
                    self.logbox.insert("end", "%s\n" % payload, ("msg",))
                    self.logbox.see("end")
                    self.logbox.configure(state="disabled")
                elif kind == "stats":
                    fps, rate, frames, done, fresh, reuse, backend, fsize = payload
                    if done:
                        # 关键：必须清空，否则 start() 的 early-return 会
                        # 永久挡住下次启动 —— 表现就是"点开始没反应"。
                        self.sender = None
                        self._set_running(False)
                    else:
                        self.v_fps_readout.set("%.1f" % fps)
                        self.v_rate_readout.set(fmt_size(rate))
                        self.v_frame_readout.set(fmt_size(fsize))
                        self.v_stat.set("%.1f fps   %s/s   %s/帧" % (
                            fps, fmt_size(rate), fmt_size(fsize)))
        except queue.Empty:
            pass
        self.root.after(100, self._tick)

    # ---------- 启动 / 停止 ----------
    def _parse(self):
        try:
            cfg = JobConfig(
                vid=int(self.v_vid.get().strip(), 16),
                pid=int(self.v_pid.get().strip(), 16),
                width=int(self.v_w.get()),
                height=int(self.v_h.get()),
                fps=float(self.v_fps.get()),
                chunk=max(512, min(RAW_MAX, int(self.v_chunk.get()))),
                rotate=int(self.v_rotate.get()),
                monitor=int(self.v_monitor.get()),
                fmt=self.v_fmt.get(),
                keep_aspect=self.v_aspect.get(),
                test_pattern=self.v_test.get(),
                touch=self.v_touch.get(),
                swap_bytes=self.v_swap.get(),
                fast=self.v_fast.get(),
                jpeg_quality=int(self.v_quality.get() or 95),
                jpeg_422=bool(self.v_jpeg422.get()),
                sharpen=bool(self.v_sharpen.get()),
                osd=self._osd_mode(),
                fill=bool(self.v_fill.get()),
                source=self.v_source.get(),
                source_width=self._want_vdd_size()[0] if self.v_source.get() == "virtual" else 0,
                source_height=self._want_vdd_size()[1] if self.v_source.get() == "virtual" else 0)
        except ValueError as e:
            messagebox.showerror("参数错误", "高级设置里有数值格式不对：\n%s" % e)
            return None
        if cfg.fmt == "auto":
            cfg.fps = 60.0
        return cfg

    def start(self):
        if self._switching or self.sender is not None:
            return
        if usb is None or np is None or Image is None:
            messagebox.showerror("缺少运行库",
                                 "缺: %s\n\npython -m pip install %s"
                                 % (", ".join(MISSING), " ".join(MISSING)))
            return

        mode = self.v_mode.get()
        if mode == "screen":
            dev = find_vdd_device()
            if dev is None:
                ans = messagebox.askyesnocancel(
                    "虚拟扩展副屏尚未就绪",
                    "当前未检测到虚拟显示器（VDD），无法开启「扩展副屏」。\n\n"
                    "• 点「是」：打开「首次接入与安装向导」（引导安装或修复 VDD）\n"
                    "• 点「否」：立即改用免驱「桌面镜像」模式开始投屏\n"
                    "• 点「取消」：返回主界面")
                if ans is True:
                    self._open_onboarding_wizard()
                elif ans is False:
                    self._set_mode("mirror")
                    self.root.after(150, self.start)
                return

        if not self._ensure_vdd_matches():
            return

        cfg = self._parse()
        if cfg is None:
            return

        self.stop_event.clear()
        self.sender = Sender(cfg, self.log, self.on_stats, self.stop_event,
                             on_preview=self._post_preview, hub_bridge=self._hub_bridge)
        self.sender.start()
        self._post(lambda: self._set_running(True))

    def stop(self):
        """停止投屏。可被任意线程调用 —— 只发信号，不碰 UI。"""
        if self.sender is None:
            return
        self.stop_event.set()


def _selftest():
    """自检：不启动 GUI，直接验证核心逻辑。打包后用 --selftest 调用。"""
    import inspect
    lines = []
    def out(x):
        lines.append(str(x))
        print(x)

    out("=== 函数签名 ===")
    for name in ("set_vdd_resolution", "wait_vdd_size", "find_virtual_screen",
                 "list_monitors", "_enum_monitors_win32", "vdd_status"):
        f = globals().get(name)
        out("  %-22s %s" % (name, inspect.signature(f) if f else "缺失"))

    out("")
    out("=== 模块可用性 ===")
    out("  mss       : %s" % (mss is not None))
    out("  bettercam : %s" % (bettercam is not None))
    out("  cv2       : %s" % (cv2 is not None))
    out("  numpy     : %s" % (numpy_ok() if False else "yes"))

    out("")
    out("=== 显示器列表 ===")
    for i, mon in enumerate(list_monitors()):
        out("  [%d] %dx%d @(%d,%d)" % (i, mon["width"], mon["height"],
                                        mon["left"], mon["top"]))

    out("")
    out("=== 虚拟屏探测 ===")
    idx, mon = find_virtual_screen(0, 0)
    out("  find_virtual_screen(0,0) -> %s  %s" % (
        idx, "%dx%d" % (mon["width"], mon["height"]) if mon else None))

    out("")
    out("=== 进程环境 ===")
    try:
        import ctypes
        k32 = ctypes.windll.kernel32
        u32 = ctypes.windll.user32
        ws = k32.GetProcessWindowStation()
        dt = u32.GetThreadDesktop(k32.GetCurrentThreadId())
        buf = ctypes.create_unicode_buffer(256)
        need = ctypes.c_uint32()
        k32.GetUserObjectInformationW(ws, 2, buf, 512,
                                       ctypes.byref(need))
        out("  窗口站: %s" % buf.value)
        k32.GetUserObjectInformationW(dt, 2, buf, 512,
                                       ctypes.byref(need))
        out("  桌面  : %s" % buf.value)
        out("  管理员: %s" % bool(ctypes.windll.shell32.IsUserAnAdmin()))
        out("  SessionId: %d" % k32.WTSGetActiveConsoleSessionId())
    except Exception as ex:
        out("  诊断失败: %s" % ex)

    out("")
    out("=== PowerShell 兜底单测 ===")
    try:
        okp, msgp = _set_vdd_via_powershell(854, 480, 60)
        out("  兜底切横屏: %s %s" % (okp, msgp))
    except Exception as ex:
        out("  兜底异常: %s" % ex)

    out("")
    out("=== 切换测试 ===")
    ok, msg = set_vdd_resolution(854, 480, 60)
    out("  切横屏: %s %s" % (ok, msg))
    time.sleep(1.5)
    ok2, msg2 = set_vdd_resolution(480, 854, 60)
    out("  切竖屏: %s %s" % (ok2, msg2))

    out("")
    out("=== 布局预设 ===")
    for k, v in App.LAYOUT_PRESETS.items():
        out("  %-10s %s" % (k, v))

    out("")
    out("SELFTEST_DONE")
    return 0


def _check_bundle(out_path):
    """Non-destructive standalone bundle self-check (works in --onefile --windowed)."""
    import json
    bdir = _bundle_dir()
    info = {
        "frozen": bool(getattr(sys, "frozen", False)),
        "executable": sys.executable,
        "bundle_dir": bdir,
        "app_ico_exists": os.path.isfile(os.path.join(bdir, "app.ico")),
        "music_capture_exists": os.path.isfile(os.path.join(bdir, "G32MusicCapture.exe")),
        "modules": {},
    }
    for name in ("anchorage_scene", "hub_bridge", "hub_music", "hub_music_assets",
                 "hub_music_source", "hub_volume", "usb_display_stream",
                 "bettercam", "mss", "cv2", "numpy", "PIL", "usb", "libusb_package", "hid"):
        try:
            __import__(name)
            info["modules"][name] = "ok"
        except Exception as exc:
            info["modules"][name] = "err:%s" % exc
    try:
        dev = usb.core.find(idVendor=0xA108, idProduct=0xAD13, backend=get_backend())
        info["usb_found"] = dev is not None
        info["usb_speed"] = getattr(dev, "speed", None) if dev is not None else None
        if dev is not None:
            usb.util.dispose_resources(dev)
    except Exception as exc:
        info["usb_error"] = str(exc)
    try:
        info["hid_count"] = len(_hidapi.enumerate(0xA108, 0xAD13)) if _hidapi is not None else -1
    except Exception as exc:
        info["hid_error"] = str(exc)
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(info, f, ensure_ascii=False, indent=2)
    return 0


def main():
    for i, a in enumerate(sys.argv):
        if a == "--check-bundle" and i + 1 < len(sys.argv):
            return _check_bundle(sys.argv[i + 1])
    if "--selftest" in sys.argv:
        return _selftest()

    # 命令行切换分辨率（排障 / 脚本用）
    for i, a in enumerate(sys.argv):
        if a == "--setsrc":
            import inspect
            print("=== 打包进去的 set_vdd_resolution ===")
            print(inspect.getsource(set_vdd_resolution))
            return 0
        if a == "--setres" and i + 1 < len(sys.argv):
            spec = sys.argv[i + 1].lower()
            try:
                w, h = spec.split("x")
                ok, msg = set_vdd_resolution(int(w), int(h), 60)
                print("SETRES %s -> %s %s" % (spec, ok, msg))
                return 0 if ok else 1
            except Exception as ex:
                print("SETRES 失败: %s" % ex)
                return 1
    if sys.platform.startswith("win"):
        try:
            ctypes.windll.shcore.SetProcessDpiAwareness(1)
        except Exception:
            pass
    root = tk.Tk()
    App(root)
    root.mainloop()


if __name__ == "__main__":
    main()
