"""Original pixel art for the cabinet. Bake with Python/Pillow, no external assets.
Backgrounds use scanline PackBits, actors & tokens use direct palette indices.
Coordinates are integer art pixels (2x for stage, 1x for cabinet and portraits).
"""
import argparse
import math
import random
from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter

SRC = Path(__file__).resolve().parents[1] / 'src'
INK, WHITE, GOLD, BRASS, RUST = '110e28 fffde4 ffc938 fff593 b44a25'.split()
STEEL, SILVER, CYAN = '54588a bee8ff 54fbff'.split()


def blend(a, b, t):
    return ''.join(f'{round(int(a[i:i+2],16)*(1-t)+int(b[i:i+2],16)*t):02x}'
                   for i in (0, 2, 4))


def canvas(w, h):
    global im, pen
    im = Image.new('RGB', (w, h))
    pen = ImageDraw.Draw(im)


def outlined():
    mask = im.convert('L').point(lambda v: 255 if v else 0)
    out = Image.new('RGB', im.size)
    out.paste('#'+INK, mask=mask.filter(ImageFilter.MaxFilter(3)))
    out.paste(im, mask=mask)
    return out


def box(c, x, y, u, v):
    pen.rectangle((x, y, u, v), '#'+c)


def dot(c, x, y, r=0, h=None):
    h = r if h is None else h
    if not r or not h:
        box(c, x-r, y-h, x+r, y+h)
    else:
        pen.ellipse((x-r, y-h, x+r, y+h), '#'+c)


def poly(c, *pts):
    pen.polygon(pts, '#'+c)


def line(c, *pts, w=1):
    pen.line(pts, '#'+c, width=w)


def diamond(c, x, y, w, h):
    poly(c, x-w,y, x,y-h, x+w,y, x,y+h)


def star(x, y, c=WHITE, r=2):
    line(c, x-r,y, x+r,y)
    line(c, x,y-r-1, x,y+r+1)
    dot(WHITE, x, y)


