"""Read-only NetEase 3.x playback-event adapter. No account data or audio URLs.

Elog byte substitution and event names documented by:
https://github.com/344272586-sketch/dsh-pet-qqmusic/blob/main/lib/netease-elog.js
MIT License, Copyright (c) 2026 dsh-pet-qqmusic contributors
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
"""
from __future__ import annotations
import ctypes
import json
import math
import os
from pathlib import Path
import re
import sqlite3
import time

DECODE = bytes((((b >> 4) ^ ((b + 8) & 15)) * 16 + (b >> 6) * 4 + (~(b >> 4) & 3)) & 255 for b in range(256))
NEWLINE = DECODE.index(10)
HEADER = re.compile(r'^\[(\d+):\d+:\d{4}/\d{6}:(\d+):[A-Z]+:[\w.\-]+\(\d+\)\](?:\s+\[([^]]+)\])?')
MAX_READ = 8 * 1024 * 1024
MAX_LINE = 512 * 1024

def track_info(value):
    t = value.get('track', value)
    if not isinstance(t, dict) or not str(t.get('id', '')).isdigit():
        return None
    album = t.get('album', {}) or {}
    return dict(id=str(t['id']), title=str(t.get('name', ''))[:256],
                artist=' / '.join(str(a.get('name', '')) for a in t.get('artists', []) if isinstance(a, dict))[:256],
                album=str(album.get('name', ''))[:256],
                cover=str(album.get('picUrl') or album.get('cover') or '')[:2048],
                duration=max(0, min(86400000, int(t.get('duration') or 0))))

def parse_event(line, wall_ms, tick_ms, mono_ms):
    """Return only whitelisted playback fields; never retain the raw line."""
    if not any(k in line for k in ('checkPlayPrivilege', 'playOneTrackInPlayingList',
                                  'setPlayingPosition', 'native', 'exitApp', ' exited.')):
        return None
    h = HEADER.match(line)
    if not h:
        return None
    # Windows event ticks can be 32-bit even on a long-running 64-bit host.
    age = (int(tick_ms) - int(h[2])) & 0xffffffff
    at_wall = wall_ms - age
    if h[3]:
        try:
            logged = time.mktime(time.strptime(h[3], '%Y-%m-%d %H:%M:%S')) * 1000
            if abs(logged - at_wall) > 5000:
                at_wall = logged
        except ValueError:
            return None
    at = mono_ms - (wall_ms - at_wall)
    base = dict(pid=int(h[1]), at=at)
    if 'exitApp' in line:
        return dict(base, kind='exit')
    match = re.search(r'Process\s+(\d+)\s+exited', line)
    if match:
        return dict(base, kind='exit_pid', exited=int(match[1]))
    if '"setPlayingPosition"' in line:
        match = re.search(r'"setPlayingPosition"\s*,\s*(-?\d+(?:\.\d+)?)', line)
        if match:
            value = float(match[1]) * 1000
            if math.isfinite(value):
                return dict(base, kind='seek', position=max(0, min(86400000, value)))
    match = re.search(r'"native[^"\r\n]*state"\s*,\s*([0123])(?:\D|$)', line)
    if match:
        return dict(base, kind='state', state=int(match[1]))
    kind = ('track' if '"playOneTrackInPlayingList"' in line else
            'candidate' if '"checkPlayPrivilege"' in line else
            'load' if '"native' in line and 'load' in line and '"songId"' in line else '')
    if not kind:
        return None
    start, end = line.find('{'), line.rfind('}')
    if start < 0 or end < start:
        return None
    try:
        obj = json.loads(line[start:end+1])
        if kind == 'load':
            sid = str(obj.get('songId', ''))
            return dict(base, kind=kind, id=sid) if sid.isdigit() else None
        track = track_info(obj)
        return dict(base, kind=kind, track=track) if track else None
    except (ValueError, TypeError, AttributeError):
        return None

