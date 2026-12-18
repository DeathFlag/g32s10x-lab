"""Music-space service. Owns data processing; shares one USB writer with Sender."""
from __future__ import annotations
import json
import os
from pathlib import Path
import queue
import struct
import subprocess
import sys
import threading
import time
import numpy as np
from hub_music_source import NetEaseSource
from hub_music_assets import ResourceCache, build_asset_pair, asset_packets, state_packet

class Spectrum:
    def __init__(self, active, stopped, process_id=lambda:0):
        self.active,self.stopped,self.process_id=active,stopped,process_id
        self.packets=0
        self.values=bytes(32);self.valid=False;self.device='';self.error=''
        self.thread=threading.Thread(target=self.run,name='G32-Music-Spectrum',daemon=True)

    @staticmethod
    def analyze(samples,rate):
        if samples.ndim==1:samples=samples[:,None]
        n=len(samples)
        if n<64:return bytes(32)
        samples=np.nan_to_num(samples,nan=0.,posinf=0.,neginf=0.)
        edges=np.geomspace(45,min(16000,rate*.45),33)
        # Zero-pad this SAME capture window until the FFT grid fits even the
        # narrowest display band (8192 points for 2048 samples at 48 kHz).
        # This interpolates the windowed spectrum; it does not add captured
        # samples, latency, or independent low-frequency resolution. With the
        # old 23.4375 Hz grid, bands 2 and 5 contained no bins and stayed zero.
        minimum=int(np.ceil(rate/np.min(np.diff(edges))))
        fft_size=1 << (max(n,minimum)-1).bit_length()
        spectrum=np.fft.rfft(samples*np.hanning(n)[:,None],n=fft_size,axis=0)
        power=np.mean(np.abs(spectrum)**2,axis=1)/(n*n/16)
        freq=np.fft.rfftfreq(fft_size,1/rate)
        cuts=np.searchsorted(freq,edges)
        out=[]
        for first,last in zip(cuts[:-1],cuts[1:]):
            bins=power[first:last]
            db=10*np.log10(max(float(np.max(bins)) if len(bins) else 0.,1e-10))
            out.append(round(max(0,min(255,(db+65)*255/60))))
        return bytes(out)

    @staticmethod
    def read_packets(pipe, chunks):
        """Bounded latest-only PCM queue; raw samples are never written to disk."""
        try:
            while True:
                header=pipe.read(4)
                if len(header)!=4:break
                size=struct.unpack('<I',header)[0]
                if not size or size>262144 or size%4:break
                data=pipe.read(size)
                if len(data)!=size:break
                try:chunks.put_nowait(data)
                except queue.Full:
                    try:chunks.get_nowait()
                    except queue.Empty:pass
                    try:chunks.put_nowait(data)
                    except queue.Full:pass
        except (OSError,ValueError):pass

    def run(self):
        bundle_root = Path(getattr(sys, '_MEIPASS', Path(__file__).resolve().parent))
        helper = bundle_root / 'G32MusicCapture.exe'
        if not helper.is_file():
            helper = Path(sys.executable).with_name('G32MusicCapture.exe')
        while not self.stopped.is_set():
            if not self.active.wait(.2):continue
            pid=self.process_id()
            if not pid:self.stopped.wait(.2);continue
            process=None;reader=None
            try:
                process=subprocess.Popen([str(helper),str(pid)],stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE,stderr=subprocess.PIPE,creationflags=subprocess.CREATE_NO_WINDOW)
                chunks=queue.Queue(maxsize=2)
                reader=threading.Thread(target=self.read_packets,args=(process.stdout,chunks),daemon=True)
                reader.start();history=np.zeros((2048,2),dtype=np.float32)
                self.device='网易云音乐 · 进程音频';self.error='';last_fft=0.
                while self.active.is_set() and not self.stopped.is_set() and pid==self.process_id():
                    try:data=chunks.get(timeout=.15)
                    except queue.Empty:
                        self.values=bytes(32);self.valid=False
                        if process.poll() is not None:
                            raise RuntimeError(process.stderr.read(2048).decode('utf-8','replace').strip() or '音频采集已退出')
                        continue
                    values=np.frombuffer(data,dtype='<i2').reshape(-1,2)[-2048:].astype(np.float32)/32768.
                    history=np.concatenate((history[len(values):],values));self.packets+=1
                    now=time.monotonic()
                    if now-last_fft>=.035:
                        self.values=self.analyze(history,48000);self.valid=True;last_fft=now
            except Exception as exc:
                self.error=str(exc)[:160];self.stopped.wait(1)
            finally:
                self.values=bytes(32);self.valid=False
                if process:
                    try:process.stdin.close();process.wait(timeout=2)
                    except (OSError,subprocess.TimeoutExpired):process.kill();process.wait()
                    if reader:reader.join(timeout=1)
                    for pipe in (process.stdout,process.stderr):pipe.close()

