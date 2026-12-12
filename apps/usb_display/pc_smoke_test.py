# -*- coding: utf-8 -*-
"""USB 副屏图案测试，无需抓屏。

用法：
    python pc_smoke_test.py            # 发测试图案，2 fps，10 秒
    python pc_smoke_test.py --once     # 只发一帧
    python pc_smoke_test.py --fps 30   # 尽量快
    python pc_smoke_test.py --format auto
    python pc_smoke_test.py --self-test
"""
import argparse
import io
from pathlib import Path
import sys
import time

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent / 'host'))
from usb_display_stream import AUTO, MJPEG, MAX_CHUNK, AutoStream, raw_packets, rgb565, supports_auto

VID, PID = 0xA108, 0xAD13
W, H = 480, 854
HEAD, T_CMD, T_PAN = 0xAF, 0x20, 0x66
CMD_FMT, CMD_WH, CMD_WL, CMD_HH, CMD_HL = 0x00, 0x01, 0x02, 0x03, 0x04
FMT_RGB565 = 0x01


def color_bars(w, h):
    """8 条竖向彩条 + 顶部/底部标记，便于判断方向、颜色和撕裂。"""
    img = np.zeros((h, w, 3), dtype=np.uint8)
    colors = [(255,255,255),(255,255,0),(0,255,255),(0,255,0),
              (255,0,255),(255,0,0),(0,0,255),(0,0,0)]
    bw = w // 8
    for i, c in enumerate(colors):
        img[:, i*bw:(i+1)*bw] = c
    img[0:h//40, :] = (32, 32, 32)          # 顶部深灰横条 = 画面正上方
    img[h - h//40:h, :] = (128, 0, 0)
    return img


def encode_jpeg(rgb, quality):
    from PIL import Image
    with io.BytesIO() as result:
        Image.fromarray(rgb).save(result, format='JPEG', quality=quality, subsampling=2)
        return result.getvalue()


def send_cmd(dev, ep, cmd, val):
    dev.write(ep, bytes((HEAD, T_CMD, cmd & 0xFF, val & 0xFF)), timeout=3000)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--vid', type=lambda s: int(s, 0), default=VID)
    ap.add_argument('--pid', type=lambda s: int(s, 0), default=PID)
    ap.add_argument('--width', type=int, default=W)
    ap.add_argument('--height', type=int, default=H)
    ap.add_argument('--format', choices=('rgb565', 'mjpeg', 'auto'), default='rgb565')
    ap.add_argument('--fps', type=float)
    ap.add_argument('--seconds', type=float, default=10.0)
    ap.add_argument('--quality', type=int, default=80)
    ap.add_argument('--chunk', type=int, default=131040)
    ap.add_argument('--once', action='store_true')
    ap.add_argument('--self-test', action='store_true', help='offline AF protocol regression')
    ap.add_argument('--force-auto', action='store_true', help='use AUTO without HID negotiation')
    ap.add_argument('--swap-bytes', action='store_true')
    a = ap.parse_args()
    if a.self_test:
        import unittest
        sys.path.insert(0, str(Path(__file__).resolve().parent / 'hub_tests'))
        from test_auto_host import AutoTests
        return 0 if unittest.TextTestRunner().run(unittest.defaultTestLoader.loadTestsFromTestCase(AutoTests)).wasSuccessful() else 1
    if not 1 <= a.chunk <= MAX_CHUNK or not 1 <= a.quality <= 95:
        ap.error('chunk or JPEG quality outside supported range')
    if a.seconds <= 0 or (a.fps is not None and a.fps <= 0):
        ap.error('fps and seconds must be positive')
    fps = a.fps or (50.0 if a.format == 'auto' else 2.0)
    if a.format == 'auto' and not a.force_auto:
        try:
            import hid
        except ImportError:
            ap.error('AUTO requires hidapi or --force-auto on known compatible firmware')
        if not supports_auto(hid, a.vid, a.pid):
            ap.error('device did not advertise AUTO')

    try:
        import usb.core
        import usb.util
        import usb.backend.libusb1
    except ImportError:
        sys.exit('缺 pyusb: python -m pip install pyusb')
    try:
        from libusb_package import get_libusb1_backend
        backend = get_libusb1_backend()
    except ImportError:
        backend = None

    dev = usb.core.find(idVendor=a.vid, idProduct=a.pid, backend=backend)
    if dev is None:
        sys.exit('找不到设备 %04x:%04x。检查：设备管理器里 Interface 0 是否已绑 WinUSB' % (a.vid, a.pid))

    print('device: %04x:%04x  bus=%s addr=%s speed=%s' % (a.vid, a.pid, dev.bus, dev.address, dev.speed))
    try:
        cfg = dev.get_active_configuration()
    except Exception:
        dev.set_configuration()
        cfg = dev.get_active_configuration()

    intf = [i for i in cfg if i.bInterfaceNumber == 0][0]
    ep_out = None
    for e in intf:
        if usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_OUT:
            ep_out = e.bEndpointAddress
    if ep_out is None:
        sys.exit('Interface 0 没有 OUT 端点')

    try:
        if dev.is_kernel_driver_active(0):
            dev.detach_kernel_driver(0)
    except Exception:
        pass
    usb.util.claim_interface(dev, 0)
    print('claimed intf0, out_ep=0x%02x' % ep_out)

    try:
        fmt = {'rgb565': FMT_RGB565, 'mjpeg': MJPEG, 'auto': AUTO}[a.format]
        send_cmd(dev, ep_out, CMD_FMT, fmt)
        send_cmd(dev, ep_out, CMD_WH, a.width >> 8)
        send_cmd(dev, ep_out, CMD_WL, a.width & 0xFF)
        send_cmd(dev, ep_out, CMD_HH, a.height >> 8)
        send_cmd(dev, ep_out, CMD_HL, a.height & 0xFF)
        send_cmd(dev, ep_out, 0x1F, 1)
        print(f'configured {a.width}x{a.height} {a.format}')

        def write(packet):
            if dev.write(ep_out, packet, timeout=10000) != len(packet):
                raise OSError('incomplete USB write')

        still = color_bars(a.width, a.height)
        packets = ()
        if fmt == AUTO:
            mode = AutoStream(write, lambda image: encode_jpeg(image, a.quality),
                              chunk=a.chunk, swap=a.swap_bytes)
        else:
            frame = (rgb565(still, a.swap_bytes) if fmt == FMT_RGB565
                     else encode_jpeg(still, a.quality))
            packets = (*raw_packets(frame, a.chunk), bytes((HEAD, T_PAN)))
        n = payload = 0
        kinds = {}
        t0 = time.perf_counter()
        while True:
            start = time.perf_counter()
            if fmt == AUTO:
                # Motion, hold to sharpen, then move one small block slowly.
                elapsed = (start - t0) % 5
                image = (np.roll(still, n * max(1, a.width // 4), axis=1)
                         if elapsed < 1.0 else still)
                if elapsed > 2.5:
                    image = still.copy()
                    x = min(a.width - 1, int((elapsed - 2.5) * a.width / 4))
                    image[a.height//2:a.height//2+24, x:x+20] = (220, 128, 45)
                kind, sent = mode.send(image, start)
                if kind:
                    kinds[kind] = kinds.get(kind, 0) + 1
                    payload += sent
            else:
                for packet in packets:
                    write(packet)
                kinds[a.format] = n + 1
                payload += len(frame)
            n += 1
            if a.once or time.perf_counter() - t0 >= a.seconds:
                break
            time.sleep(max(0.0, 1 / fps - (time.perf_counter() - start)))
        dt = time.perf_counter() - t0
        print(f'done {kinds}, {payload} payload bytes in {dt:.2f} s')
    finally:
        usb.util.release_interface(dev, 0)
        usb.util.dispose_resources(dev)
    return 0


if __name__ == '__main__':
    sys.exit(main())
