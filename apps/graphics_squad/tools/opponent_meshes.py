"""Author the helmet gang silhouettes and the armored encounter vehicle."""
from math import pi, sin, cos
from student_meshes import Mesh,ASSETS,SKIN,SOFT,TWO,GLOW
from student_detail import prism

ARMOR="#424c60"; INK="#303142"; WHITE="#f2ebe3"
RIG=[(0,0,0,-1),(0,430,0,0),(0,760,0,1),(-128,701,0,1),(-153,527,0,3),
     (128,701,0,1),(153,527,0,5),(-70,408,0,0),(-73,235,0,7),
     (70,408,0,0),(73,235,0,9),(151,411,32,6)]
def grunt(role):
    m=Mesh(role)
    accent={"rider":"#e58a57","leader":"#c95e66","guard":"#6e91a4"}[role]
    jacket={"rider":"#686c75","leader":"#755166","guard":"#4b5c70"}[role]
    m.bone=1
    m.rings([(0,400,0,142,94),(0,438,0,146,89),(0,603,0,120,84),
             (0,699,0,150,88),(0,727,0,86,60)],jacket,12)
    m.rings([(0,340,0,156,98),(0,365,0,156,98),(0,443,0,127,85)],"#424557",16,SOFT,.08)
    for s in (-1,1):
        m.patch([(s*16,690,90),(s*61,706,76),(s*77,679,73),(s*25,640,90)],WHITE)
        m.bone=7 if s<0 else 9
        m.rings([(s*73,223,0,40,40),(s*70,415,0,55,48)],SKIN,10)
        m.bone+=1
        m.rings([(s*75,40,4,41,42),(s*75,232,1,43,43)],"#4a4656",10)
        m.rings([(s*75,3,30,54,73),(s*75,26,30,56,77),(s*75,64,13,50,60),
                 (s*75,91,0,42,43)],["#363642","#5f5863","#685d66"],10)
        m.bone=3 if s<0 else 5
        m.rings([(s*150,512,0,44,42),(s*142,633,0,54,53),(s*119,702,0,49,52)],jacket,10)
        m.bone+=1
        m.rings([(s*153,418,19,44,45),(s*150,528,0,45,44)],jacket,10)
        m.rings([(s*154,381,27,34,33),(s*154,421,22,43,43)],SKIN,10)
        m.bone=1
    m.bone=2
    m.rings([(0,754,13,73,65),(0,788,8,126,104),(0,851,2,161,130),
             (0,928,-3,158,142)],SKIN,16)
    for s in (-1,1):
        m.rings([(s*139,720,-40,9,9),(s*150,781,-43,39,53),(s*143,894,-47,47,59)],
                "#654751" if role=="leader" else "#494653",9)
    m.rings([(0,851,0,184,158),(0,888,0,205,172),(0,971,-3,213,182),
             (0,1051,-9,203,172),(0,1122,-12,157,131),(0,1164,-15,72,66)],
            [INK,accent,accent,accent,"#f7daba" if role=="rider" else accent],20)
    # Wrap the visor across the face instead of pasting a rectangular emblem on the helmet.
    last=None
    for i in range(15):
        a=(i/14.-.5)*2.74
        x,z=208*sin(a),184*cos(a)+7
        y=885+28*abs(sin(a))
        row=[m.vertex((x,y,z)),m.vertex((x,953+15*abs(sin(a)),z+3)),
             m.vertex((x,964+15*abs(sin(a)),z+1))]
        if last:
            m.quad(last[0],row[0],row[1],last[1],"#47586c" if 3<i<11 else INK,TWO)
            m.quad(last[1],row[1],row[2],last[2],"#b6d1d1",TWO)
        last=row
    m.patch([(-65,1048,175),(-34,1065,177),(-17,1049,183),(6,1065,183),
             (26,1054,184),(-11,1013,188)],WHITE)
    for s in (-1,1):
        m.patch([(s*125,1048,137),(s*153,1033,120),(s*146,1021,132),(s*114,1037,148)],WHITE)
    m.halo(136,85,1250,"#dba1a9",10,22,(),.42,-25)
    m.bone=6
    prism(m,[(139,478),(180,476),(186,300),(170,177),(143,178),(137,287)],76,40,ARMOR,INK)
    if role=="guard":
        m.bone=4
        prism(m,[(-312,739),(-128,740),(-96,684),(-115,310),(-202,263),(-294,306)],
              100,58,"#5d7082",INK)
        m.patch([(-282,645,102),(-138,645,102),(-142,597,102),(-283,598,102)],"#a7c5d0")
        m.patch([(-282,434,102),(-140,433,102),(-140,404,102),(-282,404,102)],accent)
    return m,RIG

