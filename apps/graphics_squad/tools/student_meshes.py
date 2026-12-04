"""Author board-native skinned meshes and RGB565 facial materials for the four students."""
from pathlib import Path
from math import sin, cos, pi, sqrt
from PIL import Image, ImageDraw
import struct
from student_detail import back_hair, equipment, fit, strip

HERE=Path(__file__).resolve().parents[1]
ASSETS=HERE/"assets"
ASSETS.mkdir(exist_ok=True)
TAU=2*pi
TWO, GLOW, SOFT, FACE=1,2,4,8
ROOT,BODY,HEAD,LEFT_ARM,LEFT_HAND,RIGHT_ARM,RIGHT_HAND,LEFT_LEG,LEFT_BOOT,RIGHT_LEG,RIGHT_BOOT,TOOL=range(12)
SKIN="#ffebe2"
INK="#363043"
NAVY="#34425c"
IVORY="#fcfaf3"

def rgb(color):
    return tuple(bytes.fromhex(color[1:]))

def shade(color, factor):
    return "#%02x%02x%02x"%tuple(round(min(255,n*factor)) for n in rgb(color))

def packed(color):
    r,g,b=rgb(color)
    return (r>>3)<<11 | (g>>2)<<5 | b>>3

class Mesh:
    def __init__(self,name):
        self.name=name
        self.vertices=[]
        self.faces=[]
        self.bone=BODY

    def vertex(self,p):
        self.vertices.append((*map(round,p),self.bone))
        return len(self.vertices)-1

    def tri(self,a,b,c,color,flags):
        self.faces.append((a,b,c,packed(color),flags))

    def quad(self,a,b,c,d,color,flags):
        self.tri(a,b,c,color,flags)
        self.tri(a,c,d,color,flags)

    def patch(self,points,color,flags=TWO):
        ids=[self.vertex(p) for p in points]
        for i in range(2,len(ids)):
            self.tri(ids[0],ids[i-1],ids[i],color,flags)

    def rings(self,rows,color,steps=12,flags=SOFT,pleat=0,face=False):
        last=[]
        for k,(cx,y,cz,rx,rz) in enumerate(rows):
            row=[]
            for i in range(steps):
                a=TAU*i/steps
                fold=1-pleat*(i%2)
                row.append(self.vertex((cx+rx*sin(a)*fold,y,cz+rz*cos(a)*fold)))
            if k:
                for i in range(steps):
                    j=(i+1)%steps
                    paint=color if isinstance(color,str) else color[k-1]
                    f=flags
                    if face and cos((i+.5)*TAU/steps)>.30:
                        paint="#ffffff"; f|=FACE
                    if pleat and i%2: paint=shade(paint,.92)
                    self.quad(last[i],last[j],row[j],row[i],paint,f)
            else:
                for i in range(2,steps):
                    self.tri(row[0],row[i],row[i-1],color if isinstance(color,str) else color[0],flags|TWO)
            last=row
        for i in range(2,steps):
            self.tri(last[0],last[i-1],last[i],color if isinstance(color,str) else color[-1],flags|TWO)

    def strand(self,keys,color):
        # Tapered locks with a curved front surface, closed from the back.
        self.rings(keys,color,8,SOFT)

    def halo(self,rx,rz,y,color,width=9,segments=32,gaps=(),tilt=.25,offset=0):
        last=[]
        for i in range(segments+1):
            a=TAU*i/segments
            row=[self.vertex((r*sin(a),y+rz*sin(a)*.12+z*cos(a)*tilt,offset+z*cos(a)))
                 for r,z in [(rx,rz),(rx-width,rz-width)]]
            if i and i-1 not in gaps: self.quad(last[0],row[0],row[1],last[1],color,TWO|GLOW)
            last=row

