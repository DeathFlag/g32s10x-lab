"""Bounded native RGB565/JPEG backdrops and antialiased RLE text masks."""
from __future__ import annotations
from io import BytesIO
import json
import os
from pathlib import Path
import re
import struct
import urllib.parse
import urllib.request
import zlib
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageOps, ImageFilter

MAX_ASSET = 3 * 1024 * 1024
JPEG_TARGET = 110 * 1024
JPEG_LIMIT = 156 * 1024
HEADER = struct.Struct('<4sBBHHHI')
STAMP = re.compile(r'\[(\d{1,3}):(\d{2})(?:[.:](\d{1,3}))?\]')

def parse_lrc(text):
    if len(text) > 512*1024:
        raise ValueError('歌词文件过大')
    offset = re.search(r'\[offset:([+-]?\d+)\]', text, re.I)
    offset = int(offset[1]) if offset else 0
    rows = {}
    for line in text.splitlines():
        stamps = list(STAMP.finditer(line))
        if not stamps:
            continue
        content = line[stamps[-1].end():].strip()
        content = re.sub(r'<\d+:\d+(?:\.\d+)?>', '', content)
        if not content:
            continue
        for stamp in stamps:
            ms = int(stamp[1])*60000+int(stamp[2])*1000+int((stamp[3] or '').ljust(3, '0'))+offset
            if 0 <= ms <= 86400000:
                rows.setdefault(ms, []).append(content[:240])
    return [(at, ' / '.join(dict.fromkeys(lines))) for at, lines in sorted(rows.items())][:256]

def fetch(url, limit, timeout=6):
    u = urllib.parse.urlsplit(url)
    hostname = (u.hostname or '').lower()
    if u.scheme not in ('http', 'https') or not (hostname == 'music.163.com' or hostname.endswith('.music.126.net') or hostname.endswith('.music.163.com')):
        raise ValueError('不支持的音乐资源地址')
    url = urllib.parse.urlunsplit(('https', u.netloc, u.path, u.query, ''))
    class Redirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, req, fp, code, msg, headers, newurl):
            host = urllib.parse.urlsplit(newurl).hostname or ''
            if not (host == 'music.163.com' or host.endswith('.music.126.net') or host.endswith('.music.163.com')):
                raise ValueError('资源重定向到非网易云域名')
            return super().redirect_request(req, fp, code, msg, headers, newurl)
    req = urllib.request.Request(url, headers={'User-Agent':'Mozilla/5.0', 'Referer':'https://music.163.com/'})
    with urllib.request.build_opener(Redirect).open(req, timeout=timeout) as r:
        data = r.read(limit+1)
    if len(data) > limit:
        raise ValueError('音乐资源过大')
    return data

class ResourceCache:
    def __init__(self, root=None):
        self.root = Path(root) if root else Path(os.environ['LOCALAPPDATA'])/'G32_Console/music'
        self.root.mkdir(parents=True, exist_ok=True)

    def load(self, track):
        sid = track['id']
        if not sid.isdigit():
            raise ValueError('无效歌曲 ID')
        messages=[];cover=None
        cp=self.root/(sid+'.cover')
        try:
            if cp.exists() and cp.stat().st_size <= 4*1024*1024:
                raw=cp.read_bytes()
            elif track.get('cover'):
                raw=fetch(track['cover'],4*1024*1024)
                self._save(cp,raw)
            else:
                raw=b''
            if raw:
                im=Image.open(BytesIO(raw))
                if im.width*im.height>8_000_000:raise ValueError('封面尺寸过大')
                cover=im.convert('RGB')
        except Exception:
            messages.append('封面暂不可用')
        override=self.root/(sid+'.override.lrc');lp=self.root/(sid+'.lrc')
        try:
            if override.exists():
                if override.stat().st_size>512*1024:raise ValueError('歌词文件过大')
                raw=override.read_bytes()
            elif lp.exists():
                if lp.stat().st_size>512*1024:raise ValueError('歌词文件过大')
                raw=lp.read_bytes()
            else:
                obj=json.loads(fetch('https://music.163.com/api/song/lyric?id='+sid+'&lv=-1&kv=-1&tv=-1',1024*1024))
                raw=str((obj.get('lrc') or {}).get('lyric') or '').encode('utf-8')
                if raw:self._save(lp,raw)
            rows=parse_lrc(raw.decode('utf-8-sig'))
        except Exception:
            rows=[];messages.append('歌词暂不可用')
        if not rows:rows=[(0,'暂无歌词，享受音乐')]
        self.trim(sid)
        return cover,rows,messages

    def trim(self, keep, budget=64*1024*1024):
        # Only downloaded numeric-ID resources; never remove user *.override.lrc.
        files=[]
        for p in self.root.iterdir():
            if re.fullmatch(r'[0-9]+\.(cover|lrc)',p.name):
                try:st=p.stat();files.append((st.st_mtime,p,st.st_size))
                except OSError:pass
        total=sum(x[2] for x in files)
        for _,p,size in sorted(files):
            if total<=budget:break
            if p.stem==keep:continue
            try:p.unlink();total-=size
            except OSError:pass

    @staticmethod
    def _save(path,data):
        temp=path.with_suffix(path.suffix+'.tmp');temp.write_bytes(data);temp.replace(path)

