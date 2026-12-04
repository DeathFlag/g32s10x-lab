"""Hand-built silhouette, soft accessories and calibrated landmarks for each student."""
from math import cos, sin, pi

# Neutral coordinates used by the sculpt. Targets are in mm at a common 1272 mm crown.
# Knee, hip, shoulder, chin, shoulder width scale, face width scale.
LANDMARKS = {
    "kayoko":  (248,459,754,806,.719,.698),
    "konoka":  (274,468,755,838,.688,.730),
    "hoshino": (252,464,746,832,.724,.716),
    "hina":    (274,463,727,825,.663,.712),
}

def fit(name,x,y,z,bone):
    knee,hip,shoulder,chin,body_w,face_w=LANDMARKS[name]
    old=(4,209,414,709,776,1272)
    new=(4,knee,hip,shoulder,chin,1272)
    i=0
    while i<4 and y>old[i+1]: i+=1
    yy=new[i]+(y-old[i])*(new[i+1]-new[i])/(old[i+1]-old[i])
    width=face_w if bone==2 else body_w
    if bone in (12,13): width=.83 if name=="hina" else .80
    if bone in (7,8,9,10):
        # Opening the stance widens the footprint without inflating the legs.
        shift={"kayoko":14,"konoka":-6,"hoshino":28,"hina":15}[name]
        x+=(1 if x>0 else -1)*shift*max(0,min(1,(430-y)/240))
    return x*width,yy,z*(.85 if bone in (2,12,13) else .87)

def strip(m,rows,colors):
    """Broad hair ribbons with a convex front and a sealed, shaded underside."""
    last=None
    for x,y,z,w,depth in rows:
        row=[m.vertex((x+w*u,y,z+depth*d)) for u,d in
             ((-1,0),(-.62,.62),(-.04,1),(.63,.61),(1,0),(.31,-.55),(-.64,-.46))]
        if last:
            for i in range(7):
                j=(i+1)%7
                m.quad(last[i],last[j],row[j],row[i],colors[i],1|4)
        last=row

def back_hair(m,name,base,light):
    m.bone=12
    shadow={"kayoko":"#292733","hoshino":"#df95b2","hina":"#b1a8c7","konoka":"#a7a6b3"}[name]
    if name=="kayoko":
        m.rings([(0,1176,-172,39,41),(0,1224,-198,60,42),(0,1252,-190,48,43)],"#9a4653",14)
        # The ponytail arcs away from the scalp before breaking into three tips.
        for k,(dx,tip) in enumerate(((-65,785),(10,810),(80,866))):
            strip(m,[(dx+18,tip,-310-15*k,2,3),(dx+27,tip+40,-347,33,20),
                (dx+16,969,-354,69,35),(dx-12,1110,-339,77,43),
                (dx*.57,1220,-282,65,37),(dx*.26,1269,-219,29,25)],
                [shadow,"#34323f","#41404e","#3a3746","#302c39",shadow,shadow])
    else:
        # The broad rear sheet supplies the mass; individually curled points break its hem.
        bottom={"hina":228,"hoshino":320,"konoka":477}[name]
        spread={"hina":1.32,"hoshino":1.06,"konoka":.90}[name]
        offset={"hina":-11,"hoshino":37,"konoka":-31}[name]
        for i in (-2,-1,0,1,2):
            dx=i*81
            turn=(1 if i>=0 else -1)*(38 if name=="hina" else 20)
            tip=bottom+(i+2)%3*39
            strip(m,[(dx*spread+offset+turn,tip,-192-19*abs(i),3,4),
                (dx*spread+offset+turn,tip+48,-236+8*i,32,17),
                (dx*spread+offset,tip+149,-268+10*i,60,29),
                (dx*1.30+offset*.42,802,-239+12*abs(i),70,39),
                (dx*1.17,1004,-212+15*abs(i),78,55),
                (dx*.83,1152,-171,75,60),(dx*.60,1221,-113,51,40)],
                [base,base,light,light,base,shadow,shadow])
    m.bone=2

def prism(m,xy,near,far,main,side):
    a=[m.vertex((x,y,near)) for x,y in xy]
    b=[m.vertex((x,y,far)) for x,y in xy]
    for i in range(1,len(a)-1):
        m.tri(a[0],a[i],a[i+1],main,1);m.tri(b[0],b[i+1],b[i],main,1)
    for i in range(len(a)):
        j=(i+1)%len(a);m.quad(a[i],a[j],b[j],b[i],side,1)

def equipment(m,name):
    # These are display props in the same coordinate space as the hand; local -Y is forward when aimed.
    m.bone=6
    x=190
    def plate(outline,front,back,paint,edge):
        prism(m,[(x+a,400+b) for a,b in outline],front,back,paint,edge)
    if name=="kayoko":
        plate([(-24,28),(19,29),(23,-26),(13,-213),(-17,-214),(-25,-86)],87,51,"#d8dbe0","#474657")
        plate([(-13,-121),(13,-122),(11,-208),(-14,-209)],89,88,"#4a4958","#484754")
        plate([(-13,-142),(11,-142),(10,-158),(-13,-158)],91,90,"#cc666c","#704358")
    else:
        length={"hina":631,"hoshino":422,"konoka":475}[name]
        main={"hina":"#514654","hoshino":"#e5e7e9","konoka":"#596878"}[name]
        accent={"hina":"#b18a58","hoshino":"#d7a0bc","konoka":"#88abc2"}[name]
        plate([(-24,153),(26,154),(32,86),(22,31),(40,12),(30,-130),
               (18,-length+66),(11,-length),(-14,-length),(-19,-length+79),
               (-30,-133),(-39,-91),(-30,20),(-12,55)],96,42,main,"#393f50")
        for lo,hi in [(-135,-95),(-length+103,-length+127),(45,74)]:
            plate([(-20,lo),(20,lo),(20,hi),(-20,hi)],98,97,accent,main)
        plate([(-48,-93),(-32,-104),(-24,-15),(-40,0)],88,55,"#424455","#353744")
        if name=="hina":
            plate([(-40,-190),(44,-192),(57,-88),(28,-39),(-26,-45),(-50,-83)],108,33,"#51465a","#382f46")
            plate([(-30,-137),(23,-154),(25,-143),(-19,-119)],110,109,"#b39964","#73586f")
    m.bone=1
    if name=="kayoko":
        m.rings([(54,385,-138,77,40),(50,442,-160,100,48),(41,633,-151,94,49),
                 (44,683,-121,69,39)],"#353747",12)
        for y in (478,599):
            m.patch([(-20,y,-189),(124,y+2,-181),(121,y+13,-182),(-18,y+11,-190)],"#88869a")
        for s in (-1,1):
            m.bone=3 if s<0 else 5
            m.rings([(s*178,513,5,55,49),(s*176,544,5,55,53)],"#b45466",12)
    if name=="hoshino":
        # Compact shield stored on her back between actions.
        prism(m,[(-150,692),(-96,740),(63,738),(110,697),(101,431),
                  (11,359),(-118,407)],-83,-132,"#678296","#404e64")
    if name in ("konoka","hoshino"):
        for s in (-1,1):
            m.bone=1
            m.patch([(s*114,460,65),(s*103,461,73),(s*146,351,80),(s*159,351,69)],"#74849b")
    if name=="konoka":
        m.bone=7
        m.rings([(-74,242,0,52,53),(-74,293,0,54,55)],"#efe7da",12)
        m.patch([(-104,286,45),(-46,263,48),(-45,257,48),(-106,280,45)],"#c2bbb6")