def face_atlas(name):
    # These are authored markings. Four independent eye shapes share one UV convention.
    size=512
    im=Image.new("RGB",(size,size),SKIN)
    draw=ImageDraw.Draw(im)
    def poly(points,color):
        draw.polygon([(round(x*4),round(y*4)) for x,y in points],fill=color)
    def ellipse(box,color):
        draw.ellipse(tuple(round(n*4) for n in box),fill=color)
    def stroke(points,width,color):
        draw.line([(round(x*4),round(y*4)) for x,y in points],fill=color,width=round(4*width),joint="curve")
    def curve(a,b,c,d):
        return [tuple((1-t)**3*a[j]+3*t*(1-t)**2*b[j]+3*t*t*(1-t)*c[j]+t**3*d[j]
                      for j in range(2)) for t in (k/22 for k in range(23))]
    tall={"hina":12.2,"hoshino":11,"kayoko":10,"konoka":14}[name]
    for side in (-1,1):
        center=64+side*26
        def pos(x,y): return center+side*x,y
        eyeliner={"hina":"#4a344f","hoshino":"#754653","kayoko":"#453843","konoka":"#4c4054"}[name]
        def shape(points,color): poly([pos(*p) for p in points],color)
        top=curve((-15,67),(-9,58),(7,54),(16,57))
        lower=curve((16,57),(17,68+tall*.9),(-6,66+tall),(-15,67))
        shape(top+lower,"#fffcfb")
        iris={"hina":"#9578cb","kayoko":"#ad4558","hoshino":"#edac51" if side<0 else "#48b9d9","konoka":"#756880"}[name]
        mask=Image.new("L",im.size,0)
        ImageDraw.Draw(mask).polygon([(round(x*4),round(y*4)) for x,y in [pos(*p) for p in top+lower]],fill=255)
        eyes=im.copy(); d=ImageDraw.Draw(eyes)
        def orb(x,y,rx,ry,col):
            d.ellipse(((x-rx)*4,(y-ry)*4,(x+rx)*4,(y+ry)*4),fill=col)
        orb(center+side,64,10.2,tall,shade(iris,.74))
        orb(center+side,66,8,tall*.77,iris)
        orb(center+side,63,4.2,tall*.63,shade(iris,.48))
        orb(center+side-2.2,59,3.0,3.3,"#fffdfb")
        orb(center+side+3.6,68.5,1.7,1.4,"#f9eee9")
        im.paste(eyes,(0,0),mask)
        shape(top+curve((16,57),(11,54),(0,51),(-14,65)),eyeliner)
        shape([(11,57),(20,53.5),(16,59)],eyeliner)
        brow=curve((-11,51),(0,46),(9,47.5),(14,48))
        stroke([pos(*p) for p in brow],1.4,shade(eyeliner,1.35))
        for i in range(3):
            x=center+side*(9+i*3.1)
            stroke([(x-1.5,78),(x,75.4)],.8,"#eab7b5")
    if name=="konoka":
        poly(curve((57,86),(62,87),(67,89),(74,83))+curve((74,83),(71,96),(59,96),(57,86)),"#a65a67")
    else:
        stroke(curve((58,87),(62,89.5),(68,89 if name=="hoshino" else 87),(71,86)),1.25,"#af7c82")
    ellipse((63,79,65.1,80.3),"#efc6bd")
    return im.resize((128,128),Image.LANCZOS)

def make_head(m):
    m.bone=HEAD
    m.rings([(0,y,z,rx,rz) for y,z,rx,rz in [(776,18,50,55),(802,15,119,114),
        (845,8,181,157),(912,2,221,187),(1000,0,240,200),(1090,0,239,194),
        (1160,-2,207,167),(1217,-4,137,115),(1240,-6,48,45)]],SKIN,24,SOFT,face=True)

