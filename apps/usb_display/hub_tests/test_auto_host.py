"""AUTO wire format and sender state. Requires no USB device or capture."""
from pathlib import Path
import struct
import sys
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'host'))
from usb_display_stream import AutoStream, PAN, frame_packets, raw_packets


class AutoTests(unittest.TestCase):
    def setUp(self):
        self.writes = []
        self.sender = AutoStream(self.writes.append, lambda _: b'\xff\xd8\xff\xd9', chunk=57)
        self.still = np.full((20, 30, 3), (9, 30, 230), dtype=np.uint8)

    def test_latest_slot_and_panel_pacing(self):
        from usb_display_stream import auto_fps, latest_slot
        self.assertEqual((auto_fps(2), auto_fps(3)), (50, 47))
        self.assertEqual(latest_slot(0, 50, -1), 0)
        self.assertEqual(latest_slot(.001, 50, 0), 1)
        self.assertEqual(latest_slot(.751, 50, 1), 37)
        self.assertEqual(latest_slot(.751, 50, 37), 38)

    def test_panel_jpeg_and_short_packets(self):
        from usb_display_stream import panel_jpeg
        from PIL import Image
        import io
        bars = np.zeros((32, 64, 3), dtype=np.uint8)
        bars[:, 32:] = 255
        jpeg = panel_jpeg(bars)
        with Image.open(io.BytesIO(jpeg)) as frame:
            self.assertEqual(frame.size, (64, 32))
            self.assertFalse(frame.info.get("progressive"))
            frame.draft("YCbCr", frame.size)
            self.assertLessEqual(abs(frame.getpixel((8, 8))[0] - 16), 1)
            self.assertLessEqual(abs(frame.getpixel((45, 8))[0] - 235), 1)
        for size in (55, 56, 57, 503, 504, 505, 131040, 131063, 131064):
            packets = list(raw_packets(bytes(size), 131063))
            for packet in packets:
                self.assertTrue(len(packet) % 64 and len(packet) % 512)
                self.assertLessEqual(len(packet), 131072)
            self.assertEqual(sum(int.from_bytes(p[5:8], 'big') for p in packets), size)

    def test_motion_hold_and_patch_recovery(self):
        self.assertEqual(self.sender.send(self.still, 0), ('mjpeg', 4))
        self.assertEqual(self.writes[:3], [b'\xaf\x68\x03\x00\x00\x00\x01',
                                           b'\xaf\x67\0\0\0\0\0\x04\xff\xd8\xff\xd9', PAN])
        self.assertEqual(self.sender.send(self.still, .26), (None, 0))
        self.assertEqual(self.writes[-1], PAN)
        self.assertEqual(self.sender.send(self.still, .31), ('rgb565', 1200))
        before = len(self.writes)
        self.assertEqual(self.sender.send(self.still, .32), (None, 0))
        self.assertEqual(len(self.writes), before)
        moved = self.still.copy()
        moved[7:9, 11:14] = (255, 0, 0)
        self.assertEqual(self.sender.send(moved, .33), ('rect', 12))
        self.assertEqual(struct.unpack('>BB4HII', self.writes[before]), (0xaf, 0x69, 11, 7, 3, 2, 2, 3))
        self.assertEqual(self.writes[before+1][8:], b'\0\xf8' * 6)
        # A new delta after the 2 s repair interval refreshes its full base.
        self.assertEqual(self.sender.send(self.still, 2.4), ('rgb565', 1200))
        moving = 255-self.still
        self.assertEqual(self.sender.send(moving, 2.42), ('mjpeg', 4))
        moving[0, 0] = 0  # Use an independent capture for the next change.
        local = moving.copy()
        local[0, 1] = 0
        self.assertEqual(self.sender.send(local, 2.44), ('rgb565', 1200))

    def test_panel_coordinates_for_four_rotations(self):
        logical = np.zeros((5, 8, 3), dtype=np.uint8)
        changed = logical.copy()
        changed[1:3, 3:6] = (0, 255, 0)
        expected = [(3, 1, 3, 2), (2, 3, 2, 3), (2, 2, 3, 2), (1, 2, 2, 3)]
        for rotation, (x, y, w, h) in enumerate(expected):
            with self.subTest(rotation=rotation * 90):
                packets = []
                sender = AutoStream(packets.append, lambda _: b'\xff\xd8\xff\xd9')
                # Match the Windows Senders' clockwise panel rotation.
                a, b = np.rot90(logical, -rotation), np.rot90(changed, -rotation)
                sender.send(a, 0)
                sender.send(a, .31)
                i = len(packets)
                self.assertEqual(sender.send(b, .33), ('rect', 12))
                self.assertEqual(struct.unpack('>BB4HII', packets[i]), (0xaf, 0x69, x, y, w, h, 2, 3))
                self.assertEqual(packets[i+1][8:], b'\xe0\x07' * 6)

    def test_padding_explicit_pan_and_incomplete_transfer(self):
        packet, = raw_packets(bytes(56), 56)
        self.assertEqual(len(packet), 65)
        self.assertEqual(int.from_bytes(packet[5:8], 'big'), 56)
        self.assertEqual(list(frame_packets(1, 0, b'\x11\x22', 56))[-1], PAN)

        def fail(packet):
            if packet == PAN:
                raise OSError('write error')

        self.sender.write = fail
        with self.assertRaises(OSError):
            self.sender.send(self.still, 1)
        self.assertIsNone(self.sender.last_image)
        self.assertEqual(self.sender.sequence, 0)


if __name__ == '__main__':
    unittest.main()