MUSIC_JPEG = 1
MUSIC_HOME_SPECTRUM = 2


class MusicService:
    def __init__(self,log,backend,vid=0xa108,pid=0xad13):
        self.log,self.backend,self.vid,self.pid=log,backend,vid,pid
        self.stop=threading.Event();self.active=threading.Event();self.video_requested=threading.Event()
        self._capture_spectrum=threading.Event();self._features=0
        self.owner=threading.Lock();self.lock=threading.Lock();self.bridge=None
        self.usb_error='';self.sent_bytes=0;self._waiting_ack=False
        self.rotation=0;self.state=None;self.message='等待网易云音乐';self.asset_info=''
        self.sequence=0;self.blob=None;self.jpeg_blob=None;self.key=None;self.ack=0
        self._transfer=0;self._iterator=None;self._using_jpeg=False;self._jpeg_attempted=False
        self._transfer_bytes=0
        self._retry_build=0.;self._last_status=0.;self._ack_deadline=0.;self._build_key=None;self._sent_key=None
        if getattr(sys, 'frozen', False):
            cfg_dir = Path(os.environ.get('LOCALAPPDATA') or Path.home()) / 'G32_Console'
            cfg_dir.mkdir(parents=True, exist_ok=True)
            self.config_path = cfg_dir / 'hub_music.json'
        else:
            self.config_path = Path(__file__).with_name('hub_music.json')
        try:self.config=json.loads(self.config_path.read_text(encoding='utf-8'))
        except (OSError,ValueError):self.config={}
        try:
            self.offset=int(max(-5000,min(5000,float(self.config.get('offset_ms',0)))))
            self.opacity=float(max(.15,min(.75,float(self.config.get('background_opacity',.5)))))
            self.prefer_lossless=bool(self.config.get('prefer_lossless',False))
        except (ValueError,TypeError,AttributeError):
            self.config={};self.offset=0;self.opacity=.5;self.prefer_lossless=False
        self._audio_pid=0
        self.spectrum=Spectrum(self._capture_spectrum,self.stop,lambda:self._audio_pid);self.jobs=queue.Queue(maxsize=1)
        self.threads=[threading.Thread(target=f,name=n,daemon=True) for f,n in (
            (self.poll,'G32-Music-Source'),(self.build,'G32-Music-Assets'),(self.transport,'G32-Music-USB'))]

    def start(self):
        self.spectrum.thread.start()
        for t in self.threads:t.start()

    def set_page(self,value):
        active=bool(value&1);rotation=(value>>1)&3
        with self.lock:
            changed=rotation!=self.rotation or active!=self.active.is_set()
            self.rotation=rotation
            if changed:
                self.ack=0;self._transfer=0;self.sent_bytes=0;self._waiting_ack=False
                self._jpeg_attempted=False;self._transfer_bytes=0
            if active:self.active.set()
            else:self.active.clear()
            self._update_capture()
        if changed and active:self.log("音乐空间：副屏已进入音乐页")

    def _update_capture(self):
        if self.active.is_set() or self._features & MUSIC_HOME_SPECTRUM:
            self._capture_spectrum.set()
        else:
            self._capture_spectrum.clear()

    def set_features(self,features):
        with self.lock:
            self._features=features
            self._update_capture()

    def _needs_transport(self):
        return self.active.is_set() or bool(self._features & MUSIC_HOME_SPECTRUM and self.spectrum.valid)

    def acknowledge(self,sequence):
        with self.lock:
            if sequence==self.sequence:
                self.ack=sequence;self._waiting_ack=False;self.usb_error=''

    def disconnected(self):
        with self.lock:
            self.active.clear();self._features=0;self._update_capture()
            self.ack=0;self._transfer=0;self._jpeg_attempted=False
            self._waiting_ack=False;self._transfer_bytes=0

    def request_page(self,page=1):
        if not self.bridge or self.bridge.protocol_version==0:
            self.log('音乐空间：尚未连接副屏快捷控制，请检查 USB 连接。');return False
        if self.bridge.protocol_version<3:
            self.log('音乐空间需要板端 v2.16 或更新固件，请先升级固件。');return False
        self.bridge.request_music_page(page)
        return True

    def connection_text(self):
        if not self.bridge or self.bridge.protocol_version==0:return '副屏未连接，请检查 USB 连接'
        if self.bridge.protocol_version<3:return '板端版本过旧，需要 v2.16 或更新固件'
        if not self.active.is_set():return '音乐页未打开，请点击「在副屏打开」'
        if self.usb_error:return '音乐传输失败：'+self.usb_error
        if not self.state:return '副屏已连接，等待网易云播放歌曲'
        if self.blob is None:return self.asset_info if '失败' in self.asset_info else '正在准备封面和歌词'
        if self.ack==self.sequence:return '副屏已同步 · '+('播放中' if self.state.get('playing') else '已暂停')
        if self._waiting_ack:return '素材已发送，等待副屏确认'
        return '正在传输封面和歌词：%d%%'%min(100,self.sent_bytes*100//(self._transfer_bytes or len(self.blob)))

    def configure(self,offset=None,opacity=None,prefer_lossless=None):
        with self.lock:
            if offset is not None:self.offset=int(max(-5000,min(5000,offset)))
            if opacity is not None:self.opacity=float(max(.15,min(.75,opacity)))
            if prefer_lossless is not None:
                val=bool(prefer_lossless)
                if val!=self.prefer_lossless:
                    self.prefer_lossless=val
                    self.ack=0;self._transfer=0;self._jpeg_attempted=False;self._waiting_ack=False
            self.config.update(offset_ms=self.offset,background_opacity=self.opacity,
                               prefer_lossless=self.prefer_lossless)
            self.config_path.write_text(json.dumps(self.config,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')

    def claim_video(self):
        self.video_requested.set()
        if not self.owner.acquire(timeout=4):
            self.video_requested.clear();raise RuntimeError('音乐 USB 会话尚未释放，请稍后重试')

    def release_video(self):
        self.owner.release();self.video_requested.clear()

    def poll(self):
        source=NetEaseSource()
        while not self.stop.is_set():
            try:
                state=source.poll()
                self._audio_pid=source.state.pid if state else 0
                with self.lock:
                    self.state=state
                    self.message=(state['title']+' · '+state['artist']) if state else '等待网易云音乐播放'
                    key=(state['id'],state['title'],state['artist'],self.rotation,self.opacity) if state else None
                    if key!=self.key:
                        self.key=key;self.blob=self.jpeg_blob=None;self.ack=0;self._transfer=0
                        self.sent_bytes=0;self._waiting_ack=False;self.asset_info=''
                        self._jpeg_attempted=False;self._transfer_bytes=0
                        self.sequence=(self.sequence+1)&0xffffffff or 1
                    build=state and self.active.is_set() and (key!=self._build_key or (self.blob is None and time.monotonic()>=self._retry_build))
                    if build:
                        self._build_key=key;self._retry_build=time.monotonic()+30;job=(key,self.sequence,dict(state),self.rotation,self.opacity)
                if build:
                    try:self.jobs.get_nowait()
                    except queue.Empty:pass
                    self.jobs.put_nowait(job)
            except Exception as exc:
                self._audio_pid=0
                with self.lock:self.state=None
                self.message='音乐读取暂不可用：'+str(exc)[:120]
            self.stop.wait(.15)

    def build(self):
        cache=ResourceCache()
        while not self.stop.is_set():
            try:job=self.jobs.get(timeout=.2)
            except queue.Empty:continue
            key,seq,track,rotation,opacity=job
            try:
                cover,rows,messages=cache.load(track)
                blob,jpeg_blob=build_asset_pair(track,cover,rows,rotation,opacity)
                with self.lock:
                    if key==self.key and seq==self.sequence:
                        self.blob=blob;self.jpeg_blob=jpeg_blob;self.asset_info=' / '.join(messages) or ('歌词 %d 行 · 背景已缓存'%len(rows))
                self.log('音乐空间：'+track['title']+'，'+(' / '.join(messages) or '%d 行歌词就绪'%len(rows)))
            except Exception as exc:
                self.asset_info='音乐素材生成失败：'+str(exc)[:120]
                self.log(self.asset_info)

    def pump(self,dev,ep,limit=1):
        """Only the owner thread may call. At most `limit` asset chunks/frame."""
        now=time.monotonic()
        with self.lock:
            if not self._needs_transport():return
            seq,blob,state,ack=self.sequence,self.blob,self.state,self.ack
            if now-self._last_status>=.035:
                packet=state_packet(seq,state,self.spectrum.values,now,self.offset,self.spectrum.valid)
                self._write_packet(dev,ep,packet)
                self._last_status=now
            if not self.active.is_set() or not blob or ack==seq:return
            if seq!=self._transfer or (self._iterator is None and now>=self._ack_deadline):
                self._using_jpeg=bool(not self.prefer_lossless and self.jpeg_blob
                                      and self._features & MUSIC_JPEG
                                      and not self._jpeg_attempted)
                selected=self.jpeg_blob if self._using_jpeg else blob
                self._transfer=seq;self._iterator=iter(asset_packets(seq,selected))
                self._transfer_bytes=len(selected);self.sent_bytes=0;self._waiting_ack=False
            for _ in range(limit):
                if self._iterator is None:break
                packet=next(self._iterator,None)
                if packet is None:break
                self._write_packet(dev,ep,packet)
                if packet[2]==2:self.sent_bytes+=len(packet)-12
                elif packet[2]==3:
                    self._iterator=None;self._waiting_ack=True
                    # An older decoder or a rejected JPEG gets the same track and masks
                    # as MUS1 once the normal commit ACK window expires.
                    if self._using_jpeg:self._jpeg_attempted=True
                    self._ack_deadline=time.monotonic()+(2 if self._using_jpeg else 5)

    def _write_packet(self,dev,ep,packet):
        try:
            if dev.write(ep,packet,timeout=800)!=len(packet):raise OSError('音乐数据报文未完整发送')
            self.usb_error=''
        except Exception as exc:
            self.usb_error=str(exc)[:120];self._transfer=0
            raise

    def transport(self):
        import usb.core,usb.util
        while not self.stop.is_set():
            if not self._needs_transport() or self.video_requested.is_set():self.stop.wait(.05);continue
            if not self.owner.acquire(timeout=.1):continue
            dev=None
            try:
                if self.video_requested.is_set():continue
                dev=usb.core.find(idVendor=self.vid,idProduct=self.pid,backend=self.backend())
                if dev is None:raise OSError('副屏未连接')
                cfg=dev.get_active_configuration();intf=cfg[(0,0)]
                ep=next(e.bEndpointAddress for e in intf if usb.util.endpoint_direction(e.bEndpointAddress)==usb.util.ENDPOINT_OUT)
                usb.util.claim_interface(dev,0)
                while self._needs_transport() and not self.video_requested.is_set() and not self.stop.is_set():
                    self.pump(dev,ep,2);self.stop.wait(.02)
            except Exception as exc:
                self.usb_error=str(exc)[:120]
                with self.lock:self._transfer=0
                self.stop.wait(.25)
            finally:
                if dev:
                    try:usb.util.release_interface(dev,0);usb.util.dispose_resources(dev)
                    except Exception:pass
                self.owner.release()

def open_music_window(app):
    import tkinter as tk
    from tkinter import ttk
    old=getattr(app,'music_window',None)
    if old and old.winfo_exists():old.deiconify();old.lift();return
    music=app._music;w=tk.Toplevel(app.root);app.music_window=w
    w.title('THE HUB · 音乐空间 / MUSIC DECK');w.geometry('560x530');w.configure(bg='#0d1822')
    def label(text,size,color='#e2edf4'):
        item=tk.Label(w,text=text,bg='#0d1822',fg=color,font=('Microsoft YaHei UI',size),wraplength=490)
        item.pack(pady=7,padx=24);return item
    label('THE HUB · 音乐空间',17,'#e6c373')
    status=label('正在读取网易云音乐…',12)
    detail=label('',9,'#8ca8bc')
    row=tk.Frame(w,bg='#0d1822');row.pack(pady=9)
    for text,page in [('在副屏打开',1),('返回副屏主页',0),('返回投屏画面',2)]:
        ttk.Button(row,text=text,command=lambda p=page:music.request_page(p)).pack(side='left',padx=5)
    qrow=tk.Frame(w,bg='#0d1822');qrow.pack(pady=6)
    v_lossless=tk.BooleanVar(value=music.prefer_lossless)
    tk.Checkbutton(qrow,text='无损封面模式（USB 2.0 高速直传 RGB565；取消则为高画质 Q95 JPEG）',
                   variable=v_lossless,bg='#0d1822',fg='#cde0ec',selectcolor='#142636',
                   activebackground='#0d1822',activeforeground='#e6c373',
                   font=('Microsoft YaHei UI',9),
                   command=lambda:music.configure(prefer_lossless=v_lossless.get())).pack()
    label('歌词同步偏移（毫秒，正值让歌词提前）',10,'#b8d0e0')
    off=tk.Scale(w,from_=-3000,to=3000,resolution=100,orient='horizontal',length=460,
                 bg='#0d1822',fg='#e2edf4',troughcolor='#162a3a',highlightthickness=0)
    off.set(music.offset);off.pack();off.bind('<ButtonRelease-1>',lambda e:music.configure(offset=off.get()))
    label('封面背景强度（%）',10,'#b8d0e0')
    bg=tk.Scale(w,from_=20,to=70,resolution=5,orient='horizontal',length=460,
                bg='#0d1822',fg='#e2edf4',troughcolor='#162a3a',highlightthickness=0)
    bg.set(round(music.opacity*100));bg.pack();bg.bind('<ButtonRelease-1>',lambda e:music.configure(opacity=bg.get()/100))
    def refresh():
        if not w.winfo_exists():return
        status.configure(text=music.message)
        mode_tag='无损 RGB565' if music.prefer_lossless else '高画质 Q95 JPEG'
        detail.configure(text=music.connection_text()+'\n封面模式：'+mode_tag+' · '+music.asset_info+
                         ('\n频谱：'+music.spectrum.error if music.spectrum.error else ('\n'+music.spectrum.device if music.spectrum.device else '')))
        w.after(500,refresh)
    refresh()