def uniform_body(m,name):
    coat={"hina":"#393248","hoshino":"#f8f8f5","kayoko":"#393844","konoka":"#444955"}[name]
    skirt={"hina":"#342d44","hoshino":"#53667b","kayoko":"#433f4a","konoka":"#37435f"}[name]
    m.bone=BODY
    m.rings([(0,692,0,65,58),(0,813,0,63,52)],SKIN)
    m.rings([(0,399,0,141,86),(0,457,0,139,88),(0,576,0,125,83),
             (0,693,0,153,89),(0,741,0,140,78),(0,766,1,75,58)],coat,16)
    if name!="kayoko":
        m.rings([(0,348,0,181,122),(0,368,0,180,120),(0,466,0,145,98)],skirt,24,SOFT,.10)
    else:
        m.rings([(0,338,0,140,100),(0,366,0,152,104),(0,500,0,142,91)],skirt,16)
    if name in ("hoshino","konoka"):
        shirt="#53a1c2" if name=="konoka" else IVORY
        m.patch([(-107,722,63),(-65,494,100),(61,494,101),(102,720,65),(0,756,82)],shirt)
        if name=="hoshino":
            m.patch([(-18,710,94),(3,706,101),(25,560,102),(2,529,111),(-16,552,103)],"#59bdc7")
        else:
            for x,y in [(-47,663),(35,603),(-12,535),(50,696)]:
                for ang in range(5):
                    a=TAU*ang/5
                    m.patch([(x,y,112),(x+13*sin(a-.7),y+13*cos(a-.7),112),
                             (x+18*sin(a),y+18*cos(a),114),(x+12*sin(a+.7),y+12*cos(a+.7),112)],"#f4c4bf")
    if name=="kayoko":
        m.patch([(-98,717,75),(-44,447,107),(61,448,106),(99,719,73),(0,751,82)],"#353741")
        m.patch([(-94,719,81),(-67,713,92),(-38,447,108),(-53,446,108)],"#eee9e8")
        m.patch([(100,714,83),(82,725,91),(47,443,110),(60,445,106)],"#eee9e8")
        m.rings([(0,700,-24,160,103),(0,749,-28,151,98),(0,777,-31,106,66)],"#d5d2d9",16)
    if name=="hina":
        m.rings([(0,722,0,93,75),(0,774,0,84,66)],"#303047")
        for side in (-1,1):
            m.patch([(side*67,739,74),(side*86,722,82),(side*38,678,91)],"#debd71")
        for y in (518,568,618):
            for x in (-35,35):
                m.patch([(x-5,y,96),(x,y+6,99),(x+5,y,96),(x,y-6,97)],"#e2c47c")
    for s in (-1,1):
        m.bone=LEFT_LEG if s<0 else RIGHT_LEG
        m.rings([(s*75,192,0,47,46),(s*74,296,0,48,51),(s*70,421,0,59,55)],
                "#4a4552" if name=="hina" else SKIN,10)
        m.bone=LEFT_BOOT if s<0 else RIGHT_BOOT
        sock="#454457" if name!="hoshino" else "#faf4f0"
        top={"kayoko":89,"hoshino":118,"hina":253,"konoka":242 if s<0 else 96}[name]
        m.rings([(s*76,40,10,46,57),(s*76,top,0,46,47)],sock,10)
        m.rings([(s*76,4,28,60,91),(s*76,23,32,62,92),(s*76,54,33,60,86),
                 (s*76,86,10,47,58),(s*76,101,2,46,48)],
                ["#76808d","#41434f","#514d57","#3c3d4c"],12)
        for y in (49,58):
            m.patch([(s*76-24,y,99),(s*76+21,y+2,101),(s*76+23,y+6,100),(s*76-26,y+4,98)],"#ded8db")
        m.bone=LEFT_ARM if s<0 else RIGHT_ARM
        m.rings([(s*177,543,2,54,52),(s*173,593,0,60,62),(s*155,703,0,63,62),
                 (s*133,741,0,36,41)],coat,12)
        m.bone=LEFT_HAND if s<0 else RIGHT_HAND
        sleeve=SKIN if name=="hoshino" else coat
        m.rings([(s*188,415,32,46,47),(s*188,450,26,52,53),(s*183,510,15,53,53),(s*177,566,3,52,52)],sleeve,10)
        m.rings([(s*190,369,40,23,28),(s*192,382,42,42,37),(s*190,417,36,48,41),
                 (s*186,444,29,35,32)],SKIN,10)
    return coat