def font(size, bold=False):
    folder=Path(os.environ.get('SystemRoot',r'C:\Windows'))/'Fonts'
    for name in (('msyhbd.ttc','msyh.ttc','segoeui.ttf') if bold else ('msyh.ttc','segoeui.ttf')):
        if (folder/name).is_file():return ImageFont.truetype(str(folder/name),size)
    return ImageFont.load_default(size=size)

def wrap(text, f, width, count=2):
    rows=[];line=''
    for char in text:
        if char=='\n' or f.getlength(line+char)>width:
            rows.append(line);line='' if char=='\n' else char
            if len(rows)>=count:
                rows[-1]=rows[-1][:-1]+'…';return rows
        else:line+=char
    if line:rows.append(line)
    return rows[:count]

def text_mask(lines, width, height, size=30, bold=False):
    # Rasterize once on the PC; 4-bit coverage preserves antialiased CJK edges.
    im=Image.new('L',(width,height));d=ImageDraw.Draw(im);f=font(size,bold)
    rows=wrap(lines,f,width-12,2);spacing=size+9
    y=(height-len(rows)*spacing)//2
    for row in rows:
        box=d.textbbox((0,0),row,font=f);x=(width-d.textlength(row,font=f))/2
        d.text((x,y-box[1]),row,font=f,fill=255);y+=spacing
    return im

