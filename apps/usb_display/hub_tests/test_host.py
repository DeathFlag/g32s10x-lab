"""Offline only: never reads HID, sends input, captures, or changes displays."""
import ast
import ctypes
import importlib.util
from pathlib import Path
import queue
import sys
import tempfile
import threading
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1] / 'host'
sys.path.insert(0, str(ROOT))
import hub_bridge as bridge

tree = ast.parse((ROOT / "g32_console.py").read_text(encoding="utf-8-sig"))
touch = next(node for node in tree.body if isinstance(node, ast.ClassDef) and node.name == "TouchInjector")
ns = dict(threading=threading, queue=queue, time=time, ctypes=ctypes, sys=sys, HID_LOGICAL_MAX=32767)
exec(compile(ast.Module(body=[touch], type_ignores=[]), "production TouchInjector", "exec"), ns)
Touch = ns["TouchInjector"]
sender_node = next(node for node in tree.body if isinstance(node, ast.ClassDef) and node.name == "Sender")
ns['JobConfig'] = object
exec(compile(ast.Module(body=[sender_node], type_ignores=[]), "production Sender", "exec"), ns)
Sender = ns['Sender']

class Tests(unittest.TestCase):
    def test_empty_repeat_writes_only_pan_packet(self):
        s=Sender(SimpleNamespace(chunk=131040),lambda _:None,lambda *a,**k:None,threading.Event())
        writes=[];s.ep_out=1
        def write(ep,data,timeout):
            writes.append((ep,data,timeout))
            return len(data)
        s.dev=SimpleNamespace(write=write)
        s._raw=lambda *args:self.fail('Idle repeat must not upload image data')
        with patch.dict(ns,HEAD=0xaf,T_PAN=0x66):s._push(b'')
        self.assertEqual(writes,[(1,b'\xaf\x66',3000)])

    def test_identical_frames_use_pan_but_refresh_within_200ms(self):
        s=Sender(SimpleNamespace(),lambda _:None,lambda *a,**k:None,threading.Event())
        s._tx_queue=queue.Queue();frames=[b'frame',bytes(bytearray(b'frame')),b'frame',b'frame',b'changed',None]
        for frame in frames:s._tx_queue.put(frame)
        sent=[];s._push=sent.append
        # First full, two PANs, periodic full refresh, then changed content.
        clock=iter([1,1,1.02,1.1,1.201,1.201,1.221,1.221])
        fake_time=SimpleNamespace(monotonic=lambda:next(clock))
        with patch.dict(ns,time=fake_time):s._send_loop()
        self.assertEqual(sent,[b'frame',b'',b'',b'frame',b'changed'])
        self.assertEqual(s._frames,3);self.assertEqual(s._bytes,17)

    def test_pan_repeat_failure_does_not_count_unsent_frame(self):
        logs=[];s=Sender(SimpleNamespace(),logs.append,lambda *a,**k:None,threading.Event())
        s._tx_queue=queue.Queue();s._tx_queue.put(b'frame');s._tx_queue.put(b'frame')
        def push(frame):
            if not frame:raise RuntimeError('Mock USB failure')
        s._push=push
        with patch.dict(ns,time=SimpleNamespace(monotonic=lambda:1.0)):s._send_loop()
        self.assertEqual(s._frames,1);self.assertEqual(s._bytes,5)
        self.assertIn('Mock USB failure',s._tx_error)

    def test_latest_pending_frame_does_not_interrupt_inflight(self):
        s=Sender(SimpleNamespace(),lambda _:None,lambda *a,**k:None,threading.Event())
        s._tx_queue=queue.Queue(maxsize=1)
        entered=threading.Event();release=threading.Event();done=threading.Event();sent=[]
        def push(frame):
            sent.append(frame)
            if frame==b'0':entered.set();self.assertTrue(release.wait(1))
            else:done.set()
        s._push=push
        s._enqueue(b'0');thread=threading.Thread(target=s._send_loop);thread.start()
        try:
            self.assertTrue(entered.wait(1))
            for i in range(1,51):s._enqueue(str(i).encode())
            self.assertEqual(s._tx_queue.qsize(),1)
            release.set();self.assertTrue(done.wait(1))
        finally:
            release.set();s.stop_event.set();thread.join(1)
        self.assertFalse(thread.is_alive());self.assertEqual(sent,[b'0',b'50'])

    def test_run_creates_single_pending_slot_without_capture(self):
        cfg=SimpleNamespace(fast=True,test_pattern=True,touch=False,width=480,height=854,fmt='mjpeg',fps=50)
        s=Sender(cfg,lambda _:None,lambda *a,**k:None,threading.Event())
        s._open=lambda:None;s._configure=lambda:None;s._bars=lambda:b'pattern';s._pack=lambda b:b
        s._push=lambda b:None
        def enqueue(b):
            self.assertEqual(s._tx_queue.maxsize,1)
            Sender._enqueue(s,b);s.stop_event.set()
        s._enqueue=enqueue
        with patch.dict(ns,cv2=SimpleNamespace(INTER_AREA=1,INTER_LINEAR=2)):
            s.run()
        self.assertEqual(s._tx_queue.maxsize,1);self.assertTrue(s.cap_closed)

    def test_protocol_separation(self):
        self.assertEqual(bridge.decode_report(b'\x80H\x7f\x01G2'),('hello',1))
        self.assertEqual(bridge.decode_report(b'\x80H\x44\x01G2'),('video_auto',True))
        for action in bridge.HUB_ACTIONS:
            report=bytes((0x80,0x48,action,1,0x47,0x32))
            self.assertEqual(bridge.decode_report(report),("action",action))
            self.assertEqual(bridge.decode_report(b"\0"+report),("action",action))
        for bad in (b"", bytes(8), b"\x80H\xff\x01G2", b"\x80H\x05\x02G2",
                    b"\x01H\x05\x01G2", b"\x80H\x05\x01XX"):
            self.assertEqual(bridge.decode_report(bad),(None,None))
        self.assertEqual(bridge.decode_report(bytes(6))[0],"pointer")

    def test_sender_negotiates_before_new_commands(self):
        for supported in (False,True):
            event=threading.Event()
            if supported:event.set()
            calls=[];q=queue.Queue();q.put(b'frame');q.put(None)
            s=SimpleNamespace(hub_bridge=SimpleNamespace(supported=event),music=None,cfg=SimpleNamespace(rotate=90),
                _tx_queue=q,_hub_clock_at=0,_frames=0,_bytes=0,stop_event=threading.Event(),
                _cmd=lambda cmd,val:calls.append((cmd,val)),_push=lambda fb:calls.append(('frame',fb)),
                log=lambda _:None)
            Sender._send_loop(s)
            self.assertEqual(s._frames,1)
            if supported:
                self.assertEqual(calls[0],(0x32,1))
                self.assertEqual([c[0] for c in calls],[0x32,0x33,0x34,0x35,0x36,'frame'])
            else:self.assertEqual(calls,[('frame',b'frame')])

    def test_safe_application_configuration(self):
        with tempfile.TemporaryDirectory() as d, patch.object(bridge.subprocess,"Popen") as launch:
            f=Path(d)/"shortcuts.json"
            self.assertFalse(bridge.perform_action(99,f,lambda _:None))
            self.assertFalse(bridge.perform_action(14,f,lambda _:None))
            for value in ('"cmd /c anything"', '["relative.exe"]', '["C:/no-such-program.exe"]'):
                f.write_text('{"custom":'+value+'}')
                with self.assertRaises(ValueError):bridge.perform_action(14,f,lambda _:None)
            launch.assert_not_called()

    def test_volume_key_pair_mocked(self):
        with patch.object(bridge.ctypes,"windll",create=True) as win:
            self.assertTrue(bridge.perform_action(5,"nonexistent.json",lambda _:None))
            self.assertEqual(win.user32.keybd_event.call_count,2)
            self.assertEqual(win.user32.keybd_event.call_args_list[0].args,(0xAE,0,0,0))
            self.assertEqual(win.user32.keybd_event.call_args_list[1].args,(0xAE,0,2,0))

    def make_touch(self,rotation=0,region=None,fill=False):
        return Touch(0,0,region or dict(left=-854,top=10,width=854,height=480),480,854,
                     rotation,True,lambda _:None,threading.Event(),queue.SimpleQueue(),fill)

    def test_touch_geometry(self):
        t=self.make_touch(90)
        self.assertEqual(t._map(0,0),(-854,489))
        self.assertEqual(t._map(32767,32767),(-1,10))
        t=self.make_touch(0,dict(left=-480,top=0,width=480,height=854))
        self.assertEqual(t._map(32767,32767),(-1,853))
        t=self.make_touch(0,dict(left=100,top=0,width=1920,height=1080))
        self.assertIsNone(t._map(0,0))
        t=self.make_touch(0,dict(left=100,top=0,width=1920,height=1080),True)
        self.assertGreater(t._map(0,0)[0],100)
        self.assertLess(t._map(32767,32767)[0],2019)

    def test_thread_runs_and_releases_drag(self):
        t=self.make_touch();t._mouse_down=True
        with patch.object(t,"_run") as run,patch.object(t,"_button") as button:
            t.start();t.join(1)
            run.assert_called_once();button.assert_called_once_with(False)

    def test_disconnect_cancels_without_click_or_move(self):
        t=self.make_touch();t._active=t._pending=True
        class Disconnected:
            def get(self, **_):
                t.stop_event.set()
                return None
        t.report_queue=Disconnected()
        with patch.object(t,"_move") as move,patch.object(t,"_button") as button:
            t.run()
            move.assert_not_called();button.assert_not_called()
            self.assertFalse(t._pending)

    def test_shared_hid_reader_queue_ownership(self):
        b=bridge.HubBridge(None,lambda _:None,lambda _:None)
        a,c=queue.SimpleQueue(),queue.SimpleQueue()
        b.set_touch_queue(a);b.set_touch_queue(c);b.clear_touch_queue(a)
        self.assertIs(b._touch_queue,c)
        b.clear_touch_queue(c);self.assertIsNone(b._touch_queue)

if __name__ == "__main__":unittest.main(verbosity=2)
