"""Convert four verified community GLBs to indexed, animated meshes for graphics3d.
Run with Python, NumPy and Pillow. Source version 5b0618ccf16eb3de3a88710936c0235cfde76db9
at github.com/VoAnhDuc-01/Blue-Archive-3D-Model-Viewer/tree/main/BlueArchiveModel.
"""
import math,struct,sys
from pathlib import Path
import numpy as np
from PIL import Image
from sd_glb import Model
NAMES=['Hoshino','Kayoko','Konoka','Hina']
CLIPS=[('Formation_Idle',6),('Normal_Idle',6),('Normal_Attack_Ing',13),('Move_Ing',14),('Victory_Start',9),('Victory_End',7),('Exs',7)]
def pack_texture(model,mat):
    meta=model.d['materials'][mat]
    im=Image.fromarray(model.texture(mat),'RGBA')
    name=meta['name'].split('_')[-1]
    cap=64 if '_Mouth_' in meta['name'] else 256 if name in ('Body','Hair') else 128
    masked=meta.get('alphaMode')=='MASK'
    if not masked:im.putalpha(255)
    im.thumbnail((cap,cap),Image.Resampling.LANCZOS)
    a=np.asarray(im).astype(np.uint16); r,g,b,t=np.moveaxis(a,2,0)
    c=((r>>3)<<11)|((g>>2)<<5)|(b>>3)
    c[c==0xf81f]=0xf81e
    if masked:c[t<128]=0xf81f
    return c.astype('<u2'),masked
class Blob:
    def __init__(self):self.data=bytearray(16+4*32)
    def put(self,b):
        self.data.extend(bytes(-len(self.data)%4));offset=len(self.data);self.data.extend(b);return offset
