"""Board THE HUB HID bridge; no desktop capture and no display-mode changes.

One HID reader owns the vendor interface. Pointer reports are handed to the
optional TouchInjector, while fixed button IDs are dispatched to the UI queue.
"""
from __future__ import annotations
import ctypes
import json
import os
from pathlib import Path
import queue
import subprocess
import threading
import time
from datetime import datetime, timedelta

HUB_ACTIONS = {5: "volume_down", 6: "volume_up", 7: "play_pause", 8: "previous",
               9: "next", 10: "mute", 11: "files", 12: "notes", 13: "calculator", 14: "custom"}
MEDIA_KEYS = {5: 0xAE, 6: 0xAF, 7: 0xB3, 8: 0xB1, 9: 0xB0, 10: 0xAD}


def decode_report(raw):
    data = bytes(raw)
    if len(data) == 7 and data[0] == 0:
        data = data[1:]
    if len(data) != 6:
        return None, None
    if data[:2] == b"\x80M":
        return "music_ack", int.from_bytes(data[2:], "little")
    if data[0:2] == b"\x80H" and data[4:] == b"G2":
        if data[2] == 0x7F and data[3] in (1, 2, 3):
            return "hello", data[3]
        if data[2] == 0x42 and data[3] < 8:
            return "music_page", data[3]
        if data[2] == 0x43 and data[3] < 4:
            return "music_features", data[3]
        if data[2] == 0x44 and data[3] == 1:
            return "video_auto", True
        if data[2] == 0x45 and data[3] in (0, 1):
            return "theme", ("steampunk" if data[3] == 1 else "anchor")
        if data[2] == 0x46 and data[3] in (0, 1):
            return "orb", (data[3] == 0)
        if data[2] == 0x40 and data[3] <= 100:
            return "volume", data[3]
        if data[2] == 0x41 and data[3] < 60:
            return "clock_ack", data[3]
        return ("action", data[2]) if data[3] == 1 and data[2] in HUB_ACTIONS else (None, None)
    if data[0] in (0, 1) and data[1] == 0:
        return "pointer", data
    return None, None


def control_report(command, a, b, c):
    values = [0xA2, command, a, b, c]
    if any(not isinstance(v, int) or not 0 <= v <= 255 for v in values):
        raise ValueError("Invalid control report")
    checksum = 0x5A
    for value in values:
        checksum ^= value
    return bytes([0, *values, checksum])  # hidapi requires report-ID byte zero


class ClockSync:
    """Sync on each HID connection, then once at the next local 02:00.

    If the PC suspends across the deadline, sync immediately when it resumes.
    Advance the deadline only after the board acknowledges the clock packet.
    """
    def __init__(self):
        self.next_due = None
        self.pending = None

    def due(self, now, mono):
        return ((self.next_due is None or now >= self.next_due) and
                (self.pending is None or mono - self.pending[1] >= 2))

    def sent(self, now, mono):
        self.pending = now, mono

    def acknowledge(self, second):
        if self.pending is None or self.pending[0].second != second:
            return False
        now = self.pending[0]
        due = now.replace(hour=2, minute=0, second=0, microsecond=0)
        self.next_due = due if now < due else due + timedelta(days=1)
        self.pending = None
        return True