def hair(m,name):
    m.bone=HEAD
    base,light={
        "hina":("#d8d3e5","#faf4fb"),"hoshino":("#e4a6c1","#ffd9e8"),
        "kayoko":("#e3e0e8","#fdf8fc"),"konoka":("#c5c2c8","#edeaeb")
    }[name]
    # Sculpt scalp as a continuous surface. The hairline falls behind the ears.
    last=[]
    for band in range(6):
        row=[]
        for i in range(32):
            a=TAU*i/32
            front=max(0,cos(a))
            bottom=875+222*front**2
            y=bottom+(1272-bottom)*[0,.26,.54,.77,.91,1][band]
            rx=[249,255,246,207,145,34][band]; rz=[203,217,216,191,139,29][band]
            row.append(m.vertex((sin(a)*rx,y,-7+cos(a)*rz)))
        if last:
            for i in range(32):
                j=(i+1)%32
                paint=light if band>=3 else base
                if name=="kayoko" and cos(TAU*i/32)<-.03: paint="#33323d"
                m.quad(last[i],last[j],row[j],row[i],paint,SOFT)
        last=row
    for i in range(2,32): m.tri(last[0],last[i-1],last[i],light,TWO|SOFT)
    # Locks follow the skull, then curl slightly off the cheek. Keep the eye openings free.
    profile={
        "hina":[(-154,-177,895),(-77,-114,1057),(13,-32,1110),(90,110,1062),(156,178,887)],
        "hoshino":[(-153,-190,926),(-87,-119,1043),(-12,-33,1010),(66,40,1077),(144,175,933)],
        "kayoko":[(-158,-187,850),(-90,-109,1073),(0,6,1000),(93,120,1058),(160,184,859)],
        "konoka":[(-153,-183,845),(-86,-109,1050),(-12,-41,1065),(65,40,1034),(144,175,862)]
    }[name]
    for index,(top,tip,low) in enumerate(profile):
        edge=abs(top)>135
        z=135 if edge else 203
        paint="#2e2f3c" if name=="kayoko" and index==2 else light
        keys=[(tip,low,z+(14 if edge else 15),2,3),
              (.55*tip+.45*top,low+50,z+13,31 if edge else 30,15),
              (top,1130,z+16,56 if edge else 49,18),
              (top*.85,1207,z-9,52,21),(top*.60,1252,z-72,27,17)]
        strip(m,keys,[base,paint,paint,paint,base,shade(base,.91),base])
    back_hair(m,name,base,light)
    if name=="hoshino":
        m.strand([(10,1235,12,29,17),(22,1293,13,30,15),
                  (48,1349,17,22,12),(86,1378,22,12,8),(113,1363,34,3,4)],light)
    if name in ("hina","kayoko"):
        for s in (-1,1):
            m.strand([(s*88,1229,-61,43,42),(s*98,1274,-66,33,32),
                      (s*122,1320,-49,18,16),(s*(138 if name=="hina" else 121),1359,-34,2,2)],"#302d3d")
            if name=="hina":
                m.strand([(s*188,1102,-36,36,35),(s*220,1150,-35,30,27),
                          (s*230,1194,-29,19,18),(s*263,1218,-22,2,2)],"#3a3045")
    if name=="hina":
        for dy,dx in [(0,0),(34,11)]:
            for i in range(12):
                a=TAU*i/12; b=TAU*(i+1)/12
                m.patch([(154+dx+20*cos(a),1047+dy+22*sin(a),187),
                         (154+dx+20*cos(b),1047+dy+22*sin(b),187),(154+dx+13*cos(b),1047+dy+15*sin(b),188),
                         (154+dx+13*cos(a),1047+dy+15*sin(a),188)],"#d7ad59")

def insignia(m,name):
    m.bone=HEAD
    if name=="hoshino":
        for radius in (114,167):
            m.halo(radius,radius*.62,1448,"#ff9ddd",12,36,(8,9,10,25,26,27),.92,-10)
        for s in (-1,1):
            m.patch([(s*131,1433,0),(s*235,1433,0),(s*215,1444,0),(s*133,1444,0)],"#ffa8e2",TWO|GLOW)
    elif name=="hina":
        m.halo(157,114,1451,"#65377e",19,24,(),.28)
        for i in range(18):
            a=TAU*i/18;b=TAU*(i+1)/18
            m.patch([(156*sin(a),1445+24*cos(a),110*cos(a)),
                     (156*sin(b),1445+24*cos(b),110*cos(b)),
                     (164*sin(b),1501+24*cos(b),115*cos(b))],"#482f58",TWO)
        for s in (-1,1):
            m.patch([(s*174,1460,0),(s*224,1450,0),(s*267,1460,0),(s*216,1472,0)],"#b750df",TWO|GLOW)
    elif name=="kayoko":
        m.halo(129,103,1425,"#fff5df",16,6,(),.72,-21)
        for s in (-1,1):
            m.patch([(s*99,1402,-47),(s*141,1396,-44),(s*162,1365,-35)],"#fff4dc",TWO|GLOW)
    else:
        for i in range(5):
            a=TAU*i/5
            pts=[]
            for j in range(18):
                t=TAU*j/18
                radius=71+55*cos(t)
                u=radius*sin(a)+22*sin(t)*cos(a)
                v=radius*cos(a)-22*sin(t)*sin(a)
                pts.append((u-94,1411+v*.75,v*.61-40))
            for j in range(18):
                k=(j+1)%18
                p,q=pts[j],pts[k]
                m.patch([p,q,(q[0]+4,q[1]+3,q[2]),(p[0]+4,p[1]+3,p[2])],"#fff4df",TWO|GLOW)