def compile_model(blob,name):
    m=Model(name); parts=[];vertices=[];faces=[];materials=[];palette=[];pmap={};gate=[]
    def joint(key):
        if key not in pmap:pmap[key]=len(palette);palette.append(key)
        return pmap[key]
    for ni,n in enumerate(m.nodes):
        if 'mesh' not in n: continue
        mesh=m.d['meshes'][n['mesh']]
        for prim in mesh['primitives']:
            mat=prim['material']; label=m.d['materials'][mat]['name']
            gate.append((ni,label,mesh['name'].startswith('Mouth_')))
            idx=m.arr(prim['indices']).ravel()
            used,local=np.unique(idx,return_inverse=True); local=local.reshape(-1,3)
            a=prim['attributes']
            xyz=m.arr(a['POSITION'])[used]
            uv=m.arr(a['TEXCOORD_0'])[used] if 'TEXCOORD_0' in a else np.zeros((len(xyz),2))
            uv=np.clip(uv,0,1)
            if 'skin' in n:
                sid=n['skin']; wi=m.arr(a['WEIGHTS_0'])[used]; ji=m.arr(a['JOINTS_0'])[used]
                sort=np.argsort(-wi,axis=1); wi=np.take_along_axis(wi,sort,1);ji=np.take_along_axis(ji,sort,1)
                wi=np.maximum(wi,0)
                wi=np.round(wi/np.maximum(wi.sum(1,keepdims=True),1e-9)*255).astype(int)
                wi[:,0]+=255-wi.sum(1)
                bones=np.zeros(ji.shape,'u1')
                for j in np.unique(ji[wi>0]):bones[(wi>0)&(ji==j)]=joint((sid,int(j)))
            else:
                wi=np.zeros((len(xyz),4),int);wi[:,0]=255
                bones=np.zeros(wi.shape,'u1');bones[:,0]=joint((-1,ni))
            # UV seams stay split. Identical positions, UV and weights may safely share a vertex.
            pcm=np.rint(xyz*4096).astype('<i2');uv=np.rint(uv*255).astype('u1')
            normal=m.arr(a['NORMAL'])[used] if 'NORMAL' in a else np.zeros_like(xyz)
            light=normal@np.array([-.25,-.43,.86])
            shade=np.where(light<-.34,207,np.where(light<.12,226,np.where(light<.60,245,255)))
            if label.endswith(('_Face','_EyeMouth','_Eyebrow','_Halo')):shade[:]=255
            records=np.column_stack((pcm,uv,bones,wi,shade)).astype(int)
            unique,remap=np.unique(records,axis=0,return_inverse=True)
            tri=remap[local]
            keep=(tri[:,0]!=tri[:,1])&(tri[:,1]!=tri[:,2])&(tri[:,2]!=tri[:,0]);tri=tri[keep]
            tex,mask=pack_texture(m,mat); th,tw=tex.shape
            texoffset=blob.put(tex.tobytes())
            bias=4 if mesh['name'].startswith('Mouth_') else 2 if label.endswith(('EyeMouth','Eyebrow','Hair_Alpha')) else 0
            materials.append(struct.pack('<IHH',texoffset,tw,th))
            parts.append(struct.pack('<I6H',len(faces),len(tri),len(materials)-1,int(mask),bias,len(vertices),len(unique)))
            start=len(vertices);faces.extend((tri+start).tolist())
            vertices.extend(struct.pack('<3h10B',*r[:12],r[13]) for r in unique)
    assert len(palette)<=255 and len(vertices)<65536
    vo=blob.put(b''.join(vertices));fo=blob.put(np.array(faces,dtype='<u2').tobytes())
    po=blob.put(b''.join(parts));mo=blob.put(b''.join(materials))
    binds=[m.arr(s['inverseBindMatrices']).reshape(-1,4,4).transpose(0,2,1) for s in m.d['skins']]
    clips=[]
    for label,rate in CLIPS:
        a=next(a for a in m.d['animations'] if a['name']==label)
        duration=max(float(m.arr(s['input'])[-1,0]) for s in a['samplers'])
        frames=max(2,int(math.ceil(duration*rate))+1)
        poses=[]; visible=[]
        morph={c['target']['node']:a['samplers'][c['sampler']] for c in a['channels'] if c['target']['path']=='weights'}
        for tick in np.linspace(0,duration,frames):
            world=m.pose(label,float(tick))
            flags=0
            for g,(ni,material,mouth) in enumerate(gate):
                show=True
                if mouth:
                    weight=m.nodes[ni].get('weights',[1.])[0]
                    if ni in morph:
                        channel=morph[ni];times=m.arr(channel['input'])[:,0]
                        sample=max(0,min(len(times)-1,np.searchsorted(times,tick,side='right')-1))
                        weight=m.arr(channel['output'])[sample,0]
                    show=weight<.5
                elif material.endswith('_Shield'): show=label=='Exs'
                elif material.endswith('_Prop01'): show=label=='Exs'
                elif material.endswith('_Prop02'): show=label.startswith('Victory')
                if show:flags|=1<<g
            assert len(gate)<=32
            visible.append(flags)
            mats=[]
            for sid,j in palette:
                mat=world(j) if sid==-1 else world(m.d['skins'][sid]['joints'][j])@binds[sid][j]
                mats.append(mat[:3,:4])
            poses.append(mats)
        flat=np.asarray(poses)
        mx=np.abs(flat).max()
        if not np.all(np.isfinite(flat)): raise ValueError((name,label,mx))
        bits=min(13,int(math.floor(math.log2(32764/max(mx,1e-7)))))
        if bits<3: raise ValueError((name,label,mx))
        off=blob.put(np.round(flat*(1<<bits)).astype('<i2').tobytes())
        maskoff=blob.put(np.array(visible,dtype='<u4').tobytes())
        clips.append(struct.pack('<IIHHH2x',off,maskoff,frames,round(duration*1000),bits))
    co=blob.put(b''.join(clips))
    print(name,'vertices',len(vertices),'triangles',len(faces),'joints',len(palette),'total bytes',len(blob.data),flush=True)
    return struct.pack('<5I6H',vo,fo,po,mo,co,len(vertices),len(faces),len(parts),len(materials),len(palette),len(clips))
if __name__=='__main__':
    blob=Blob()
    for i,name in enumerate(NAMES):
        h=compile_model(blob,name);blob.data[16+i*32:48+i*32]=h
    struct.pack_into('<4I',blob.data,0,0x31445342,1,4,len(blob.data))
    Path(sys.argv[1]).write_bytes(blob.data)