def rle_mask(im):
    a=((np.asarray(im,dtype=np.uint16)+8)//17).astype(np.uint8).ravel()
    # Explicit run boundaries avoid a Python iteration per blank pixel.
    edges=np.concatenate(([0],np.flatnonzero(a[1:]!=a[:-1])+1,[len(a)]))
    out=bytearray()
    for start,end in zip(edges[:-1],edges[1:]):
        n=int(end-start);value=int(a[start])
        while n>255:out.extend((255,value));n-=255
        if n:out.extend((n,value))
    return bytes(out)

def _render_asset(track,cover,lyrics,rotation,opacity):
    if rotation not in range(4):raise ValueError('无效屏幕方向')
    w,h=(854,480) if rotation&1 else (480,854);land=w>h
    if cover is not None:
        bg=ImageOps.fit(cover,(w,h),method=Image.Resampling.LANCZOS).filter(ImageFilter.GaussianBlur(3))
        bg=np.asarray(bg,dtype=np.float32)
    else:
        y=np.linspace(0,1,h)[:,None,None];x=np.linspace(0,1,w)[None,:,None]
        bg=np.broadcast_to(np.array([32,56,66])+(1-y)*np.array([23,12,6])+x*np.array([12,9,5]),(h,w,3)).copy()
    strength=max(.15,min(.75,float(opacity)))
    bg=bg*strength+np.array([8,12,16])*(1-strength)
    # A soft static scrim improves lyric contrast without a per-frame blur.
    scrim=(.82+.18*np.abs(np.linspace(-1,1,h)))[:,None,None]
    # Tiny ordered quantization dither prevents broad RGB565 gradient bands;
    # generated once on the PC, no animation or board-side cost.
    bayer=np.array([[0,8,2,10],[12,4,14,6],[3,11,1,9],[15,7,13,5]],dtype=np.float32)
    noise=(np.tile(bayer,(h//4+1,w//4+1))[:h,:w]/16-.5)[:,:,None]*np.array([8,4,8])
    background=bg*scrim
    a=np.clip(background+noise,0,255).astype(np.uint16)
    pixels=((a[:,:,0]>>3)<<11)|((a[:,:,1]>>2)<<5)|(a[:,:,2]>>3)
    raw=np.ascontiguousarray(np.rot90(pixels,-rotation),dtype='<u2').tobytes()
    rows=lyrics[:256]
    header=Image.new('L',(w-64,112 if not land else 74));draw=ImageDraw.Draw(header)
    title=font(29 if not land else 27,True);artist=font(17)
    name=wrap(track.get('title') or '网易云音乐',title,w-76,1)[0]
    who=wrap(track.get('artist') or 'THE HUB MUSIC',artist,w-76,1)[0]
    draw.text(((header.width-draw.textlength(name,font=title))/2,4),name,font=title,fill=255)
    draw.text(((header.width-draw.textlength(who,font=artist))/2,48),who,font=artist,fill=180)
    masks=bytearray()
    for at,mask in [(0,header)]+[(at,text_mask(text,w-64,80 if not land else 62,29 if not land else 27,True)) for at,text in rows]:
        data=rle_mask(mask);masks.extend(struct.pack('<IHHI',at,mask.width,mask.height,len(data)));masks.extend(data)
    return (rotation,len(rows),w,h),raw,background,bytes(masks)

def _assemble_asset(magic,dimensions,background,masks):
    rotation,count,w,h=dimensions
    blob=HEADER.pack(magic,rotation,1,count,w,h,len(background))+background+masks
    if len(blob)>MAX_ASSET:raise ValueError('歌词图层超过 3 MiB 限制')
    return blob

def _jpeg_background(background,rotation):
    pixels=np.ascontiguousarray(np.rot90(np.clip(background,0,255).astype(np.uint8),-rotation))
    image=Image.fromarray(pixels)
    for quality in (95,92,88,82,75,66,54,42):
        buffer=BytesIO()
        image.save(buffer,format='JPEG',quality=quality,subsampling=2,progressive=False)
        jpeg=buffer.getvalue()
        if len(jpeg)<=JPEG_TARGET:return jpeg
    return jpeg if len(jpeg)<=JPEG_LIMIT else None

def build_asset(track,cover,lyrics,rotation=0,opacity=.5):
    dimensions,raw,_,masks=_render_asset(track,cover,lyrics,rotation,opacity)
    return _assemble_asset(b'MUS1',dimensions,raw,masks)

def build_asset_pair(track,cover,lyrics,rotation=0,opacity=.5):
    """Build the legacy fallback and a compact backdrop using the same masks."""
    dimensions,raw,background,masks=_render_asset(track,cover,lyrics,rotation,opacity)
    legacy=_assemble_asset(b'MUS1',dimensions,raw,masks)
    jpeg=_jpeg_background(background,rotation)
    compact=_assemble_asset(b'MUS2',dimensions,jpeg,masks) if jpeg else None
    return legacy,compact

def asset_packets(sequence,blob,chunk=8192):
    yield struct.pack('<BBBBIII',0xaf,0x70,1,1,sequence,len(blob),zlib.crc32(blob))
    for offset in range(0,len(blob),chunk):
        yield struct.pack('<BBBBII',0xaf,0x70,2,1,sequence,offset)+blob[offset:offset+chunk]
    yield struct.pack('<BBBBI',0xaf,0x70,3,1,sequence)

def state_packet(sequence,state,levels,now,offset_ms=0,spectrum_valid=True):
    flags=0;pos=duration=0
    if state:
        flags=2|(1 if state.get('playing') else 0)|(8 if state.get('accurate') else 0)
        pos=int(state['position']+((now-state['sampled'])*1000 if state.get('playing') else 0)+offset_ms)
        duration=state.get('duration',0);pos=max(0,min(pos,duration or 86400000))
    if spectrum_valid:flags|=4
    return struct.pack('<BBBBIIIB',0xaf,0x70,4,1,sequence,pos,duration,flags)+bytes(levels[:32]).ljust(32,b'\0')