def details(m,name):
    m.bone=BODY
    if name=="kayoko":
        for s in (-1,1):
            m.patch([(s*8,627,100),(s*44,670,91),(s*77,645,87),(s*58,618,99),
                     (s*87,628,87),(s*55,593,102),(s*32,596,106),(s*10,549,107)],IVORY)
        m.rings([(0,331,0,153,102),(0,389,0,142,95)],"#a44e61",24,SOFT,.09)
        m.patch([(-67,438,100),(68,438,101),(69,457,101),(-67,457,101)],"#e6e4eb")
    if name=="hoshino":
        for s in (-1,1):
            m.patch([(s*105,710,70),(s*124,698,72),(s*99,507,95),(s*87,508,95)],NAVY)
        m.patch([(64,642,93),(105,636,79),(104,592,85),(62,599,97)],IVORY)
        m.patch([(69,632,95),(97,628,88),(97,617,88),(68,621,96)],"#82afbc")
    if name=="konoka":
        m.bone=HEAD
        m.patch([(-105,863,147),(-63,807,149),(43,796,151),(109,851,147),(83,835,159),
                 (-6,820,166)],"#f5eff0")
    if name=="hina":
        m.bone=BODY
        for s in (-1,1):
            for k in range(4):
                x=s*(144+k*22); y=698-k*10
                m.patch([(x-s*24,y+16,-24),(x+s*19,y+38,-52),(x+s*48,y+80-k*3,-63),
                         (x+s*28,y+8,-74),(x+s*5,y-15,-72)],"#383142")
            m.patch([(s*120,715,-73),(s*198,684,-86),(s*259,315,-135),(s*196,356,-116)],
                    "#9186aa")
    if name in ("hina","kayoko"):
        for s in (-1,1):
            large=name=="hina"
            x,y=(157,621) if large else (132,426)
            f=1.0 if large else .47
            root=(s*x,y,-122); elbow=(s*(x+140*f),y+116*f,-196)
            tip=(s*(x+242*f),y-128*f,-275)
            lobes=[tip,(s*(x+167*f),y-46*f,-233),(s*(x+121*f),y-103*f,-222),
                   (s*(x+81*f),y-23*f,-188),root]
            for a,b in zip(lobes,lobes[1:]): m.patch([elbow,a,b],"#865c8c")
            m.patch([root,(elbow[0],elbow[1]+12,elbow[2]),tip,elbow],"#47394f")
    if name=="konoka":
        m.bone=BODY
        m.rings([(75,480,-121,88,48),(72,515,-145,106,58),(62,686,-146,93,54),
                 (59,725,-128,68,40)],"#444752",10)
    equipment(m,name)

def build(name):
    m=Mesh(name)
    uniform_body(m,name)
    make_head(m)
    hair(m,name)
    details(m,name)
    insignia(m,name)
    return m

NAMES=["hina","kayoko","hoshino","konoka"]
joints=[(0,0,0,-1),(0,451,0,0),(0,779,0,1),(-139,709,0,1),(-177,548,3,3),
        (139,709,0,1),(177,548,3,5),(-70,414,0,0),(-75,209,0,7),(70,414,0,0),
        (75,209,0,9),(190,408,37,6),(0,1193,-158,2)]
def emit():
    chunks=['/* Generated by tools/student_meshes.py. Coordinates in millimetres. */']
    textures=[]
    models=[]
    for name in NAMES:
        m=build(name)
        print(name,len(m.vertices),len(m.faces))
        size={"hina":.94,"hoshino":.97,"kayoko":1.02,"konoka":1.04}[name]
        chunks.append('static const squad_model_vertex_t '+name+'_v[] = {')
        for x,y,z,b in m.vertices:
            u=max(0,min(127,round((240-x)*127/480)))
            v=max(0,min(127,round((1250-y)*127/480)))
            x,y,z=fit(name,x,y,z,b)
            chunks.append('{%d,%d,%d,%d,%d,%d},'%(round(x*size),round(y*size),round(z*size),b,u,v))
        chunks.append('};\nstatic const squad_model_face_t '+name+'_f[] = {')
        chunks.extend('{{%d,%d,%d},%d,%d},'%f for f in m.faces)
        chunks.append('};\nstatic const squad_model_joint_t '+name+'_j[] = {')
        for bone,(x,y,z,parent) in enumerate(joints):
            x,y,z=fit(name,x,y,z,bone)
            chunks.append('{%d,%d,%d,%d},'%(round(x*size),round(y*size),round(z*size),parent))
        chunks.append('};')
        models.append('{%s_v,%s_f,%s_j,%d,%d,%d},'%(name,name,name,len(m.vertices),len(m.faces),len(joints)))
        tex=face_atlas(name)
        textures.extend((r>>3)<<11 | (g>>2)<<5 | b>>3 for r,g,b in tex.getdata())
    chunks+=['static const squad_model_t students[4] = {',*models,'};']
    (ASSETS/'students.inc').write_text('\n'.join(chunks)+'\n')
    (ASSETS/'faces.rgb565').write_bytes(struct.pack('<%dH'%len(textures),*textures))

if __name__=='__main__': emit()
