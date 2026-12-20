"""AETHER 5.1. Run with Python, Pillow, NumPy and the Noto Sans/Serif SC
variable fonts (OFL). Geometry is also emitted for the native hit map.
No reference image or external project tree is read by the renderer.
"""
import argparse
import io
import math
from functools import lru_cache
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

S = 4
GOLD, LIGHT, WHITE, GREY = '#dfbf87', '#fae4b6', '#f1f0e9', '#acb5bf'
ACTIONS = ['PREV', 'PLAY', 'NEXT', 'FILES', 'NOTES', 'CALC', 'MUSIC',
           'SETTINGS', 'RETURN', 'THEME_SWITCH']
LABELS = ['上一首', '播放暂停', '下一首', '文件管理', '记事本', '计算器', '音乐空间',
          '副屏设置', '返回投屏', 'ANCHOR']


class Layout:
    def __init__(self, land):
        self.land = land
        self.size = (854, 480) if land else (480, 854)
        self.clock = (216, 193, 170) if land else (240, 214, 190)
        self.gears = (124, 124, 80, 76) if land else (137, 137, 86, 83)
        self.balance = (172, 218, 88, 88) if land else (191, 242, 98, 98)
        self.gauges = (430, 77, 394, 64) if land else (26, 422, 428, 61)
        self.media = (430, 156, 394, 72) if land else (26, 496, 428, 70)
        self.status = (430, 388, 394, 56) if land else (26, 778, 428, 48)
        self.modal = (147, 39, 560, 402) if land else (32, 164, 416, 526)
        x, y, w, h = self.media
        cx, cy = x + w // 2, y + h // 2
        self.buttons = [(x+4, cy-23, w//2-47, 46), (cx-32, cy-32, 64, 64),
                        (cx+43, cy-23, w//2-47, 46)]
        for i in range(4):
            a, b = round(i*(w+8)/4), round((i+1)*(w+8)/4)
            self.buttons.append((x+a, 244 if land else 582, b-a-8, 77 if land else 72))
        self.buttons += ([(30, 388, 180, 56), (222, 388, 180, 56), (430, 332, 394, 45)]
                         if land else [(26, 670, 208, 55), (246, 670, 208, 55), (26, 730, 428, 44)])
        self.tracks = ([(251, 161, 118, 130), (484, 161, 118, 130)] if land else
                       [(94, 286, 118, 254), (267, 286, 118, 254)])
        x, y, w, h = self.modal
        self.close = x+w-60, y+12, 44, 44
        k = (w-60)//2
        self.options = [(x+25, y+h-127, k, 44), (x+35+k, y+h-127, k, 44),
                        (x+25, y+h-72, w-50, 46)]

    def columns(self):
        x, y, w, h = self.gauges
        return [x + round((i+.5)*w/3) for i in range(3)]


def initializer(row):
    return '{' + ', '.join(map(str, row)) + '}'


def geometry(layouts):
    rows = ['/* Generated with the plates by generate_photo_assets.py */',
            'static const steam_layout_t layouts[2] = {']
    for l in layouts:
        rows += ['    {', '        %s,' % ', '.join(map(str, l.clock)),
                 '        %s, %s, %s,' % tuple(map(initializer, (l.balance, l.gears, l.gauges))),
                 '        %d, %s,' % (l.status[1]+l.status[3]//2, initializer(l.columns())),
                 '        %s, %s,' % (initializer(l.modal), initializer(l.close)),
                 '        {%s},' % ', '.join(map(initializer, l.tracks)),
                 '        {%s}' % ', '.join(map(initializer, l.options)), '    },']
    rows += ['};', 'static const hub_button_t buttons[2][STEAM_BUTTONS] = {']
    for l in layouts:
        rows.append('    {')
        for box, action, label in zip(l.buttons, ACTIONS, LABELS):
            if action == 'THEME_SWITCH':
                rows.append('#if HUB_THEME_BUNDLE')
            rows.append('        {%s, HUB_%s, "%s"},' % (', '.join(map(str, box)), action, label))
        rows += ['#endif', '    },']
    return '\n'.join(rows+['};', ''])


def px(*args):
    return tuple(round(v*S) for v in args)


@lru_cache(None)
def font(size, weight=500, serif=False):
    family = 'Serif' if serif else 'Sans'
    f = ImageFont.truetype(str(FONTS / ('Noto%sSC-VF.ttf' % family)), round(size*S))
    f.set_variation_by_axes([weight])
    return f


def text(im, x, y, label, size, color=WHITE, weight=500, tracking=0):
    f = font(size, weight, bool(tracking))
    d = ImageDraw.Draw(im)
    if tracking:
        w = sum(f.getlength(ch)/S for ch in label) + tracking*(len(label)-1)
        x -= w/2
        for ch in label:
            d.text(px(x, y), ch, color, f, anchor='lm')
            x += f.getlength(ch)/S+tracking
    else:
        a,b,c,e = f.getbbox(label)
        d.text((round(x*S-(a+c)/2), round(y*S-(b+e)/2)), label, color, f)


def line(im, coords, color, width=1):
    ImageDraw.Draw(im).line(px(*coords), color, max(1, round(width*S)), joint='curve')


def disk(im, x, y, r, color):
    ImageDraw.Draw(im).ellipse(px(x-r, y-r, x+r, y+r), color)


def gradient(size, stops, horizontal=False):
    w,h = size
    colors = [tuple(bytes.fromhex(v)) for v in stops]
    n = w if horizontal else h
    value = np.array([np.interp(np.linspace(0, len(stops)-1, n),
                                np.arange(len(stops)), col) for col in zip(*colors)], dtype=np.uint8).T
    return Image.fromarray(value.reshape((1,n,3) if horizontal else (n,1,3))).resize(size)


def plate(im, box, radius, colors, horizontal=False):
    x,y,w,h = box
    size = px(w,h)
    mask = Image.new('L', size)
    ImageDraw.Draw(mask).rounded_rectangle((0,0,size[0]-1,size[1]-1), round(radius*S), 255)
    src = gradient(size, colors, horizontal) if isinstance(colors, list) else colors
    im.paste(src, px(x,y), mask)


def inset(box, d):
    x,y,w,h = box
    return x+d,y+d,w-2*d,h-2*d


def screw(im,x,y,r,a,gold=False):
    for k,col in [(1.1,'#675c4b'),(1,'#080a0c'),(.72,'#735d40' if gold else '#525860'),
                  (.59,'#dbbd83' if gold else '#95989b')]:
        disk(im,x,y,k*r,col)
    dx,dy = .62*r*math.cos(a),.62*r*math.sin(a)
    line(im,(x-dx,y-dy,x+dx,y+dy),'#08090d',1.2)
    line(im,(x-dx,y-dy+.7,x+dx,y+dy+.7),'#ecdcc0',.35)


def key(im, box, warm=False):
    x,y,w,h = box
    plate(im,(x,y+2,w,h),9,'#040608')
    plate(im,box,9,['dfba78','947850','ddbb7b'] if warm else ['535861','272a31','393e44'])
    plate(im,inset(box,1),8,['493e31','2a251f','211d1a'] if warm else ['30343b','1e2127','16191f'])
    line(im,(x+9,y+2,x+w-9,y+2),'#89765d' if warm else '#55585e',.5)


def well(im, box):
    x,y,w,h = box
    plate(im,(x,y+1,w,h),10,'#57534a')
    plate(im,box,10,'#030507')
    plate(im,inset(box,1.3),9,['080a0c','101317'])


def tool(im,i,x,y):
    c='#e0d9ca'
    def path(*points):
        line(im,[v+(x if j%2==0 else y) for j,v in enumerate(points)],c,1.55)
    if i==0:
        path(-10,7,-10,-7,-3,-7,0,-4,8,-4,8,-1)
        path(-10,7,-7,-1,10,-1,7,7,-10,7)
    elif i==3:
        path(-6,6,-6,-6,8,-10,8,3)
        path(-6,-2,8,-6)
        for dx,dy in [(-8,6),(6,3)]:
            disk(im,x+dx,y+dy,2.9,c)
    else:
        plate(im,(x-8,y-10,16,20),2.1,c)
        plate(im,(x-6.5,y-8.5,13,17),1,'#262930')
        if i==1:
            path(-4,-5,4,-5)
            path(-4,0,4,0)
            path(-4,5,0,5)
        else:
            path(-5,-2,5,-2,5,-6,-5,-6,-5,-2)
            for dx in (-4,0,4):
                for dy in (2,6):
                    disk(im,x+dx,y+dy,1,c)


def play(im,x,y):
    for r,cols in [(34,['454951','3b3e43']),(32.7,['08090b']*2),
                   (31,['7b6038','fce2ab','846a44']),(27,['241b14']*2),
                   (25.5,['f6dca6','977647']),(24.5,['373a41','191c21','0f1013'])]:
        plate(im,(x-r,y-r,2*r,2*r),r,cols)
    for i in range(96):
        a = i*math.pi/48
        line(im,[v for r in (27.5,30.4) for v in (x+r*math.sin(a),y-r*math.cos(a))],'#503f28',.8)
    ImageDraw.Draw(im).polygon(px(x-9,y-7.5,x+1,y,x-9,y+7.5),LIGHT)
    for dx in (3,7):
        line(im,(x+dx,y-7,x+dx,y+7),LIGHT,2.3)


def home(l):
    w,h = l.size
    rng = np.random.default_rng(516+w)
    y,x = np.ogrid[:h,:w]
    g = 26 - 8*x/w - 6*y/h + 3*np.sin((x/w-y/h)*6)
    g += rng.normal(0,1.3,(1,w)) + rng.normal(0,.55,(h,w))
    im = Image.fromarray(np.clip(g[:,:,None]+[1,4,10],0,255).astype('uint8')).resize(px(w,h))
    plate(im,(7,7,w-14,h-14),12,['887a60','32363d','50545a','373838','887456'],True)
    # Restore the brushed case within the hairline.
    inner = Image.fromarray(np.clip(g[:,:,None]+[1,4,10],0,255).astype('uint8')).resize(px(w,h))
    plate(im,(8,8,w-16,h-16),11,inner.crop(px(8,8,w-8,h-8)))
    for i in range(4):
        screw(im,w-18 if i&1 else 18,h-18 if i&2 else 18,4.4,.6+i*1.1)
    if l.land:
        text(im,627,41,'AETHER',27,LIGHT,650,7)
        for x,a in [(515,-85),(739,85)]:
            line(im,(x,45,x+a,45),'#967e56',.65)
            ImageDraw.Draw(im).polygon(px(x-3,45,x,42,x+3,45,x,48),GOLD)
    for box in (l.gauges,l.status):
        well(im,box)
        x,y,w,h = box
        for i in (1,2):
            u = x+round(w*i/3)
            line(im,(u,y+10,u,y+h-10),'#363941',.85)
    x,y,w,h = l.gauges
    for cx,label in zip(l.columns(),['CPU','空闲内存','USB']):
        start = cx - (52 if l.land else 57)
        text(im,start+font(12,600).getlength(label)/(2*S),y+14,label,12,GREY,600)
        plate(im,(start,y+h-10,2*(cx-start),3),1.5,'#30343a')
    well(im,l.media)
    for i, (x,y,w,h) in enumerate(l.buttons[:9]):
        cx,cy = x+w/2,y+h/2
        if i==1:
            play(im,cx,cy)
            continue
        key(im,(x,y,w,h),i==8)
        if i<3:
            text(im,cx+14,cy,LABELS[i],16)
            dx = 1 if i==0 else -1
            ax = cx-35
            line(im,(ax-6*dx,cy-6,ax-6*dx,cy+6),GOLD,2)
            ImageDraw.Draw(im).polygon(px(ax-5*dx,cy,ax+5*dx,cy-6,ax+5*dx,cy+6),GOLD)
        elif i<7:
            tool(im,i-3,cx,cy-14)
            text(im,cx,cy+16,LABELS[i],16,'#e3e5e7')
        else:
            text(im,cx+12,cy,LABELS[i],17,LIGHT if i==8 else WHITE)
            ax=cx-47
            if i==7:
                for dy,dx in [(-5,-3),(0,4),(5,-4)]:
                    line(im,(ax-8,cy+dy,ax+8,cy+dy),GREY,1.4)
                    disk(im,ax+dx,cy+dy,2.5,GREY)
                    disk(im,ax+dx,cy+dy,1.1,'#22252a')
            else:
                plate(im,(ax-9,cy-7,18,13),2,LIGHT)
                plate(im,(ax-7.6,cy-5.6,15.2,10.2),1,'#2b261f')
                line(im,(ax,cy+6,ax,cy+9),LIGHT,1.4)
                line(im,(ax-5,cy+9,ax+5,cy+9),LIGHT,1.4)
    dial(im,l)
    return im


def regulator(l):
    ox,oy,w,h = l.modal
    im=Image.new('RGB',px(w,h),'#080810')
    plate(im,(0,0,w,h),16,['eac788','856845','ceaa72','9d825a'],True)
    plate(im,(1.3,1.3,w-2.6,h-2.6),15,['30343a','191d23','191c22'],True)
    ImageDraw.Draw(im).rounded_rectangle(px(5,5,w-5,h-5),11*S,outline='#606164',width=2)
    text(im,66,34,'副屏设置',20)
    text(im,170,33,'REGULATOR',12,LIGHT,600,1.5)
    line(im,(21,65,w-21,65),'#60574b',.75)
    for i,(x,y,tw,th) in enumerate(l.tracks):
        cx=x-ox+tw//2
        top=y-oy
        text(im,cx-35,top-28,'亮度' if i else '音量',17)
        well(im,(cx-26,top-10,52,th+20))
        plate(im,(cx-14,top-3,28,th+6),5,['242a34','10141b','23282f'],True)
        for j in range(11):
            yy=top+(th-1)*j/10
            major=j%5==0
            for sign in (-1,1):
                line(im,(cx+sign*33,yy,cx+sign*(44 if major else 38),yy),
                     GOLD if major else '#80848a',1.2 if major else .65)
    return im

def dial(im,l):
    cx,cy,r=l.clock
    u=r/170
    size=2*r*S+1
    y,x=np.ogrid[-r*S:r*S+1,-r*S:r*S+1]
    x=x.astype('f')/(u*S)
    y=y.astype('f')/(u*S)
    d=np.hypot(x,y)
    a=np.arctan2(y,x)
    shine=.5+.5*np.sin(3*a+1.2)
    light=np.clip(.45-(x+y)/420,0,1)
    grain=np.sin(d*4.4)
    patina=np.sin(d*1.7)
    face=np.zeros((size,size,3),dtype='uint8')
    for i in range(3):
        field=np.where(d<120,7+light*13+patina*1.8,11+light*28)
        field=np.where(d>152,24+shine*22+grain*8+light*11,field)+[0,3,9][i]
        field=np.where((d>150)&(d<152),6,field)
        gold=(d>168.1)|((d>148)&(d<150.3))|(abs(d-119.5)<.5)
        metal=[105,79,48][i]+shine*[141,139,119][i]
        field=np.where(gold,metal,field)
        face[:,:,i]=np.where(abs(d-138.5)<.3,field*.7+metal*.3,field)
    def xy(x,y):
        return cx+x*u, cy+y*u
    def pts(*v):
        return [coord for x,y in v for coord in xy(x,y)]
    def poly(v,col):
        ImageDraw.Draw(im).polygon(px(*pts(*v)),col)
    def mask_at(dx,dy,blur):
        mask=Image.new('L',im.size)
        ImageDraw.Draw(mask).ellipse(px(cx-r+dx,cy-r+dy,cx+r+dx,cy+r+dy),235)
        return mask.filter(ImageFilter.GaussianBlur(blur*S))
    im.paste('#010204',(0,0,*im.size),mask_at(3,8,7))
    im.paste(Image.fromarray(face),px(cx-r,cy-r),Image.fromarray(np.uint8(d<=170)*255))
    # Recessed train beneath the bridges.
    for X,Y,R,n in [(56,-30,45,42),(-12,10,51,42),(-69,25,29,31),(71,30,31,32)]:
        ax,ay=xy(X,Y)
        c='#4d4334' if R>32 else '#292d34'
        path=[]
        for i in range(n):
            for t,v in [(0,R),(.23,R),(.33,R+3),(.72,R+3),(.83,R)]:
                ang=math.tau*(i+t)/n
                path.append((X+v*math.cos(ang),Y+v*math.sin(ang)))
        poly(path,c)
        disk(im,ax,ay,(R-2)*u,'#090d13')
        for j in range(1,10 if R>32 else 3):
            rr=(R-j*3.4)*u
            ImageDraw.Draw(im).ellipse(px(ax-rr,ay-rr,ax+rr,ay+rr),outline=c,width=2)
        for j in range(6):
            ang=j*math.pi/3+.7
            line(im,pts((X,Y),(X+R*math.cos(ang),Y+R*math.sin(ang))),c,3.4)
        disk(im,ax,ay,5*u,'#6a5233')
    stripes=40+7*np.cos(x*.67)+4*np.sin(x*1.34)+18*light
    stripe=Image.fromarray(np.uint8(stripes[:,:,None]+[0,4,13]))
    for path in [[(32,48),(123,2),(114,48),(76,43),(46,57)],
                 [(-57,-112),(57,-112),(50,-71),(23,-62),(15,-45),(15,-13),
                  (101,-55),(115,-36),(21,5),(17,18),(-12,18),(-25,8),(-112,48),
                  (-120,26),(-15,-10),(-15,-44),(-23,-61),(-50,-71)]]:
        mask=Image.new('L',im.size)
        ImageDraw.Draw(mask).polygon(px(*pts(*path)),242)
        shadow=mask.filter(ImageFilter.GaussianBlur(S*2))
        im.paste('#020306',px(2,4,im.width/S+2,im.height/S+4),shadow)
        im.paste(stripe,px(cx-r,cy-r),mask.crop(px(cx-r,cy-r,cx+r+.25,cy+r+.25)))
        for p,q in zip(path,path[1:]+path[:1]):
            dx,dy=q[0]-p[0],q[1]-p[1]
            facing=(dx-dy)/math.hypot(dx,dy)
            line(im,pts(p,q),'#0c0c10',2)
            line(im,pts(p,q),LIGHT if facing>.7 else GOLD if facing>0 else '#92744b',.9)
            if facing>.5:
                line(im,pts(p,((p[0]*2+q[0])/3,(p[1]*2+q[1])/3)),'#fff0cf',1.1)
    # Mask the ends of the plates beneath the chapter ring.
    mask=Image.fromarray(np.uint8((d>=120)&(d<166))*255)
    im.paste(Image.fromarray(face),px(cx-r,cy-r),mask)
    for X,Y in [(-68,22),(73,33),(56,-30)]:
        ax,ay=xy(X,Y)
        for k,col in [(5,'#06080b'),(4.4,GOLD),(3.7,'#470f25'),(2.9,'#9a1c41'),(1.9,'#e13257')]:
            disk(im,ax,ay,k*u,col)
        disk(im,ax-.9,ay-1.1,.85,WHITE)
    for X in (-45,45):
        screw(im,*xy(X,-91),4*u,.8 if X>0 else -.7)
    text(im,cx,cy-92*u,'AETHER',14.3*u,LIGHT,650,2.8*u)
    text(im,cx,cy-73*u,'CAL. 60',8.8*u,'#e4dcc9',600)
    ax,ay,w,h=l.balance
    x0,y0=ax+w//2,ay+h//2
    for k,col in [(51,'#06080c'),(48,GOLD),(46,'#181a1e'),(44,'#060709')]:
        disk(im,x0,y0,k*u,col)
    # Stationary specular reflection of an axisymmetric rotating rim.
    # Moving arms and eight independently shaded weights are composited in C.
    radius = 37 if l.land else 41
    for margin,palette in [(0,['e9ce9b','91754c','f6daa6','95703d']),
                           (.8,['b6945d','e0ba7f','fde1ab','7c5d3b']),
                           (3.4,['755736','dfbf87','9a7547','f1d4a4']),
                           (4,'#070809')]:
        v=radius-margin
        plate(im,(x0-v,y0-v,v*2,v*2),v,palette,True)
    for sign in (-1,1):
        plate(im,(x0+(40 if sign>0 else -55)*u,y0-2.5*u,15*u,5*u),2,['f8e1a9','89683d'])
        screw(im,x0+54*u*sign,y0,4.6*u,-.65*sign)
    for i in range(60):
        ang=i*math.pi/30
        sa,ca=math.sin(ang),math.cos(ang)
        def pos(r,t=0):
            return (r*sa+t*ca,-r*ca+t*sa)
        line(im,pts(pos(140),pos(146)),LIGHT if not i%5 else '#b1b1ab',1.4 if i%5==0 else .8)
        if i%5==0:
            base=126 if i==30 else 119
            for offset in ([-4.5,4.5] if not i else [0]):
                width=3 if not i else 4.1
                for margin,col in [(-.8,'#090b0e'),(0,'#b8955e'),(.8,LIGHT),(1.5,'#f6f2dd')]:
                    a1,b1=base+margin,139-margin
                    e=width-margin
                    poly([pos(a1,offset-e),pos(b1,offset-e),pos(b1,offset+e),pos(a1,offset+e)],col)
                line(im,pts(pos(base,offset-width),pos(139,offset-width)),LIGHT,.65)
    for i in range(8):
        ang=(i+.5)*math.pi/4
        screw(im,*xy(159*math.cos(ang),159*math.sin(ang)),3.8*u,ang*2.6,True)


def glyphs():
    # One alpha mask per caption. Decimal digits share a fixed advance.
    words='电脑已连 电脑离线 投屏中 待机 已校时 开机时长 已发送 操作失败 系统映射 切换主题 悬浮球 静音 已开启 已关闭 ANCHOR'.split()
    for word in words:
        size=14 if word=='ANCHOR' else 15
        yield word, size*len(word) if size==15 else 64, 22, size, 550
    for ch in '0123456789.-%':
        yield ch, {'.':6,'-':9,'%':20}.get(ch,12), 26, 21, 700
    for word,w in [('%',13),('MiB',26),('MB/s',34),('dB',18)]:
        yield ' '+word,w,18,12,600


def main():
    global FONTS
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fonts',type=Path,required=True)
    parser.add_argument('--out',type=Path,default=Path(__file__).resolve().parent/'assets')
    args=parser.parse_args()
    FONTS=args.fonts
    out=args.out
    out.mkdir(parents=True, exist_ok=True)
    layouts=[Layout(False),Layout(True)]
    (out/'steam_layout.inc').write_text(geometry(layouts),encoding='utf8',newline='\n')
    header=['#ifndef STEAM_PHOTO_DATA_H','#define STEAM_PHOTO_DATA_H','#include <stdint.h>',
            '#define STEAM_REG_L_W %d'%layouts[1].modal[2]]
    src=['#include "steam_photo_data.h"']
    def data(name,raw):
        header.append('extern const uint8_t %s[%d];'%(name,len(raw)))
        src.append('const uint8_t %s[%d] = {'%(name,len(raw)))
        for i in range(0,len(raw),24):
            src.append('    '+','.join(map(str,raw[i:i+24]))+',')
        src.append('};')
    for i,layout in enumerate(layouts):
        for key,fn in [('home',home),('reg',regulator)]:
            im=fn(layout)
            im=im.resize((im.width//S,im.height//S), Image.Resampling.LANCZOS)
            if i:
                im=im.transpose(Image.Transpose.ROTATE_90)
            canvas=Image.new('RGB',(480,854),'#080b0e')
            canvas.paste(im)
            f=io.BytesIO()
            canvas.save(f,'JPEG',quality=94,subsampling=2,progressive=False,optimize=False)
            name='steam_jpg_%s_%d'%(key,i)
            header.append('#define %s_SIZE %dU'%(name.upper(),f.tell()))
            data(name,f.getvalue())
    raw=bytearray()
    table=[]
    for word,w,h,size,weight in glyphs():
        im=Image.new('L',px(w,h))
        text(im,w/2,h/2+(6 if word=='.' else 0),word.strip(),size,255,weight)
        mask=im.resize((w,h), Image.Resampling.LANCZOS)
        table.append('    {"%s", %d, %d, %d},'%(word,w,h,len(raw)))
        raw.extend(mask.tobytes())
    data('steam_masks',raw)
    header+=['typedef struct { const char *key; uint8_t w,h; uint16_t offset; } steam_mask_t;',
             'extern const steam_mask_t steam_labels[%d];'%len(table),'#endif']
    src+=['const steam_mask_t steam_labels[] = {',*table,'};']
    assert len(raw)<65536
    for name,rows in [('h',header),('c',src)]:
        (out/('steam_photo_data.'+name)).write_text('\n'.join(rows)+'\n',encoding='utf8',newline='\n')


if __name__=='__main__':
    main()
