"""AF mixed-format video. Arrays and rectangle coordinates are in panel order."""
from struct import pack
import time

import numpy as np

HEAD, TYPE_FRAME, TYPE_RECT, TYPE_RAW = 0xAF, 0x68, 0x69, 0x67
RGB565, MJPEG, AUTO = 1, 3, 4
AUTO_REPORT = b'\x80H\x44\x01G2'
PAN = b'\xaf\x66'
MAX_JPEG = 512 * 1024
MAX_CHUNK = 131063  # One byte remains for a short-packet terminator.


def supports_auto(hid_module, vid, pid):
    """Probe via HID when the caller has no existing bridge."""
    candidates = [device for device in hid_module.enumerate(vid, pid)
                  if device.get('usage_page') in (None, 0, 0xff00)]
    if not candidates:
        return False
    dev = hid_module.device()
    try:
        dev.open_path(candidates[0]['path'])
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            data = bytes(dev.read(8, timeout_ms=100))
            if data in (AUTO_REPORT, b'\0' + AUTO_REPORT):
                return True
        return False
    finally:
        dev.close()

def rgb565(image, swap=False):
    r, g, b = np.moveaxis(np.asarray(image, dtype=np.uint16), -1, 0)
    pixels = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return pixels.astype('>u2' if swap else '<u2', copy=False).tobytes()


def dirty_rect(before, after):
    """Return the smallest physical rectangle containing every changed pixel."""
    changed = ((before[..., 0] != after[..., 0]) |
               (before[..., 1] != after[..., 1]) |
               (before[..., 2] != after[..., 2]))
    ys = np.flatnonzero(changed.any(axis=1))
    if len(ys) == 0:
        return None
    xs = np.flatnonzero(changed.any(axis=0))
    return int(xs[0]), int(ys[0]), int(xs[-1] - xs[0] + 1), int(ys[-1] - ys[0] + 1)


def raw_packets(data, chunk):
    if not 1 <= chunk <= MAX_CHUNK:
        raise ValueError(f'AF chunk must be between 1 and {MAX_CHUNK} bytes')
    for offset in range(0, len(data), chunk):
        body = data[offset:offset+chunk]
        packet = (bytes((HEAD, TYPE_RAW)) + offset.to_bytes(3, 'big') +
                  len(body).to_bytes(3, 'big') + body)
        # The gadget splits Bulk requests at short packets. Padding is
        # outside the AF length and is accepted by legacy receivers too.
        yield packet + b'\0' if len(packet) % 64 == 0 else packet


def frame_packets(form, sequence, data, chunk, rect=None, base=None):
    if rect is None:
        yield pack('>BBBI', HEAD, TYPE_FRAME, form, sequence)
    else:
        yield pack('>BB4HII', HEAD, TYPE_RECT, *rect, base, sequence)
    yield from raw_packets(data, chunk)
    yield PAN


class AutoStream:
    """Select updates against the last frame whose USB transfer completed."""

    def __init__(self, write, jpeg_encode, *, chunk=131040, swap=False,
                 allow_rgb565=True, settle_s=0.650):
        self.write = write
        self.jpeg_encode = jpeg_encode
        self.chunk = chunk
        self.swap = swap
        self.allow_rgb565 = bool(allow_rgb565)
        self.settle_s = float(settle_s)
        self.sequence = 0
        self.rgb_sequence = None
        self.last_image = None
        self.changed_at = 0.0
        self.pan_at = float('-inf')
        self.anchor_at = float('-inf')

    def send(self, image, now):
        if self.last_image is None:
            kind, rect = 'mjpeg', None
            self.changed_at = now
        else:
            rect = None if image is self.last_image else dirty_rect(self.last_image, image)
            if rect is None:
                if (self.allow_rgb565 and self.rgb_sequence is None
                        and now - self.changed_at >= self.settle_s):
                    kind = 'rgb565'
                else:
                    if now - self.pan_at >= 0.250:
                        self.write(PAN)
                        self.pan_at = now
                    return None, 0
            else:
                self.changed_at = now
                if (not self.allow_rgb565
                        or rect[2] * rect[3] * 5 >= image.shape[0] * image.shape[1]):
                    kind = 'mjpeg'
                elif self.rgb_sequence is None:
                    kind = 'rgb565'
                else:
                    kind = 'rect'

        sequence = (self.sequence + 1) & 0xffffffff
        form, area = RGB565, None
        if kind == 'mjpeg':
            form = MJPEG
            data = self.jpeg_encode(image)
            if not 4 <= len(data) <= MAX_JPEG:
                raise ValueError('MJPEG payload is outside the board limit')
        elif kind == 'rect':
            x, y, w, h = rect
            area = rect
            data = rgb565(image[y:y+h, x:x+w], self.swap)
        else:
            data = rgb565(image, self.swap)
        for packet in frame_packets(form, sequence, data, self.chunk, area, self.rgb_sequence):
            self.write(packet)
        self.sequence = sequence
        self.rgb_sequence = None if form == MJPEG else sequence
        self.last_image = image
        self.pan_at = now
        if kind == 'rgb565':
            self.anchor_at = now
        return kind, len(data)