class PlaybackState:
    def __init__(self):
        self.track = None
        self.candidate = None
        self.pid = 0
        self.position = self.at = 0.0
        self.playing = self.anchored = False

    def position_at(self, now):
        value = self.position + max(0, now-self.at) if self.playing else self.position
        duration = (self.track or {}).get('duration', 0)
        return max(0, min(value, duration)) if duration else max(0, value)

    def apply(self, e):
        if e is None:
            return
        kind, at = e['kind'], e['at']
        if kind == 'exit' or kind == 'exit_pid' and e['exited'] == self.pid:
            self.__init__()
            return
        if kind == 'exit_pid':
            return
        if kind == 'candidate':
            self.candidate = e['track']
            return  # A privilege check may prefetch the NEXT song.
        if kind in ('track', 'load'):
            new = e.get('track')
            sid = new['id'] if new else e['id']
            same = self.track and self.track['id'] == sid
            if not new and self.candidate and self.candidate['id'] == sid:
                new = self.candidate
            if not new and same:
                new = self.track
            if not new:
                new = dict(id=sid, title='', artist='', album='', cover='', duration=0)
            # load marks the actual start, including same-song replay; a track
            # notification after load only enriches metadata, never rewinds it.
            if not same or kind == 'load':
                self.position, self.at = 0.0, at
                self.playing = True
                self.anchored = kind == 'load'
            self.track, self.pid = new, e['pid']
            return
        if not self.track:
            return
        if kind == 'seek':
            self.position, self.at, self.anchored = e['position'], at, True
        elif kind == 'state':
            self.position, self.at = self.position_at(at), at
            self.playing = e['state'] == 1
            self.anchored = True

    def snapshot(self, now):
        if not self.track:
            return None
        return dict(self.track, position=int(self.position_at(now)), playing=self.playing,
                    accurate=self.anchored, sampled=now/1000, source='netease-elog')

class NetEaseSource:
    def __init__(self, path=None):
        self.path = Path(path) if path else Path(os.environ['LOCALAPPDATA'])/'Netease/CloudMusic/cloudmusic.elog'
        self.state = PlaybackState()
        self.offset = 0
        self.identity = None
        self.carry = b''
        self.checked_at = 0.0

    def poll(self):
        now = time.monotonic()
        try:
            st = self.path.stat()
            identity = (st.st_dev, st.st_ino)
            reset = self.identity != identity or st.st_size < self.offset
            if reset:
                self.state = PlaybackState()
                self.offset = max(0, st.st_size-MAX_READ)
                self.carry = b''
                self.identity = identity
            with self.path.open('rb') as f:
                f.seek(self.offset)
                data = f.read(MAX_READ)
            skip_first = reset and self.offset > 0
            self.offset += len(data)
            combined = self.carry + data
            lines = combined.split(bytes([NEWLINE]))
            self.carry = lines.pop()
            if len(self.carry) > MAX_LINE:
                self.carry = b''
            if skip_first and lines:
                lines.pop(0)
            ticks = ctypes.windll.kernel32.GetTickCount64
            ticks.restype = ctypes.c_ulonglong
            tick, wall, mono = ticks(), time.time()*1000, time.monotonic()*1000
            for raw in lines:
                if len(raw) <= MAX_LINE:
                    self.state.apply(parse_event(raw.translate(DECODE).decode('utf-8', 'replace'), wall, tick, mono))
            if now-self.checked_at >= 2:
                self.checked_at = now
                self._check_process()
            self._metadata()
            return self.state.snapshot(time.monotonic()*1000)
        except (OSError, ValueError):
            self.state = PlaybackState()
            self.identity = None
            return None

    def _check_process(self):
        if not self.state.pid:
            return
        k = ctypes.windll.kernel32
        k.OpenProcess.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
        k.OpenProcess.restype = ctypes.c_void_p
        k.CloseHandle.argtypes = [ctypes.c_void_p]
        k.QueryFullProcessImageNameW.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_wchar_p, ctypes.POINTER(ctypes.c_uint32)]
        handle = k.OpenProcess(0x1000, 0, self.state.pid)
        try:
            size = ctypes.c_uint32(2048); name = ctypes.create_unicode_buffer(2048)
            if not handle or not k.QueryFullProcessImageNameW(handle, 0, name, ctypes.byref(size)) or Path(name.value).name.lower() != 'cloudmusic.exe':
                self.state = PlaybackState()
        finally:
            if handle:
                k.CloseHandle(handle)

    def _metadata(self):
        t = self.state.track
        if not t or t['title']:
            return
        db = self.path.parent/'Library/webdb.dat'
        try:
            with sqlite3.connect(db.as_uri()+'?mode=ro', uri=True, timeout=.05) as c:
                row = c.execute('SELECT jsonStr FROM historyTracks WHERE id=?', (t['id'],)).fetchone()
                if row:
                    details = track_info(json.loads(row[0]))
                    if details and details['id'] == t['id']:
                        self.state.track = details
        except (sqlite3.Error, ValueError):
            pass