class HubBridge(threading.Thread):
    def __init__(self, hid_module, on_action, on_log, vid=0xA108, pid=0xAD13, on_state=None):
        super().__init__(name="G32-Hub-HID", daemon=True)
        self.hid = hid_module
        self.on_action, self.log, self.on_state = on_action, on_log, on_state
        self.vid, self.pid = vid, pid
        self.stop_event = threading.Event()
        self.supported = threading.Event()
        self.video_auto = threading.Event()
        self.protocol_version = 0
        self.active_theme = ""
        self.orb_visible = True
        self.clock = ClockSync()
        self._status_at = 0.0
        self._rotation = 0
        self._volume = None
        self._audio_warned = False
        self._lock = threading.Lock()
        self._touch_queue = None
        self.music = None
        self._music_page_request = None
        self._theme_request = None
        self._orb_request = None

    def request_music_page(self, page):
        if page not in (0, 1, 2):
            raise ValueError('Invalid music page')
        with self._lock:
            self._music_page_request = page

    def request_theme(self, target="toggle"):
        mapping = {"anchor": 0, "endfield": 0, 0: 0,
                   "steampunk": 1, "aether": 1, 1: 1,
                   "toggle": 2, 2: 2}
        if target not in mapping:
            raise ValueError("Invalid theme target")
        with self._lock:
            self._theme_request = mapping[target]

    def request_orb(self, target="toggle"):
        mapping = {"on": 0, True: 0, 0: 0,
                   "off": 1, False: 1, 1: 1,
                   "toggle": 2, 2: 2}
        if target not in mapping:
            raise ValueError("Invalid orb target")
        with self._lock:
            self._orb_request = mapping[target]

    def set_rotation(self, degrees):
        if degrees in (0, 90, 180, 270):
            with self._lock:
                if self._rotation != degrees // 90:
                    self._rotation = degrees // 90
                    self._status_at = 0.0

    def _write_control(self, dev, command, a, b, c):
        report = control_report(command, a, b, c)
        if dev.write(report) != len(report):
            raise OSError("THE HUB HID 控制报文未完整写入")

    def _service(self, dev, now=None, mono=None):
        if self.protocol_version < 2:
            return
        now = datetime.now() if now is None else now
        mono = time.monotonic() if mono is None else mono
        with self._lock:
            page = self._music_page_request
            self._music_page_request = None
            theme_req = self._theme_request
            self._theme_request = None
            orb_req = self._orb_request
            self._orb_request = None
        if page is not None and self.protocol_version >= 3:
            self._write_control(dev, 3, page, 0, 0)
        if theme_req is not None and self.protocol_version >= 2:
            self._write_control(dev, 5, theme_req, 0, 0)
        if orb_req is not None and self.protocol_version >= 2:
            self._write_control(dev, 6, orb_req, 0, 0)
        if self.clock.due(now, mono):
            self._write_control(dev, 1, now.hour, now.minute, now.second)
            self.clock.sent(now, mono)
        if mono - self._status_at >= 1.0:
            level, muted = 255, 255
            try:
                if self._volume is None:
                    from hub_volume import SystemVolume
                    self._volume = SystemVolume()
                level, muted = self._volume.read()
                self._audio_warned = False
            except Exception as exc:
                if not self._audio_warned:
                    self.log("THE HUB 音量读取暂不可用: %s" % exc)
                    self._audio_warned = True
            with self._lock:
                rotation = self._rotation
            self._write_control(dev, 2, level, int(muted), rotation)
            self._status_at = mono

    def _handle(self, kind, payload):
        if kind in ('music_page', 'music_ack', 'music_features'):
            if self.music is not None:
                if kind == 'music_page': self.music.set_page(payload)
                elif kind == 'music_features': self.music.set_features(payload)
                else: self.music.acknowledge(payload)
            return
        if kind == "hello":
            self.protocol_version = payload
            self.supported.set()
        elif kind == "video_auto":
            self.video_auto.set()
        elif kind == "theme":
            self.active_theme = payload
            if self.on_state is not None:
                self.on_state("theme", payload)
        elif kind == "orb":
            self.orb_visible = bool(payload)
            if self.on_state is not None:
                self.on_state("orb", bool(payload))
        elif kind == "clock_ack":
            if self.clock.acknowledge(payload):
                self.log("THE HUB 已校准电脑时间；下次校对：%s" % self.clock.next_due.strftime("%m-%d 02:00"))
        elif kind == "volume":
            if self.protocol_version < 2:
                return
            try:
                if self._volume is None:
                    from hub_volume import SystemVolume
                    self._volume = SystemVolume()
                self._volume.set(payload)
                self._status_at = 0.0
            except Exception as exc:
                self.log("THE HUB 音量设置失败: %s" % exc)
        elif kind == "action":
            self.on_action(payload)
        elif kind == "pointer":
            with self._lock:
                target = self._touch_queue
            if target is not None:
                target.put(payload)

    def set_touch_queue(self, target):
        with self._lock:
            self._touch_queue = target

    def clear_touch_queue(self, target):
        with self._lock:
            if self._touch_queue is target:
                self._touch_queue = None

    def run(self):
        if self.hid is None:
            self.log("板端快捷控制缺少 hidapi；本地主页仍可使用。")
            return
        warned = False
        while not self.stop_event.is_set():
            dev = None
            try:
                candidates = [d for d in self.hid.enumerate(self.vid, self.pid)
                              if d.get("usage_page") in (None, 0, 0xFF00)]
                if not candidates:
                    self.stop_event.wait(1)
                    continue
                dev = self.hid.device()
                dev.open_path(candidates[0]["path"])
                self.log("THE HUB 快捷控制已连接")
                self.clock = ClockSync()
                self._status_at = 0.0
                warned = False
                while not self.stop_event.is_set():
                    self._service(dev)
                    raw = dev.read(8, timeout_ms=100)
                    if not raw:
                        continue
                    kind, payload = decode_report(raw)
                    self._handle(kind, payload)
            except Exception as exc:
                if not warned:
                    self.log("THE HUB HID 等待重连: %s" % exc)
                    warned = True
            finally:
                self.supported.clear()
                self.video_auto.clear()
                if self.music is not None:
                    self.music.disconnected()
                self.protocol_version = 0
                self.clock = ClockSync()
                if dev is not None:
                    try:
                        dev.close()
                    except Exception:
                        pass
                with self._lock:
                    target = self._touch_queue
                if target is not None:
                    target.put(None)  # Cancel a gesture; never synthesize a click.
            self.stop_event.wait(1)


def perform_action(action, config_path, log):
    """Only locally configured executables and fixed multimedia keys are allowed."""
    if action not in HUB_ACTIONS:
        return False
    if action in MEDIA_KEYS:
        vk = MEDIA_KEYS[action]
        # keybd_event is retained for multimedia virtual keys; pair down/up.
        ctypes.windll.user32.keybd_event(vk, 0, 0, 0)
        ctypes.windll.user32.keybd_event(vk, 0, 2, 0)
    else:
        system = Path(os.environ.get("SystemRoot", r"C:\Windows"))
        defaults = {11: [str(system / "explorer.exe")],
                    12: [str(system / "System32/notepad.exe")],
                    13: [str(system / "System32/calc.exe")], 14: None}
        command = defaults[action]
        path = Path(config_path)
        if path.exists():
            config = json.loads(path.read_text(encoding="utf-8-sig"))
            command = config.get(HUB_ACTIONS[action], command)
        if command is None:
            log("APP SLOT 尚未配置，请编辑 hub_shortcuts.json 的 custom 项。")
            return False
        if (not isinstance(command, list) or not command or
                not all(isinstance(item, str) for item in command)):
            raise ValueError("快捷入口必须是 [程序绝对路径, 参数...] 数组")
        executable = Path(os.path.expandvars(command[0]))
        if not executable.is_absolute() or not executable.is_file() or executable.suffix.lower() != ".exe":
            raise ValueError("快捷入口需指向本机已存在的 .exe 文件")
        subprocess.Popen([str(executable), *command[1:]], shell=False,
                         cwd=str(executable.parent))
    log("THE HUB: " + HUB_ACTIONS[action])
    return True
