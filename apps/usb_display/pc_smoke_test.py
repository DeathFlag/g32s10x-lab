# -*- coding: utf-8 -*-
"""USB 副屏最快自检：只发一帧测试图案，不抓屏、不依赖 mss。

用法：
    python pc_smoke_test.py            # 发测试图案，2 fps，10 秒
    python pc_smoke_test.py --once     # 只发一帧
    python pc_smoke_test.py --fps 30   # 尽量快
"""
import argparse, sys, time
import numpy as np

try:
    import usb.core, usb.util, usb.backend.libusb1
except ImportError:
    sys.exit('缺 pyusb: python -m pip install pyusb')

try:
    import libusb_package
    _DLL = libusb_package.get_library_path()
    BACKEND = usb.backend.libusb1.get_backend(find_library=lambda x: _DLL)
except Exception:
    BACKEND = None

VID, PID = 0xA108, 0xAD13
W, H = 480, 854
HEAD, T_CMD, T_RAW, T_PAN = 0xAF, 0x20, 0x67, 0x66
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


def to_rgb565(rgb, swap=False):
    r = (rgb[:, :, 0].astype(np.uint16) >> 3) & 0x1F
    g = (rgb[:, :, 1].astype(np.uint16) >> 2) & 0x3F
    b = (rgb[:, :, 2].astype(np.uint16) >> 3) & 0x1F
    pix = (r << 11) | (g << 5) | b
    if swap:
        pix = pix.byteswap()
    return pix.tobytes()


def send_cmd(dev, ep, cmd, val):
    dev.write(ep, bytes((HEAD, T_CMD, cmd & 0xFF, val & 0xFF)), timeout=3000)


def send_raw(dev, ep, off, data):
    n = len(data)
    hdr = bytes((HEAD, T_RAW,
                 (off >> 16) & 0xFF, (off >> 8) & 0xFF, off & 0xFF,
                 (n >> 16) & 0xFF, (n >> 8) & 0xFF, n & 0xFF))
    dev.write(ep, hdr + data, timeout=10000)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--vid', type=lambda s: int(s, 0), default=VID)
    ap.add_argument('--pid', type=lambda s: int(s, 0), default=PID)
    ap.add_argument('--width', type=int, default=W)
    ap.add_argument('--height', type=int, default=H)
    ap.add_argument('--fps', type=float, default=2.0)
    ap.add_argument('--chunk', type=int, default=131040)
    ap.add_argument('--once', action='store_true')
    ap.add_argument('--swap-bytes', action='store_true')
    a = ap.parse_args()

    dev = usb.core.find(idVendor=a.vid, idProduct=a.pid, backend=BACKEND)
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

    send_cmd(dev, ep_out, CMD_FMT, FMT_RGB565)
    send_cmd(dev, ep_out, CMD_WH, (a.width >> 8) & 0xFF)
    send_cmd(dev, ep_out, CMD_WL, a.width & 0xFF)
    send_cmd(dev, ep_out, CMD_HH, (a.height >> 8) & 0xFF)
    send_cmd(dev, ep_out, CMD_HL, a.height & 0xFF)
    print('configured %dx%d RGB565' % (a.width, a.height))

    fb = to_rgb565(color_bars(a.width, a.height), a.swap_bytes)
    total = len(fb)
    print('frame = %d bytes, chunk = %d' % (total, a.chunk))

    n = 0
    t0 = time.perf_counter()
    while True:
        t_start = time.perf_counter()
        off = 0
        while off < total:
            k = min(a.chunk, total - off)
            send_raw(dev, ep_out, off, fb[off:off+k])
            off += k
        dev.write(ep_out, bytes((HEAD, T_PAN)), timeout=3000)
        n += 1
        if a.once:
            break
        if n % 10 == 0:
            dt = time.perf_counter() - t0
            print('  sent %d frames, %.1f fps' % (n, n/dt))
        wait = (1.0/a.fps) - (time.perf_counter() - t_start)
        if wait > 0:
            time.sleep(wait)

    dt = time.perf_counter() - t0
    print('done: %d frames in %.2fs = %.1f fps' % (n, dt, n/dt))
    usb.util.release_interface(dev, 0)
    usb.util.dispose_resources(dev)


if __name__ == '__main__':
    main()
