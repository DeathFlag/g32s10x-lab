"""Offline v2 protocol/scheduler/volume tests: all audio writes and HID mocked."""
import contextlib
import ctypes
from datetime import datetime, timedelta
import queue
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch
from test_host import bridge, Sender
import hub_volume

class V2Tests(unittest.TestCase):
    def bridge(self):
        b=bridge.HubBridge(None,Mock(),Mock());b._volume=Mock();b._volume.read.return_value=(37,False)
        return b
    def device(self):
        dev=Mock();dev.write.side_effect=lambda data:len(data);return dev
    def test_atomic_report_validation(self):
        r=bridge.control_report(1,23,59,59);self.assertEqual(len(r),7);self.assertEqual(r[0],0)
        crc=0x5a
        for v in r[1:6]:crc^=v
        self.assertEqual(crc,r[6])
        for args in ((1,256,0,0),(1,-1,0,0),(1,1.2,0,0)):
            with self.assertRaises(ValueError):bridge.control_report(*args)
        self.assertEqual(bridge.decode_report(b'\x80H\x7f\x02G2'),('hello',2))
        for n in (0,37,100):self.assertEqual(bridge.decode_report(bytes((128,72,64,n,71,50))),('volume',n))
        for n in (101,255):self.assertEqual(bridge.decode_report(bytes((128,72,64,n,71,50))),(None,None))
        self.assertEqual(bridge.decode_report(b'\x80H\x41\x3bG2'),('clock_ack',59))
        self.assertEqual(bridge.decode_report(b'\x80H\x41\x3cG2'),(None,None))
    def test_initial_idle_sync_and_daily_0200(self):
        b=self.bridge();d=self.device();b._handle('hello',2)
        now=datetime(2026,11,3,1,59,58);b._service(d,now,100)
        self.assertEqual([c.args[0][2] for c in d.write.call_args_list],[1,2])
        self.assertEqual(d.write.call_args_list[0].args[0],bridge.control_report(1,1,59,58))
        b._handle('clock_ack',58);self.assertEqual(b.clock.next_due,datetime(2026,11,3,2))
        d.reset_mock();b._service(d,now+timedelta(seconds=1),101);self.assertEqual(d.write.call_count,1)
        b._service(d,datetime(2026,11,3,2),102)
        self.assertEqual(d.write.call_args_list[-2].args[0],bridge.control_report(1,2,0,0))
        b._handle('clock_ack',0);self.assertEqual(b.clock.next_due,datetime(2026,11,4,2))
        d.reset_mock();b._service(d,datetime(2026,11,3,2,30),1800)
        self.assertEqual([c.args[0][2] for c in d.write.call_args_list],[2])
    def test_ack_retry_and_disconnect_reset(self):
        c=bridge.ClockSync();now=datetime(2026,11,3,20,1,5);self.assertTrue(c.due(now,100));c.sent(now,100)
        self.assertFalse(c.due(now,101));self.assertFalse(c.acknowledge(4));self.assertIsNone(c.next_due)
        self.assertTrue(c.due(now,102));self.assertTrue(c.acknowledge(5));self.assertFalse(c.due(now,200))
        self.assertTrue(bridge.ClockSync().due(now,200))
    def test_midnight_suspend_catchup_and_time_change(self):
        c=bridge.ClockSync();n=datetime(2026,12,31,23,59,59);c.sent(n,0);c.acknowledge(59)
        self.assertEqual(c.next_due,datetime(2027,1,1,2));self.assertFalse(c.due(datetime(2027,1,1,0),2))
        resumed=datetime(2027,1,3,9);self.assertTrue(c.due(resumed,300));c.sent(resumed,300);c.acknowledge(0)
        self.assertEqual(c.next_due,datetime(2027,1,4,2));self.assertFalse(c.due(resumed,301))
    def test_legacy_capability_does_not_send_output(self):
        for version in (0,1):
            b=self.bridge();d=self.device();b.protocol_version=version;b._service(d);d.write.assert_not_called()
            b._handle('volume',90);b._volume.set.assert_not_called()
    def test_sender_v2_does_not_overwrite_daily_clock(self):
        event=threading.Event();event.set();q=queue.Queue();q.put(b'frame');q.put(None);calls=[]
        s=SimpleNamespace(hub_bridge=SimpleNamespace(supported=event,protocol_version=2),music=None,cfg=SimpleNamespace(rotate=90),
            _tx_queue=q,_hub_clock_at=0,_frames=0,_bytes=0,stop_event=threading.Event(),
            _cmd=lambda cmd,val:calls.append((cmd,val)),_push=lambda data:calls.append(('frame',data)),log=lambda _:None)
        Sender._send_loop(s);self.assertEqual(calls,[('frame',b'frame')])
    def test_actual_volume_feedback_rotation_and_failure(self):
        b=self.bridge();d=self.device();b.protocol_version=2;b.set_rotation(270)
        now=datetime(2026,11,3,10);b._service(d,now,100)
        self.assertEqual(d.write.call_args.args[0],bridge.control_report(2,37,0,3))
        b._handle('volume',63);b._volume.set.assert_called_once_with(63)
        b._volume.read.return_value=(63,True);b._service(d,now,100.1)
        self.assertEqual(d.write.call_args.args[0],bridge.control_report(2,63,1,3))
        b.set_rotation(270);self.assertEqual(b._status_at,100.1)
        b._volume.read.side_effect=OSError('no endpoint');b._service(d,now,102)
        self.assertEqual(d.write.call_args.args[0],bridge.control_report(2,255,255,3))
    def test_partial_hid_write_does_not_claim_clock_sent(self):
        b=self.bridge();b.protocol_version=2;d=Mock();d.write.return_value=6
        with self.assertRaises(OSError):b._service(d,datetime(2026,11,3,10),100)
        self.assertIsNone(b.clock.pending);self.assertIsNone(b.clock.next_due)
    def test_core_audio_scalar_read_and_write_mocked(self):
        calls=[]
        def method(ep,index,*types):
            def invoke(ep,*args):
                calls.append((index,args))
                if index==9:ctypes.cast(args[0],ctypes.POINTER(ctypes.c_float))[0]=0.63
                if index==15:ctypes.cast(args[0],ctypes.POINTER(ctypes.c_int))[0]=1
                return 0
            return invoke
        with patch.object(hub_volume,'_endpoint',side_effect=lambda:contextlib.nullcontext(123)),patch.object(hub_volume,'_method',side_effect=method):
            v=hub_volume.SystemVolume();self.assertEqual(v.read(),(63,True));v.set(73)
            self.assertEqual(calls[-2:],[(7,(0.73,None)),(14,(0,None))]);calls.clear();v.set(0)
            self.assertEqual(calls,[(7,(0.0,None))])
            for value in (True,-1,101,0.5,'20'):
                with self.assertRaises(ValueError):v.set(value)
    def test_core_audio_error_is_not_silent(self):
        with self.assertRaises(OSError):hub_volume._check(-2147467259)

if __name__=='__main__':unittest.main(verbosity=2)