def vehicle():
    m=Mesh('armor');m.bone=0
    for s in (-1,1):
        # Wide track housings with independently shaded wheel faces on both flanks.
        m.rings([(s*583,15,0,204,929),(s*583,106,0,224,1026),(s*583,398,0,221,974),
                 (s*573,456,0,178,830)],["#393e4c","#4a4c59","#686675"],12)
        for z in (-658,-340,0,340,658):
            outer=s*794
            outer_ring=[]; hub=[]
            for i in range(12):
                a=i*2*pi/12
                outer_ring.append(m.vertex((outer,210+126*sin(a),z+133*cos(a))))
                hub.append(m.vertex((outer+s*12,210+81*sin(a),z+83*cos(a))))
            for i in range(12):
                j=(i+1)%12
                m.quad(outer_ring[i],outer_ring[j],hub[j],hub[i],"#555562",TWO)
                if i>1:m.tri(hub[0],hub[i-1],hub[i],"#967f72",TWO)
    m.rings([(0,261,-14,650,900),(0,464,0,807,1004),(0,664,-35,720,866),
             (0,716,-46,575,764)],["#635a65","#b19082","#dfba9d"],12)
    m.bone=1
    m.rings([(0,696,-141,460,479),(0,779,-144,500,507),(0,1046,-174,413,430),
             (0,1112,-189,306,317)],["#635a66","#bc8b82","#e0b399"],12)
    m.rings([(-89,1101,-206,148,130),(-89,1151,-210,146,132),(-88,1173,-211,113,101)],ARMOR,12)
    for s in (-1,1):
        x=s*288
        m.patch([(x-73,887,261),(x+73,887,261),(x+54,928,255),(x-52,928,255)],"#f5dec1")
    # Three stepped sections remain readable at the grazing chase angle.
    for z0,z1,r,paint in [(148,536,123,"#9e7779"),(533,1204,73,"#686777"),(1200,1415,104,"#ac8782")]:
        ends=[]
        for z in (z0,z1):
            ends.append([m.vertex((r*cos(i*pi/4),901+r*sin(i*pi/4),z)) for i in range(8)])
        for i in range(8):
            j=(i+1)%8;m.quad(ends[0][i],ends[0][j],ends[1][j],ends[1][i],paint,TWO)
        for i in range(2,8):m.tri(ends[1][0],ends[1][i-1],ends[1][i],INK,TWO)
    return m,[(0,0,0,-1),(0,710,-140,0)]

def emit():
    chunks=['/* Authored by tools/opponent_meshes.py. */']; models=[]
    for m,joints in [grunt('rider'),grunt('leader'),grunt('guard'),vehicle()]:
        n=m.name
        chunks+=['static const squad_model_vertex_t '+n+'_v[]={']
        chunks.extend('{%d,%d,%d,%d,0,0},'%v for v in m.vertices)
        chunks+=['};','static const squad_model_face_t '+n+'_f[]={']
        chunks.extend('{{%d,%d,%d},%d,%d},'%f for f in m.faces)
        chunks+=['};','static const squad_model_joint_t '+n+'_j[]={']
        chunks.extend('{%d,%d,%d,%d},'%j for j in joints);chunks.append('};')
        models.append('{%s_v,%s_f,%s_j,%d,%d,%d},'%(n,n,n,len(m.vertices),len(m.faces),len(joints)))
    chunks+=['static const squad_model_t opponents[] = {',*models,'};']
    (ASSETS/'opponents.inc').write_text('\n'.join(chunks)+'\n')
if __name__=='__main__':emit()