def crystal(x, y, w, h, c, shine, shade, lean=0):
    poly(shade, x-w,y, x-w,y-h*2//3, x+lean,y-h, x+w,y-h//2, x+w,y)
    poly(c, x-w,y-h*2//3, x+lean,y-h, x+1,y-h//2, x-1,y)
    line(shine, x-w,y-h*2//3, x+lean,y-h, x+1,y-h//2,x-1,y)


def background(k):
    canvas(240, 107)
    rng = random.Random(458+k)
    rr = rng.randrange
    top, mid, low, dark, trim = [
        '342073 cd5690 ffd683 251943 ffa468',
        '220e24 a91f37 ff841f 220f22 ff5930',
        '071440 1558a2 64ffe4 101e53 86ffff',
        '160e37 762258 ea3c65 130f2d e5326c',
        '120942 4f28ae ff87de 2b1859 ffd763',
        '221542 9a345e ffab58 271630 ff984c',
        '0c174b 554ab7 ffadbf 252360 7fe9ff',
        '1c0c31 9e1137 ffc640 280f23 fff58a'
    ][k].split()
    for y in range(107):
        box(blend(top, mid, y/42) if y < 42 else blend(mid,low,min(1,(y-42)/32)),0,y,239,y)
    if k in (2,4,6):
        for j in range(2):
            for x in range(240):
                y = int(26+12*math.sin(x*.045+j*2)+7*math.sin(x*.072)+j*15)
                h = rr(13,31)
                for a in range(h):
                    base = '%02x%02x%02x' % im.getpixel((x,y+a)) if y+a>=0 else top
                    c = ('38ffbe','ed9dff','8cafff')[0 if k==2 else 1 if k==4 else 2]
                    dot(blend(base,c,(a/h)**2*(.45+.25*math.sin(x*.6))),x,y+a)
                if k == 2:
                    dot('82ffce',x,y+h//2+13)
        for i in range(300):
            x, y = rr(240),rr(64)
            if k == 4:
                y = int(54-.22*x + rr(-14,15))
            if i%22:
                dot(rng.choice([WHITE,SILVER,'f895ff']),x,y)
            else:
                star(x,y,WHITE,1)
    if k in (0,3,4):
        x,y,r = 114,31, (18 if k==0 else 23)
        if k==4:
            for n in (19,22,25):
                pen.ellipse((x-n,y-n,x+n,y+n),outline='#ffbf59')
            for a in range(12):
                star(x+round(25*math.cos(a*.524)),y+round(25*math.sin(a*.524)),GOLD,1)
        else:
            for d in range(5,-1,-1):
                dot(blend(mid,low, .6-d*.09),x,y,r+d)
            dot('fff2bc' if k==0 else 'ff3253',x,y,r)
            if k==3:
                for i in range(48):
                    dx,dy=rr(-19,20),rr(-19,20)
                    if dx*dx+dy*dy<330:
                        dot('e02351',x+dx,y+dy,rr(1,4))
                dot('ff5370',x-4,y-4,13,11)
                dot('ff3955',x-2,y-2,13,11)
            else:
                for n in range(5):
                    box(blend('ffda86',mid,n/6),x-r,y+4+n*3,x+r,y+4+n*3)
    if k in (0,3,4,6):
        for i in range(42):
            x,y=rr(-20,230),rr(20,68)
            if abs(x-115)<18 and y<40:
                continue
            c=blend(mid,low,rr(1,7)/8)
            w=rr(8,31)
            line(c,x,y,x+w,y)
            box(c,x+5,y-2,x+w-2,y)
            line(blend(c,low,.5),x+5,y-2,x+w-5,y-2)
    if k not in (5,7):
        for j in range(3):
            for x in range(-25,270,14):
                y=rr(40,72)+j*12
                w=rr(14,37)
                c=blend(mid,dark,.15+j*.30)
                poly(c,x-w,96,x,y,x+w,96)
                poly(blend(c,dark,.4),x,y,x+6,y+20,x+1,y+19,x+12,96,x+w,96)
                if k==2:
                    poly('b6edff',x-7,y+10,x,y,x+5,y+7,x,y+4,x-2,y+8,x-3,y+6)
    if k==0:
        for x,y,w in [(32,40,18),(64,28,12),(156,38,13),(218,29,24),(115,72,27),(7,76,31),(190,69,33)]:
            for a in range(-w,w+1):
                h=round((w-abs(a))*.7)+rr(1,5)
                box(rng.choice(['402453','562558','321944']),x+a,y,x+a,y+h)
                box(rng.choice(['ffc67a','d74875','ff8157']),x+a,y-1,x+a,y+1)
                if a%7==0:
                    line('ae5977',x+a,y+2,x+a,y+h+6)
            for a in range(1-w,w,5):
                h=rr(6,18)
                for j in range(3):
                    v=y-h+j*h//5
                    poly(dark,x+a,v,x+a-2-j,v+h//2,x+a+2+j,v+h//2)
                    line('a94562',x+a,v,x+a-2-j,v+h//2)
        for x in range(0,240,7):
            for j in range(4):
                y=rr(68,76)+j*5
                poly(dark,x,y,x-4-j,y+11,x+4+j,y+11)
    if k==1:
        for x in range(-8,250,7):
            h = rr(5,21)+max(0,40-abs(x))//2
            poly('440f25',x-12,0,x, h+6,x+6,0)
            poly(dark,x-10,0,x-4,h//2,x,h,x+4,0)
        for x,y,w in [(36,20,6),(197,18,11),(105,12,7),(143,7,3),(8,30,4)]:
            for i in range(-w,w+1):
                box(rng.choice(['fb3625','ff6835','ffb22b','ec2222']),x+i,y,x+i,91)
            for i in range(32):
                a=x+rr(-w,w)
                b=rr(y,85)
                line('ffe467',a,b,a,b+rr(2,9))
            box(dark,x-w-1,0,x+w+1,y)
            line('ff9130',x-w,y,x+w,y)
            dot('ffcc3e',x,88,w*2,3)
        for x in range(0,240,10):
            y=rr(64,89)
            poly(dark,x-10,95,x-3,y,x+3,y-6,x+6,y+14,x+15,95)
            line('fb4826',x-3,y,x+3,y-6,x+1,y+6,x+5,y+10)
    if k==2:
        for x in (6,25,56,71,96,103,116,126,145,175,218,232):
            h=rr(24,65)
            crystal(x,92,rr(4,11),h,'42bfe6','cbffff','2452af',rr(-7,8))
            crystal(x-7,92,5,h//2,'91fcef',WHITE,'3976c5',-6)
        for x in range(-10,260,16):
            dot('a5deff',x,95,18,rr(4,10))
    if k==3:
        for x in range(2,250,13):
            y=rr(24,65) if abs(x-114)>15 else 54
            box(dark,x-6,y,x+6,90)
            poly(dark,x-9,y,x,y-21,x+8,y)
            line('b5305a',x-9,y,x,y-21)
            line(dark,x,y-27,x,y-16)
            line(dark,x-2,y-24,x+2,y-24)
            line('61305c',x-6,y+2,x+6,y+2)
            for a in (-3,0,3):
                for b in range(y+6,86,12):
                    box(rng.choice(['701743','ff4a56','dc1e57']),x+a,b,x+a,b+4)
        for x in range(2,240,6):
            line(INK,x,76,x,94)
            diamond(INK,x,76,2,4)
        line(INK,0,84,239,84,w=2)
    if k in (4,5):
        if k==5:
            for x in range(0,251,16):
                box(dark,x-9,35,x+9,88)
                dot('843250',x,57,6,13)
                box(mid,x-6,57,x+6,70)
                box('f09742',x-8,37,x+8,38)
                box(dark,x-7,31,x-2,35)
            for i in range(450):
                dot(rng.choice([GOLD,'e6453c',mid,BRASS]),rr(240),rr(73,87))
        for x in (12,48,87,143,190,229):
            y=rr(17,43) if k==4 else 22
            for i,c in enumerate(['f88948','ffdd7b','fff6b9','ffc455','b44740','89395a','421c45']):
                box(c if k==4 else blend(c,dark,.42),x-7+2*i,y,x-6+2*i,86)
            for v in (y,82):
                for a,c in enumerate([BRASS,GOLD,RUST,dark]):
                    box(c,x-10+a,v+a*2,x+9-a,v+a*2+1)
                diamond('eb3958',x,v+4,3,3)
            if k==4:
                diamond(BRASS,x,y-7,3,6)
                poly(dark,x-11,90,x+11,90,x,102)
            else:
                poly('ae173a',x-5,y+8,x+4,y+8,x+4,58,x,65,x-5,58)
                diamond(GOLD,x,45,3,6)
    if k==6:
        for x,h in ((43,43),(178,33),(224,68),(114,99)):
            y=100-h
            for i in range(-10,11):
                box(blend('faf6ff','44227a',(i+10)/20),x+i,y,x+i,93)
            for v in range(y+4,90,14):
                for a in range(-7,10,5):
                    box('2c2468',x+a,v,x+a+1,v+5)
                dot(GOLD,x,v+6,16,3)
                line('301749',x-17,v+12,x+17,v-2,w=4)
                line(CYAN,x-17,v+10,x+17,v-4)
            diamond(WHITE,x,y-2,6,10)
        for j,c in enumerate(('785dc6','c692ea','ffcfdd')):
            for x in range(-5,251,8):
                dot(c,x,83+7*j,rr(8,21),rr(6,13))
    if k==7:
        for a in range(-18,19):
            poly('be1637' if a%2 else '790e32',119,58,120+15*a,0,135+15*a,0)
        for x in range(0,241,15):
            dot('5c1235',x,1,16,24)
            dot('ed3b46',x,1,15,21)
            dot('ab1236',x,1,14,19)
            star(x,12,GOLD)
        for d in (-1,1):
            for x in (6,19,31):
                a=120+d*(120-x)
                box('ff9537',a-4,23,a+4,94)
                box('790f2b',a-3,23,a+2,94)
                for y in range(30,95,11):
                    diamond(BRASS,a,y,3,4)
                    diamond('fa2d69',a,y,2,3)
        for i,c in enumerate([INK,GOLD,RUST,BRASS,'cf1637','720d2b',INK]):
            pen.rounded_rectangle((34+i,16+i,206-i,92-i),radius=13-i,fill='#'+c)
        for x in range(44,199,4):
            for y in range(26,84,4):
                dot('391634',x,y)
    # Masonry, illuminated lip and inlaid keystones.
    for i in range(2):
        for x in range(-8*i,240,16):
            y=94+i*7
            box(dark,x,y,x+15,y+6)
            box(blend(trim,dark,.75),x,y,x+14,y+5)
            line(blend(trim,dark,.4),x,y,x+14,y)
            if i==0:
                line(trim,x,y,x+13,y)
                if x%48==0:
                    diamond(dark,x+6,y+6,6,6)
                    diamond(trim,x+6,y+6,3,4)
                    dot(WHITE,x+6,y+5)
    return im


def hero(k, frame):
    canvas(36, 26)
    c, shade, shine, hair = [
        '4394ed 193677 b3faff 573349', 'f43e27 7e202b ffb14a ed5326',
        'fcf1ce 8864b2 75ffed ffb850', 'ee342c 5b1748 ffbe2e e74920',
        '91de40 166542 ceff82 186956', 'ff69a3 9d2865 fff2df e5598d',
        '3194da 2d2a81 8cffff 99ecff', '9b49ec 381767 f64fae 33224a',
        'fa812b 823442 ffe858 9e513b', '6cf2fa 376acf f6ffff 71ddff',
        'ffbf29 994124 fff998 e85a41', 'ea2348 641d42 ffbd39 f2f6ff'
    ][k].split()
    # Anchor boots, flex knees, advance weapon hand and let the cape trail.
    attack = frame>=2
    y = 1 if frame in (1,3) else 0
    x = 14 + (2 if attack else 0)
    for a in (-3,3):
        u=x+a+(2 if a>0 and attack else -2 if attack else 0)
        box(INK,u-2,20,u+2,24)
        box(shade,u-1,20,u+1,23)
        line(shine,u-1,22,u+1,22)
    poly(shade,x-4,13+y,x-11,16-y,1,22-y,x-7,21,x-9,23,x,21,x,14)
    line(c,x-4,13+y,x-11,16-y,2,21-y,x-4,18)
    box(shade,x-4,14+y,x+4,21)
    poly(c,x-3,14+y,x+4,14+y,x+3,19,x,20,x-4,18)
    line(shine,x-3,16+y,x+1,17+y,x+3,16+y)
    box(INK,x-4,19+y,x+4,20+y)
    box(GOLD,x,19+y,x+2,20+y)
    if k in (2,3,9):
        poly(c,x-3,18+y,x+3,18+y,x+6,23,x-6,23)
        line(shine,x-5,22,x+5,22)
        line(shade,x,19,x+2,22)
    dot(INK,x-5,17+y,3,3)
    dot(c,x-5,16+y,2,2)
    line(shine,x-6,15+y,x-4,15+y)
    dot(hair,x-1,10+y,6,6)
    box('d27352',x-3,9+y,x+5,14+y)
    box('ffd599',x-2,10+y,x+5,13+y)
    for a in (0,4):
        box(INK,x+a,10+y,x+a+1,12+y)
        dot(WHITE,x+a,10+y)
        dot(shade,x+a+1,12+y)
    line('f28269',x-2,13+y,x-1,13+y)
    if k in (0,6,10,11):
        dot(shade,x-1,9+y,7,5)
        dot(c,x-1,8+y,6,4)
        box(INK,x-2,10+y,x+6,13+y)
        line(shine,x-5,9+y,x-1,6+y,x+4,6+y)
        line(shine,x-2,9+y,x+6,9+y)
        for a in (0,4):
            line(CYAN if k!=11 else GOLD,x+a,11+y,x+a+1,11+y)
        box(shade,x+1,8+y,x+2,14+y)
        line(GOLD,x+1,6+y,x+1,12+y)
        if k in (0,6):
            poly('ff4345' if not k else CYAN,x,5+y,x-4,1+y,x-9,2+y,x-11,6+y,x-7,4+y,x-2,5+y)
            line(WHITE,x-8,2+y,x-5,2+y)
        else:
            for a in (-1,1):
                u=x+a*5
                poly(shine,u,9+y,u+a*5,2+y,u+a*4,8+y,u,12+y)
                line(GOLD,u,10+y,u+a*4,6+y)
            diamond('ff2241',x+1,7+y,1,2)
        if k==11:
            poly(hair,x-4,6+y,x-10,3,x-8,7,x-12,10,x-6,9,x-8,13,x-3,11+y)
    elif k==1:
        for a in (-5,-2,1,4):
            poly(c,x+a-2,11+y,x+a-4,2+y+abs(a)//3,x+a+2,7+y,x+a+3,10+y)
            line(shine,x+a-3,4+y,x+a,7+y)
        line(INK,x-4,9+y,x+6,8+y,w=2)
        diamond(GOLD,x,9+y,1,1)
        line(c,x-2,14+y,x,13+y,x+1,14+y,x+3,14+y,x+4,13+y)
    elif k in (2,9):
        for a in (-1,1):
            poly(hair,x+a*4,7+y,x+a*7,10+y,x+a*8,18+y,x+a*5,16+y)
        poly(c,x-8,14+y,x-7,6+y,x,2+y,x+6,6+y,x+6,9+y,x,8+y,x-5,11+y,x-6,17+y)
        line(GOLD if k==2 else WHITE,x-6,11+y,x,8+y,x+6,9+y)
        if k==2:
            line('e83b5c',x,4+y,x,8+y)
            line('e83b5c',x-2,6+y,x+2,6+y)
        else:
            for a in (-5,0,5):
                diamond(WHITE,x+a,5+y,1,3)
            diamond(shade,x,7+y,1,2)
    elif k==3:
        poly(shade,x-11,9+y,x-6,7+y,x-5,3+y,x-10,2+y,x-3,1+y,x+5,7+y,x+8,9+y)
        line(c,x-6,6+y,x+3,6+y,w=2)
        line(shine,x-10,9+y,x+8,9+y)
        diamond(GOLD,x-2,6+y,2,2)
    elif k in (4,7):
        poly(shade,x-8,14+y,x-8,6+y,x-5,3+y,x-9,2+y,x+1,3+y,x+6,8+y,x,9+y,x-4,14+y)
        line(c,x-7,6+y,x-4,4+y,x,4+y,x+5,8+y,x,9+y,x-4,13+y)
        if k==7:
            box(shade,x-3,13+y,x+5,15+y)
            line(shine,x-4,14+y,x-10,11+y,2,12-y)
        else:
            poly(shine,x-6,9+y,x-10,3+y,x-6,5+y)
    elif k==5:
        for a in (-1,1):
            u=x+a*3
            line(WHITE,u,7+y,u+a*2,1+y,w=4)
            line(c,u,6+y,u+a*2,2+y)
        dot(WHITE,x,7+y,6,2)
        diamond(GOLD,x-5,9+y,2,2)
    elif k==8:
        dot(c,x-1,7+y,6,4)
        line(shine,x-5,6+y,x-2,4+y,x+1,4+y)
        box(shade,x-7,7+y,x+6,9+y)
        for a in (-2,3):
            dot(INK,x+a,8+y,2)
            line(CYAN,x+a-1,8+y,x+a,7+y,w=2)
        box(STEEL,x-10,11+y,x-8,19+y)
        line(SILVER,x-10,12+y,x-8,12+y)
    u,v=x+7+attack*2,16+y-attack*2
    # Each weapon has a raised and extended key pose.
    p,q = (u+6,v-2) if frame==3 else (u-1,4) if frame==2 else (u+4,7+y)
    if k==0:
        p,q=u+1,v
        poly(SILVER,p-4,q-4,p,q-6,p+4,q-4,p+4,q+2,p,q+6,p-4,q+3)
        poly(shade,p-3,q-3,p,q-5,p+3,q-3,p+3,q+1,p,q+5,p-3,q+2)
        line(GOLD,p,q-3,p,q+3)
        line(GOLD,p-2,q-1,p+2,q-1)
    elif k==4:
        line(GOLD,u,v-7,u+4,v-4,u+5,v,u+4,v+4,u,v+6)
        line(WHITE,u,v-6,u-1,v,u,v+5)
        line(SILVER,u-2,v,u+7,v)
        diamond(shine,u+7,v,2,1)
    elif k in (6,7,10,11):
        p=min(p+1,33)
        poly(shine,u-1,v-1,p,q-2,p+1,q,u+1,v+1)
        line(WHITE,u,v,p,q-1)
        line(c,u+1,v,p+1,q)
        line(GOLD,u-2,v-3,u+3,v+1)
        if k==6:
            line(BRASS,u-6,v+5,p,q)
            diamond(CYAN,p,q,1,3)
        if k==7:
            line(WHITE,x-6,v,x-11,v-5)
        if k==11:
            line('ff4b17',u+1,v-3,p-2,q-2,p,q-4)
    else:
        line(RUST,u-1,v+4,p,q,w=2)
        line(GOLD,u,v+3,p,q)
        if k==1:
            poly(SILVER,p-4,q-2,p+3,q-3,p+3,q+3,p-3,q+2,p-1,q)
            line(WHITE,p+3,q-3,p+3,q+3)
            line(STEEL,p-2,q,p+1,q)
        elif k==8:
            box(STEEL,p-3,q-3,p+3,q+2)
            box(SILVER,p-3,q-3,p+3,q-2)
            box(GOLD,p-1,q-3,p+1,q+2)
        elif k==2:
            line(GOLD,p,q-3,p,q+3,w=3)
            line(GOLD,p-3,q,p+3,q,w=3)
            star(p,q,WHITE)
        elif k==5:
            dot(GOLD,p,q,3)
            diamond(RUST,p,q,2,2)
            dot(WHITE,p-1,q-1)
        elif k==9:
            diamond(CYAN,p,q,3,4)
            star(p,q,WHITE)
        else:
            dot(c,p,q,3)
            poly(GOLD,p-2,q,p-2,q-4,p,q-2,p+1,q-5,p+2,q+1,p,q+2)
            dot(WHITE,p,q,1)
    dot(shade,u,v,2)
    line(SILVER,u-1,v-1,u+1,v-1)
    return outlined()


def boss(k, frame):
    canvas(96, 72)
    up, swing = int(frame==1)*2, int(frame==2)
    x,y = 48-swing*4, 32-up+swing*3
    shadow, base, light, hi, glow = [
        '411c35 934331 e88033 7df849 fffc71', '491223 862931 f22e16 ff8c26 fff760',
        '181d6c 2454bc 25c0f4 b6fcff ffffff', '391754 852582 ef3e81 ffc3e3 6effff',
        '231354 5526a1 a749ed ffbb3a fff8ab', '252349 474e72 7994ae c9eff2 39ffc3',
        '440f37 9c1640 fa3530 ff9246 fffe77', '783025 db6915 ffc51c fff595 54ffde',
        '19235d 4232ac 15abb4 7effc3 ffb5fb'
    ][k].split()

    def plate(a,b,r,h):
        poly(INK,a-r,b-2,a-r+3,b-h,a+1,b-h-2,a+r,b-3,a+r-2,b+h-2,a,b+h+1,a-r,b+h-2)
        poly(shadow,a-r+1,b-1,a-r+4,b-h+1,a,b-h-1,a+r-1,b-2,a+r-3,b+h-3,a,b+h,a-r+1,b+h-3)
        poly(base,a-r+1,b-2,a-r+4,b-h+1,a,b-h-1,a+r-2,b-3,a+1,b+h-3,a-r+2,b+h-4)
        poly(light,a-r+1,b-2,a-r+4,b-h+1,a,b-h-1,a+r-3,b-3,a,b-5,a-r+3,b+1)
        line(hi,a-r+2,b-3,a-r+4,b-h+1,a,b-h-1)
        line(shadow,a+1,b-3,a+4,b-1,a+1,b+3)

    def gem(a,b,r):
        diamond(INK,a,b,r+2,r+3)
        diamond(light,a,b,r+1,r+2)
        diamond(shadow,a,b,r,r+1)
        diamond(glow,a,b,r-1,r)
        dot(WHITE,a-1,b-1)

    def wing(a,b,d):
        t=b-21-up*2+swing*6
        poly(shadow,a,b,a+d*16,t+3,a+d*29,t-5,a+d*25,t+8,a+d*34,b+8,
             a+d*24,b+4,a+d*20,b+18,a+d*14,b+12,a+d*10,b+21,a,b+10)
        for n in (10,20,33):
            v=b+16 if n<30 else b+6
            poly(base,a+d*21,t+3,a+d*(n-7),v-5,a+d*n,v)
            line(INK,a+d*21,t+3,a+d*n,v,w=2)
            line(light,a+d*21,t+3,a+d*n,v-1)
        line(light,a,b,a+d*16,t+3,a+d*29,t-5,w=3)
        line(hi,a,b-1,a+d*16,t+2,a+d*29,t-6)
        poly(hi,a+d*16,t+4,a+d*19,t-3,a+d*19,t+1)

    def horns(a,b,d):
        poly(shadow,a,b+4,a+d*11,b-4,a+d*15,b-15,a+d*9,b-10,a,b-4)
        poly(light,a,b-2,a+d*10,b-7,a+d*15,b-15,a+d*9,b-10,a,b-5)
        line(hi,a,b-5,a+d*9,b-10,a+d*15,b-15)
        for v in range(3,10,3):
            line(base,a+d*v,b-5-v//2,a+d*(v+2),b-2-v//2)

    def eyes(a,b):
        for d in (-1,1):
            poly(INK,a+d,b-2,a+d*11,b-5,a+d*8,b+2,a+d*2,b+3)
            line(glow,a+d*2,b,a+d*9,b-3,w=2)
            dot(WHITE,a+d*4,b)
            line(hi,a+d*2,b-3,a+d*10,b-6)

    def jaw(a,b,w):
        poly(INK,a-w,b-3,a,b,a+w,b-3,a+w-3,b+3+swing*3,a,b+5+swing*3,a-w+3,b+3+swing*3)
        for j in range(-w+2,w,3):
            t=b-abs(j)//4
            poly(WHITE,a+j-1,t,a+j+1,t,a+j,t+(4 if abs(j)>w//2 else 2))
        line(light,a-w+3,b+4+swing*3,a,b+6+swing*3,a+w-3,b+4+swing*3)

    if k in (0,1,5,6):
        if k==6:
            for d in (-1,1):
                wing(x+d*10,y-1,d)
        if k==0:
            rng=random.Random(32)
            for d in (-1,1):
                line(base,x,y,x+d*23,15-up,x+d*33,10-up,w=6)
                for j in range(22):
                    a=x+d*rng.randrange(3,36)
                    b=rng.randrange(8,23)-up
                    dot('115043',a,b,8,6)
                    dot('23974d',a-1,b-2,6,4)
                    line(hi,a-6,b-2,a-3,b-5,a,b-5,w=2)
                    if j%4==0:
                        dot(GOLD,a,b,1)
        if k==1:
            for a in (-22,-12,12,22):
                r=x+a
                box(INK,r-6,11,r+5,36)
                box(base,r-4,12,r+3,35)
                line(light,r-5,14,r+5,14,w=2)
                for j in (-3,1,4):
                    h=3+((a+j+frame)*7)%9
                    poly(light,r+j-3,12,r+j,12-h,r+j+2,12)
                    line(hi,r+j,11,r+j,14-h)
        for d in (-1,1):
            a=x+d*13
            plate(a,56,10,8)
            plate(a+d*2,63,11,5)
            for n in (-4,0,4):
                line(light,a+n,62,a+n-1,66)
        plate(x,y+11,22,16)
        for d in (-1,1):
            for j in range(3):
                a=x+d*(5+j*2)
                line(light,a,y+21-j*4,a+d*7,y+17-j*4,w=2)
            a,b=x+d*25,y+1
            plate(a,b,12,11)
            if k==0:
                for j in range(-6,9,3):
                    dot('168956',a+j,b-8,4,3)
                    line(hi,a+j-2,b-10,a+j+2,b-10)
                    line('146648',a+j,b-8,a+j-2,b+j//2)
            elif k==5:
                crystal(a,b-6,5,10,light,hi,base,d*3)
                line(INK,a-6,b-6,a-3,b-1,a-6,b+4)
                line(glow,a-5,b-6,a-2,b-1,a-4,b+3)
            elif k==6:
                horns(a,b-2,d)
            else:
                for n in range(-1,2):
                    line(hi,a+n*4,b-4,a+n*4-2,b+4,w=2)
            a+=d*(6+swing*4)
            b+=15-up-swing*8
            plate(a,b,12,10)
            for j in range(-2,2):
                t=a+j*5
                box(INK,t,b-2,t+5,b+9)
                box(base,t+1,b-1,t+4,b+7)
                line(light,t+1,b,t+3,b-1,w=2)
                if k in (0,6):
                    poly(hi,t+1,b+6,t+4,b+6,t,b+12)
            if k in (1,5):
                gem(a,b-3,4)
        if k==1:
            dot(INK,x,y+14,10)
            dot(light,x,y+14,8)
            dot(hi,x,y+14,6)
            for a in (-5,-1,3):
                line(shadow,x+a,y+7,x+a,y+21,w=2)
        else:
            gem(x,y+14,5)
        plate(x,y-6,16,13)
        if k in (0,6):
            for d in (-1,1):
                horns(x+d*9,y-10,d)
        if k==0:
            for j in range(-10,11,4):
                line(base,x+j,y,x+j-2,y+8-abs(j)//2,x+j+1,y+12-abs(j)//2,w=3)
                line(light,x+j,y+3,x+j+1,y+9-abs(j)//2)
            for a in (-6,0,6):
                diamond(GOLD,x+a,y-19,3,7-abs(a)//2)
            line(GOLD,x-8,y-15,x+8,y-15,w=3)
        if k==5:
            box(shadow,x-11,y-8,x+11,y-4)
            dot(glow,x,y-6,5,4)
            diamond(INK,x,y-6,1,4)
            line(hi,x-10,y-10,x+9,y-10)
        else:
            eyes(x,y-6)
            gem(x,y-14,3)
        jaw(x,y,10)
    elif k==2:
        # Crystal scorpion with a raised, jointed stinger.
        for j in range(10):
            t=j*.31
            a=x+int(25*math.sin(t)) - j
            b=31+int(22*math.cos(t))
            plate(a,b,7,5)
        poly(hi,a+2,b-2,a-11,b+1,a-16,b+12,a-6,b+7)
        line(light,a-15,b+11,a-8,b+4,a,b+2,w=2)
        for d in (-1,1):
            for j in range(3):
                a=x+d*(33-j*4)
                b=43+6*j-up
                line(shadow,x+d*12,49,a,b,a+d*6,67,w=5)
                line(light,x+d*12,48,a,b-1,a+d*6,67,w=2)
                dot(hi,a,b,2)
            a=x+d*(31+swing*3)
            b=y+3-swing*7
            plate(a,b,11,9)
            for t in (-1,1):
                u=a+t*8
                poly(base,u,b,u+t*3,b-12,a,b-19,u-t*5,b-10,u-t*4,b)
                line(hi,u,b,u+t*2,b-12,a,b-19,w=2)
                line(light,u-t*4,b-7,a,b-8)
            gem(a,b+1,4)
        for i in (-1,0,1):
            plate(x,y+13+i*6,19-abs(i)*2,9)
        for a in range(-14,15,7):
            crystal(x+a,y+10,4,17-abs(a)//2,light,hi,base,a//2)
        eyes(x,y+15)
        for d in (-1,1):
            poly(hi,x+d*10,y+18,x+d*4,y+23,x+d*2,y+31,x+d*12,y+24)
        gem(x,y+8,4)
    elif k in (3,4):
        if k==3:
            for d in (-1,1):
                wing(x+d*9,y,d)
                for j in range(6):
                    a=x+d*(12+3*j)
                    line(base,a,y+6,a+d*7,63-j*2,a-d*2,55-j,w=5)
                    line(light,a,y+7,a+d*7,63-j*2)
        else:
            for r in (24,27,30):
                pen.ellipse((x-r,y-r,x+r,y+r),outline='#'+hi)
            for i in range(12):
                t=i*math.pi/6
                a,b=x+round(32*math.cos(t)),y+round(29*math.sin(t))
                gem(a,b,3)
                star(a,b,WHITE,1)
        for d in (-1,1):
            for i in range(4):
                a=x+d*(5+i*4)
                poly(shadow,x,y,a,43,a+d*7,65-i*2,a,62-i*2)
                line(light,a,42,a+d*6,65-i*2)
                line(hi,a,55-i,a+d*6,65-i*2)
            a=x+d*15
            plate(a,y,8,6)
            b=y+7-swing*10
            line(base,a,y+3,a+d*8,b+5,a+d*14,b,w=6)
            line(hi,a,y+3,a+d*8,b+5,a+d*14,b)
            for j in range(4):
                line(light,a+d*(12+j*2),b+1,a+d*(13+j*2),b-4+j%2,w=2)
            gem(a+d*15,b-10,5)
        plate(x,y+7,11,10)
        gem(x,y+7,4)
        if k==3:
            dot('ebbaff',x,y-10,11,12)
            box('ffdbc9',x-7,y-12,x+7,y-5)
            for d in (-1,1):
                line(INK,x+d*2,y-9,x+d*6,y-10,w=2)
                dot(light,x+d*4,y-9)
                for j in (7,10):
                    line(hi,x+d*j,y-17,x+d*(j+2),y-7,x+d*(j-2),y+2,x+d*j,y+6,w=2)
                horns(x+d*8,y-15,d)
            line(base,x-1,y-5,x+1,y-5)
        else:
            plate(x,y-9,13,11)
            eyes(x,y-10)
            for j in (-6,-2,2,6):
                line(hi,x+j,y-5,x+j//2,y+2-abs(j)//2,w=2)
        for j in (-9,-5,0,5,9):
            diamond(hi,x+j,y-20,2,8-abs(j)//2)
        line(GOLD,x-10,y-17,x+10,y-17,w=3)
        gem(x,y-17,4)

    elif k==7:
        wing(x+8,y-1,1)
        wing(x-3,y-5,-1)
        # Swept tail and plated belly.
        for j in range(15):
            plate(x+14+2*j,y+21-j*j//9,9-j//2,7-j//3)
        for d in (-1,1):
            plate(x+8+d*15,56,10,8)
            for j in range(3):
                a=x+5+d*15+j*4
                poly(WHITE,a,60,a+3,59,a+2,65,a-4,66)
        for j in range(6):
            a=x+10-j*2
            b=54-j*5-up
            plate(a,b,16-j,9)
            line(hi,a-12+j,b,a-4,b+4,a+1,b+3,w=2)
            if j%2==0:
                gem(a+6,b,3)
        a=x-11-swing*5
        b=y-6
        horns(a+3,b-5,1)
        horns(a+7,b,1)
        poly(base,a-10,b,a+4,b-9,a+14,b,a+7,b+9,a-6,b+12,a-19,b+10,a-21,b+4)
        poly(INK,a-20,b+9,a+3,b+6,a-4,b+16+swing*3,a-19,b+15+swing*3)
        line(light,a-20,b+14+swing*3,a-6,b+16+swing*3,a+5,b+7,w=3)
        for j in range(-17,2,4):
            poly(WHITE,a+j,b+8,a+j+2,b+7,a+j,b+12)
        line(hi,a-20,b+5,a-11,b+2,a-7,b-4,a+3,b-7,w=2)
        dot(INK,a-16,b+5,1)
        poly(INK,a-8,b-1,a+5,b-4,a-3,b+4)
        line(glow,a-6,b,a+1,b-2,w=2)
        for j in range(3):
            line(light,a+4,b+2+j*3,a+14-j*3,b-3+j*4,w=2)
        for j in (-5,0,5):
            diamond(hi,a+j,b-10,2,6-abs(j)//2)
        line(GOLD,a-6,b-7,a+6,b-7,w=3)
        diamond('fa2742',a,b-8,2,3)
        for i in range(13):
            a=20+4*i
            dot(RUST,a,66-i%3,4,2)
            dot(GOLD,a,65-i%3,3,1)
            dot(WHITE,a-1,64-i%3)
    else:
        # Nine separate necks and nine pairs of eyes, central head in front.
        for i in (-4,4,-3,3,-2,2,-1,1,0):
            a=x+i*9
            b=[20,12,29,15,37][abs(i)]+(up if i%2 else -up)+swing*(3-i%3)
            bend=6 if i>0 else -6
            line(INK,x,60,a-bend,52,a,b,w=12)
            line(base,x,60,a-bend,52,a,b,w=10)
            line(light,x,57,a-bend-2,51,a-2,b,w=3)
            for n in range(b+10,53,5):
                u=a-(n-b)*bend//(52-b)
                line(hi,u-4,n,u,n+2)
            r=7 if i else 10
            for d in (-1,1):
                poly(hi,a+d*3,b-3,a+d*(r+1),b-10,a+d*r,b)
            plate(a,b,r,6)
            for d in (-1,1):
                line(INK,a+d,b,a+d*5,b-2,w=3)
                line(glow,a+d,b,a+d*5,b-2)
            jaw(a,b+4,r-1)
        for j in (-2,2,-1,1,0):
            plate(x+j*11,58+abs(j)*2,12,6)
        gem(x,58,6)
    return outlined()


def token(k, r):
    canvas(2*r+1, 2*r+1)
    x=y=r
    h=r*7//10
    if k<4:
        dark,edge,body,rim = [
            '792f29 bc4822 ff9445 ffd48b','35406a 667eae c4defb f6ffff',
            '94400c e1810b ffcd21 fff994','ab400c f57c0a ffd92a fffbbb'
        ][k].split()
        dot(INK,x,y+2,r,h+1)
        dot(dark,x,y+2,r-1,h)
        for j in range(-r+3,r-2,3):
            v=round(h*math.sqrt(1-(j/r)**2))
            line(edge,x+j,y+v-2,x+j,y+v+1)
        dot(INK,x,y-1,r,h+1)
        dot(rim,x,y-1,r-1,h)
        dot(edge,x,y,r-1,h-1)
        dot(body,x,y-1,r-2,h-1)
        dot(dark,x,y-1,r-4,h-2)
        dot(edge,x,y,r-4,h-3)
        dot(body,x,y,r-5,h-3)
        dot(WHITE,x-r//2,y-h+1,r//5,1)
        line(rim,x+r-3,y-2,x+r-3,y+1)
        if k==3:
            poly(dark,x-6,y-8,x-3,y-6,x,y-10,x+3,y-6,x+6,y-8,x+4,y-3,x-4,y-3)
            line(rim,x-5,y-9,x-3,y-7,x,y-11,x+3,y-7,x+5,y-9)
            dot('fe2546',x,y-6,1)
            for d in (-1,1):
                star(x+d*(r-7),y+1,rim,1)
        s=('1','5','25','100')[k]
        glyphs={'1':'010110010010111','5':'111100111001111','2':'111001111100111',
                '0':'111101101101111'}
        scale=2 if (r>=14 and k<3) or (r>=20 and k==3) else 1
        w=2 if k<2 or r>=12 else 1
        for off,c in [(1,rim),(0,dark)]:
            for n,ch in enumerate(s):
                a=x-(len(s)*4-1)*w//2+4*w*n
                b=y-(5*scale)//2-1+off if k<3 else y-2+off
                for j,v in enumerate(glyphs[ch]):
                    if v=='1':
                        l=a+j%3*w
                        t=b+j//3*scale
                        box(c,l,t,l+w-1,t+scale-1)
    elif k in (4,10):
        dark,base,shine=('860d40','fc1540','ff91a7') if k==4 else ('461076','a049f6','eeaeff')
        w=r-2
        poly(base,2,y-3,x-w//2,3,x+w//2,3,2*r-2,y-3,x,2*r-2)
        poly(dark,2,y-3,x-w//2,y-3,x,2*r-2,2*r-2,y-3,x+w//2,y-3,x,2*r-5)
        poly(shine,2,y-3,x-w//2,3,x,4,x-w//2,y-3)
        poly(WHITE,x-w//2,y-3,x,4,x+w//2,y-3)
        poly(shine,x-w//2,y-3,x,y-3,x,2*r-5)
        line(shine,x+w//2,4,2*r-3,y-4,x+w//2,y-4)
        star(x-w//2,5)
    elif k==5:
        w=r-2
        box('7b2424',2,y-h+3,2*r-2,y+h)
        box('c95a21',4,y-h+1,2*r-4,y+h-2)
        for j in range(3-h,h-1,4):
            line('973526',3,y+j,2*r-3,y+j)
            line('f8872e',x-4,y+j+1,x+3,y+j+1)
        for j in (-h+2,h-1):
            box(GOLD,3,y+j-1,2*r-3,y+j+1)
            line(BRASS,4,y+j-1,2*r-4,y+j-1)
        for a in (3,2*r-6):
            box(RUST,a,y-h+2,a+3,y+h)
            box(GOLD,a,y-h+2,a+2,y+h-1)
            line(BRASS,a,y-h+2,a,y+h-2)
            dot(INK,a+1,y+h-3)
        box(INK,2,y-2,2*r-2,y)
        box(INK,x-4,y-4,x+4,y+5)
        box(GOLD,x-3,y-3,x+3,y+4)
        box(BRASS,x-3,y-3,x+3,y-1)
        dot(INK,x,y,1)
        line(INK,x,y,x,y+2)
        star(x+3,y-4)
    elif k==9:
        poly(RUST,1,y+h-1,4,y-h,2*r-5,y-h,2*r-1,y+h-1)
        poly(GOLD,2,y+h-4,5,y-h,2*r-6,y-h,2*r-3,y+h-4)
        poly(BRASS,5,y-h,2*r-6,y-h,2*r-8,y-h+3,3,y-h+3)
        line(WHITE,3,y+h-4,2*r-4,y+h-4)
        box('7d2b0b',x-6,y-4,x-2,y-3)
        box('7d2b0b',x-4,y-3,x-3,y+2)
        box('7d2b0b',x-7,y+1,x-4,y+2)
        box('7d2b0b',x-7,y-1,x-6,y)
        line('7d2b0b',x+2,y+2,x+2,y-4,x+6,y-4,x+6,y-1,x+2,y-1,w=2)
        star(x-6,y-h+1)
    else:
        dot(INK,x,y,r-1)
        dot('286cd6',x,y,r-2)
        dot('59e1ff',x-1,y-1,r-3)
        if k==6:
            for j in range(r-1):
                a=int(math.sqrt((r-2)**2-j*j))
                line('619add' if j>h else WHITE,x-a,y+j,x+a,y+j)
            box(INK,2,y-1,2*r-2,y+1)
            dot(INK,x,y,r//3+1)
            dot(SILVER,x,y,r//3)
            dot(WHITE,x-1,y-1,r//4)
            dot('3f79ef',x,y,1)
        elif k==7:
            dot('2360cb',x,y,r-3)
            dot('281076',x,y,r-5)
            diamond(CYAN,x,y,r//2,r-4)
            diamond('1d3899',x,y,r//2-2,r-6)
            line(WHITE,x-1,y-r//3,x+2,y-1,x-2,y+1,x+1,y+r//3)
        else:
            for j,c in enumerate(['ff3179','ff9427','ffeb3c','47ef9f','3985ff','cf5fff']):
                pen.pieslice((2,2,2*r-2,2*r-2),j*60,j*60+60,fill='#'+c)
            dot('7a177a',x,y,r-4)
            pts=[]
            for i in range(10):
                a=i*math.pi/5
                d=(r-3) if i%2==0 else r*.39
                pts.extend((x+round(math.sin(a)*d),y-round(math.cos(a)*d)))
            poly(GOLD,*pts)
            poly(BRASS,x,3,x,y,*pts[12:])
            dot(WHITE,x-1,y-1,1)
        dot(WHITE,x-r//3,y-r//2,2,1)
    return outlined()


def pack(data):
    # High bit denotes repeated index. Literal runs can contain any palette entry.
    out=[]
    i=0
    while i<len(data):
        n=1
        while n<128 and i+n<len(data) and data[i+n]==data[i]:
            n+=1
        if n>=3:
            out.extend([127+n,data[i]])
        else:
            while n<128 and i+n<len(data) and not (i+n+2<len(data) and data[i+n]==data[i+n+1]==data[i+n+2]):
                n+=1
            out.append(n-1)
            out.extend(data[i:i+n])
        i+=n
    return out


def bake():
    data=[]
    palette=[]
    entries=[]
    def add(pic, bg=False):
        if not pic.getcolors(255):
            pic=pic.quantize(240,dither=Image.Dither.NONE).convert('RGB')
        index={0:0}
        buf=[]
        for a,b,c in (pic.get_flattened_data() if hasattr(pic,'get_flattened_data') else pic.getdata()):
            key=((a>>3)<<11)|((b>>2)<<5)|(c>>3)
            buf.append(index.setdefault(key,len(index)))
        assert len(index)<=256 and (not bg or min(buf)>0)
        entries.append((len(data),len(palette),pic.width,pic.height))
        data.extend(pack(buf) if bg else buf)
        palette.extend(index.keys())
    for i in range(8):
        add(background(i),True)
    print('Packed backgrounds:',len(data))
    for i in range(12):
        for j in range(4):
            add(hero(i,j))
    for i in range(9):
        for j in range(3):
            add(boss(i,j))
    for i in range(11):
        for r in (9,12,14,16,18,20,22,24):
            add(token(i,r))
    print('Total indexed artwork:',len(data)+len(palette)*2+8*len(entries),'bytes')
    assert len(palette)<65536
    lines=['/* Generated by tools/gen_art.py. */','#include "cpr_art.h"',
           'const Art cpr_atlas[] = {']
    lines += ['    {%d,%d,%d,%d},'%v for v in entries]
    for name,values,bits in [('palette',palette,16),('indices',data,8)]:
        lines+=['};',f'const uint{bits}_t cpr_{name}[] = {{']
        for i in range(0,len(values),32):
            lines.append('    '+','.join(map(str,values[i:i+32]))+',')
    return '\n'.join(lines+['};',''])


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--check',action='store_true')
    path=SRC/'cpr_art.c'
    output=bake()
    if parser.parse_args().check:
        if path.read_text('utf8')!=output:
            raise SystemExit('stale atlas, run tools/gen_art.py')
    else:
        path.write_text(output,'utf8',newline='\n')

