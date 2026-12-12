"""Offline protocol, parsing, spectrum and transport ownership tests."""
import json
import os
import io
import queue
import tempfile
import re
from types import SimpleNamespace
from pathlib import Path
import struct
import sys
import threading
import time
import unittest
import zlib
import numpy as np
from PIL import Image
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'host'))
from hub_music_source import DECODE,parse_event,PlaybackState
from hub_music_assets import ResourceCache,parse_lrc,rle_mask,build_asset,build_asset_pair,asset_packets,state_packet
from hub_music import MusicService,Spectrum,MUSIC_JPEG,MUSIC_HOME_SPECTRUM
from hub_bridge import decode_report,HubBridge

TRACK=dict(id='123',title='星空 / TEST',artist='THE HUB',duration=120000,cover='',album='')
class MusicTests(unittest.TestCase):
    def test_lrc_precision_offset_duplicates(self):
        rows=parse_lrc('[offset:-50]\n[00:01.2][00:02.34]甲\n[00:02.340]乙\n[00:03.456]丙')
        self.assertEqual(rows,[(1150,'甲'),(2290,'甲 / 乙'),(3406,'丙')])
    def test_lrc_empty_and_bounds(self):
        self.assertEqual(parse_lrc('[ar:artist]\n[00:01.0]'),[])
        with self.assertRaises(ValueError):parse_lrc('x'*524289)
    def test_rle_lossless_quantized(self):
        a=np.random.default_rng(1).integers(0,256,(71,119),dtype=np.uint8)
        data=rle_mask(Image.fromarray(a));out=[]
        for n,v in zip(data[::2],data[1::2]):out.extend([v]*n)
        np.testing.assert_array_equal(out,((a.astype(np.uint16)+8)//17).ravel())
    def test_asset_all_rotations_and_packets(self):
        cover=Image.new('RGB',(300,300),(130,90,40))
        for rotation in range(4):
            blob=build_asset(TRACK,cover,[(0,'欢迎来到音乐空间'),(1000,'A second line')],rotation)
            self.assertLess(len(blob),3*1024*1024)
            self.assertEqual(blob[:6],b'MUS1'+bytes([rotation,1]))
            packets=list(asset_packets(17,blob,4096))
            self.assertEqual(struct.unpack_from('<II',packets[0],8),(len(blob),zlib.crc32(blob)))
            self.assertEqual(b''.join(p[12:] for p in packets[1:-1]),blob)
            self.assertEqual(packets[-1],bytes.fromhex('af70030111000000'))
    def test_mus2_cover_size_layout_and_identical_masks(self):
        cover=Image.fromarray(np.random.default_rng(5).integers(0,256,(410,421,3),dtype=np.uint8))
        for rotation in range(4):
            legacy,compact=build_asset_pair(TRACK,cover,[(0,'欢迎来到音乐空间')],rotation)
            self.assertEqual(legacy[:6],b'MUS1'+bytes([rotation,1]))
            self.assertEqual(compact[:6],b'MUS2'+bytes([rotation,1]))
            legacy_size=struct.unpack_from('<I',legacy,12)[0]
            jpeg_size=struct.unpack_from('<I',compact,12)[0]
            self.assertLessEqual(jpeg_size,40*1024)
            with Image.open(io.BytesIO(compact[16:16+jpeg_size])) as image:
                self.assertEqual(image.size,(480,854))
                self.assertEqual(image.format,'JPEG')
                self.assertFalse(image.info.get('progressive',False))
            self.assertEqual(legacy[16+legacy_size:],compact[16+jpeg_size:])
            self.assertEqual(legacy,build_asset(TRACK,cover,[(0,'欢迎来到音乐空间')],rotation))

    def test_mus2_negotiation_and_unacknowledged_fallback(self):
        class Device:
            def __init__(self):self.writes=[]
            def write(self,ep,data,timeout):
                self.writes.append(data)
                return len(data)
        for features in (0,MUSIC_JPEG):
            s=MusicService(lambda _:None,lambda:None)
            s.bridge=HubBridge(None,lambda _:None,lambda _:None);s.bridge.music=s
            s.bridge._handle(*decode_report(b'\x80H\x7f\x03G2'))
            s.bridge._handle(*decode_report(bytes([0x80,0x48,0x43,features])+b'G2'))
            s.set_page(1)
            s.sequence=17;s.blob=b'MUS1 legacy';s.jpeg_blob=b'MUS2 compact'
            d=Device();s.pump(d,1,5)
            data=lambda: [p[12:] for p in d.writes if p[2]==2]
            self.assertEqual(s.bridge.protocol_version,3)
            self.assertEqual(data(),[s.jpeg_blob if features else s.blob])
            s._ack_deadline=0
            s.pump(d,1,5)
            self.assertEqual(data()[-1],s.blob)
            s.acknowledge(17)
            before=len(data());s.pump(d,1,5);self.assertEqual(len(data()),before)

    def test_home_sends_spectrum_only_while_requested(self):
        s=MusicService(lambda _:None,lambda:None)
        s.state=dict(TRACK,position=0,playing=True,accurate=True,sampled=time.monotonic())
        s.sequence=2;s.blob=b'asset';s.spectrum.valid=True;s.spectrum.values=bytes([240]+[0]*31)
        writes=[]
        def write(ep,packet,timeout):
            writes.append(packet)
            return len(packet)
        device=SimpleNamespace(write=write)
        s.set_page(0);s.pump(device,1,5)
        self.assertFalse(writes)
        s.set_features(MUSIC_HOME_SPECTRUM);s.pump(device,1,5)
        self.assertTrue(s._capture_spectrum.is_set())
        self.assertEqual(len(writes),1)
        self.assertEqual(writes[0][2],4)
        self.assertEqual(writes[0][17],240)
        s.disconnected();s.pump(device,1,5)
        self.assertFalse(s._capture_spectrum.is_set())
        self.assertEqual(len(writes),1)

    def test_status_pause_clamp_and_flags(self):
        state=dict(TRACK,position=10000,playing=False,accurate=True,sampled=1)
        p=state_packet(9,state,bytes([50]*32),4,200)
        self.assertEqual(len(p),49);self.assertEqual(struct.unpack_from('<I',p,8)[0],10200)
        self.assertEqual(p[16],14)
        state.update(playing=True,position=119500)
        self.assertEqual(struct.unpack_from('<I',state_packet(9,state,b'',4),8)[0],120000)
    def test_decode_table_and_event_allowlist(self):
        self.assertEqual(len(set(DECODE)),256)
        prefix='[10:11:1106/010203:1000:INFO:test.cc(5)] '
        e=parse_event(prefix+'"setPlayingPosition", 42.125',100000,2000,5000)
        self.assertEqual(e['position'],42125);self.assertEqual(e['at'],4000)
        self.assertIsNone(parse_event(prefix+'"musicurl", "private"',100000,2000,5000))
    def test_playback_pause_resume_seek_and_prefetch(self):
        s=PlaybackState();s.apply(dict(kind='track',at=1000,pid=10,track=TRACK))
        s.apply(dict(kind='load',at=1300,pid=10,id='123'))
        self.assertEqual(s.position_at(2300),1000)
        s.apply(dict(kind='candidate',at=2400,pid=10,track=dict(TRACK,id='456')))
        self.assertEqual(s.track['id'],'123')
        s.apply(dict(kind='seek',at=2500,pid=10,position=42000))
        s.apply(dict(kind='state',at=3000,pid=10,state=2))
        self.assertEqual(s.position_at(9000),42500)
        s.apply(dict(kind='state',at=10000,pid=10,state=1))
        self.assertEqual(s.position_at(11000),43500)
        s.apply(dict(kind='load',at=12000,pid=10,id='123'))
        self.assertEqual(s.position_at(12500),500)
    def test_child_exit_does_not_close_music(self):
        s=PlaybackState();s.apply(dict(kind='track',at=1,pid=10,track=TRACK))
        s.apply(dict(kind='exit_pid',at=2,pid=20,exited=20));self.assertIsNotNone(s.track)
        s.apply(dict(kind='exit_pid',at=3,pid=20,exited=10));self.assertIsNone(s.track)
    def test_spectrum_silence_tone_and_stereo_phase(self):
        self.assertEqual(Spectrum.analyze(np.zeros((2048,2)),48000),bytes(32))
        t=np.arange(2048)/48000;a=.2*np.sin(2*np.pi*1000*t)
        result=Spectrum.analyze(np.stack((a,-a),axis=1),48000)
        edges=np.geomspace(45,16000,33);peak=int(np.argmax(list(result)))
        self.assertTrue(edges[peak]<=1000<edges[peak+1]);self.assertGreater(max(result),100)
    def test_every_spectrum_band_responds_to_its_center_tone(self):
        # The original 2048-point grid leaves bands 2 and 5 permanently empty.
        # Exercise all display bands using real input tones, not injected bars.
        for rate in (44100,48000):
            t=np.arange(2048)/rate;edges=np.geomspace(45,16000,33)
            for band,hz in enumerate(np.sqrt(edges[:-1]*edges[1:])):
                for phase in (0.,np.pi/2):
                    wave=.2*np.sin(2*np.pi*hz*t+phase)
                    result=Spectrum.analyze(np.stack((wave,-wave),axis=1),rate)
                    self.assertGreater(result[band],190,(rate,band+1,hz))
                    self.assertLess(abs(result[band]-217),8,(rate,band+1,result[band]))
    def test_spectrum_broadband_and_low_band_level_follow_input(self):
        rng=np.random.default_rng(32)
        for rate in (44100,48000):
            values=Spectrum.analyze(rng.normal(0,.15,(2048,2)),rate)
            self.assertTrue(all(v>0 for v in values),list(values))
            t=np.arange(2048)/rate
            for band,hz in ((1,60),(4,103)):
                levels=[Spectrum.analyze(a*np.sin(2*np.pi*hz*t),rate)[band] for a in (0.,.02,.2)]
                self.assertEqual(levels[0],0);self.assertGreater(levels[1],80)
                self.assertGreater(levels[2]-levels[1],70)
    def test_v3_hid_and_backward_compatibility(self):
        self.assertEqual(decode_report(b'\x80H\x7f\x03G2'),('hello',3))
        self.assertEqual(decode_report(b'\x80H\x42\x07G2'),('music_page',7))
        self.assertEqual(decode_report(b'\x80M\x78\x56\x34\x12'),('music_ack',0x12345678))
        self.assertEqual(decode_report(b'\x80H\x7f\x02G2'),('hello',2))
    def test_transport_ack_retry_and_latest_track(self):
        service=MusicService(lambda _:None,lambda:None);service.active.set()
        service.sequence=10;service.blob=b'A'*100;service.state=dict(TRACK,position=0,playing=True,accurate=True,sampled=time.monotonic())
        class Device:
            def __init__(self):self.writes=[]
            def write(self,ep,p,timeout):self.writes.append(p);return len(p)
        d=Device()
        for _ in range(5):service.pump(d,1)
        self.assertEqual([p[2] for p in d.writes if p[2]!=4],[1,2,3])
        service.acknowledge(9);self.assertEqual(service.ack,0)
        service.acknowledge(10);self.assertEqual(service.ack,10)
        old=len(d.writes);service.pump(d,1);self.assertEqual(len(d.writes),old)
        service.sequence=11;service.blob=b'NEW';service.pump(d,1)
        self.assertEqual(d.writes[-1][2],1);self.assertEqual(struct.unpack_from('<I',d.writes[-1],4)[0],11)
    def test_capture_queue_is_bounded_and_rejects_bad_lengths(self):
        q=queue.Queue(2)
        Spectrum.read_packets(io.BytesIO(b''.join(struct.pack('<I',4)+bytes([i])*4 for i in range(10))),q)
        self.assertEqual(q.qsize(),2);self.assertEqual(q.get(),bytes([8])*4);self.assertEqual(q.get(),bytes([9])*4)
        for data in (struct.pack('<I',262148),struct.pack('<I',3)+b'abc',struct.pack('<I',8)+b'123'):
            Spectrum.read_packets(io.BytesIO(data),q);self.assertTrue(q.empty())
    def test_cache_budget_preserves_override_and_active_track(self):
        with tempfile.TemporaryDirectory() as folder:
            c=ResourceCache(folder)
            for name in ('1.cover','2.cover','1.override.lrc','other.txt'):(Path(folder)/name).write_bytes(b'x'*100)
            c.trim('2',100)
            self.assertFalse((Path(folder)/'1.cover').exists())
            for name in ('2.cover','1.override.lrc','other.txt'):self.assertTrue((Path(folder)/name).exists())
    def test_connection_diagnostics_and_usb_retry(self):
        s=MusicService(lambda _:None,lambda:None)
        self.assertIn('未连接',s.connection_text())
        s.bridge=SimpleNamespace(protocol_version=2);self.assertIn('过旧',s.connection_text())
        s.bridge.protocol_version=3;self.assertIn('未打开',s.connection_text())
        s.set_page(1);self.assertIn('等待网易云',s.connection_text())
        s.state=dict(TRACK,position=0,playing=True,accurate=True,sampled=time.monotonic());s.sequence=12
        self.assertIn('准备',s.connection_text())
        s.blob=b'A'*100
        class Device:
            fail=True
            def write(self,ep,data,timeout):
                if self.fail:raise OSError('USB test failure')
                return len(data)
        d=Device()
        with self.assertRaises(OSError):s.pump(d,1)
        self.assertIn('传输失败',s.connection_text());self.assertEqual(s._transfer,0)
        d.fail=False
        for _ in range(3):s.pump(d,1)
        self.assertEqual(s.sent_bytes,100);self.assertIn('等待副屏确认',s.connection_text())
        s.acknowledge(12);self.assertIn('已同步',s.connection_text())
        s.disconnected();self.assertFalse(s.active.is_set())
    def test_music_labels_have_embedded_chinese_glyphs(self):
        app=Path(__file__).resolve().parents[1]
        font=Path(os.environ.get('HUB_MUSIC_FONT',app/'ui/core/fonts/hub_font_cn.h'))
        glyphs=set(int(x,16) for x in re.findall(r'\{0x([0-9A-F]+),',font.read_text(encoding='utf-8')))
        for name in ('ui/core/hub_music.c','hub_ui.c'):
            chars=set(re.findall(r'[\u4e00-\u9fff]',(app/name).read_text(encoding='utf-8')))
            self.assertFalse({c for c in chars if ord(c) not in glyphs})
    def test_owner_handoff_and_page_rotation(self):
        s=MusicService(lambda _:None,lambda:None);s.claim_video()
        self.assertTrue(s.video_requested.is_set());self.assertFalse(s.owner.acquire(blocking=False))
        s.release_video();self.assertFalse(s.video_requested.is_set())
        s.set_page(5);self.assertEqual(s.rotation,2);self.assertTrue(s.active.is_set())
        s.disconnected();self.assertFalse(s.active.is_set())

if __name__=='__main__':unittest.main()
