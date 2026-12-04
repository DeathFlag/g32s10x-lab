from pathlib import Path
import struct, json, io, hashlib
import numpy as np
from PIL import Image
from functools import lru_cache
TYPES={5120:'i1',5121:'u1',5122:'<i2',5123:'<u2',5125:'<u4',5126:'<f4'}
LENS={'SCALAR':1,'VEC2':2,'VEC3':3,'VEC4':4,'MAT4':16}
BLOBS={'Kayoko':'5dbb54fc61650735ecaa153154336322904107a0','Konoka':'61eae19ba33cfcd052bbe51dc3c442433e35ddea','Hoshino':'0baeab5a58131e3654766d79184dde4948fca5e0','Hina':'c27832726e73bea6ad6272002b8dfa244d147d2c'}
class Model:
    def __init__(self,name):
        b=Path(name+'.glb').read_bytes()
        assert hashlib.sha1(b'blob '+str(len(b)).encode()+b'\0'+b).hexdigest()==BLOBS[name],name+' checksum'
        l=struct.unpack_from('<I',b,12)[0]
        self.d=json.loads(b[20:20+l]); self.buf=memoryview(b)[28+l:]
        self.nodes=self.d['nodes']
        self.parents={j:i for i,n in enumerate(self.nodes) for j in n.get('children',[])}
    @lru_cache(None)
    def arr(self,i):
        a=self.d['accessors'][i]; v=self.d['bufferViews'][a['bufferView']]
        dtype=np.dtype(TYPES[a['componentType']]); elements=LENS[a['type']]
        return np.ndarray((a['count'],elements),dtype,buffer=self.buf,offset=v.get('byteOffset',0)+a.get('byteOffset',0),strides=(v.get('byteStride',elements*dtype.itemsize),dtype.itemsize))
    @lru_cache(None)
    def texture(self,mat):
        m=self.d['materials'][mat]['pbrMetallicRoughness']
        if 'baseColorTexture' not in m: return np.uint8([[np.array(m.get('baseColorFactor',[1,1,1,1]))*255]])
        t=self.d['textures'][m['baseColorTexture']['index']]['source']
        v=self.d['bufferViews'][self.d['images'][t]['bufferView']]
        off=v.get('byteOffset',0)
        im=Image.open(io.BytesIO(self.buf[off:off+v['byteLength']])).convert('RGBA')
        return np.asarray(im)
    def pose(self,clip,time=0.):
        nodes=[n.copy() for n in self.nodes]
        if clip:
            a=next(a for a in self.d['animations'] if a['name']==clip)
            for c in a['channels']:
                dest=c['target']; s=a['samplers'][c['sampler']]
                times=self.arr(s['input'])[:,0]; values=self.arr(s['output'])
                i=max(0,min(len(times)-1,int(np.searchsorted(times,time,side='right'))-1))
                j=min(i+1,len(times)-1)
                t=max(0.,min(1.,(time-times[i])/(times[j]-times[i]))) if i!=j else 0.
                method=s.get('interpolation','LINEAR')
                if method=='CUBICSPLINE':
                    length=times[j]-times[i]
                    value=(2*t**3-3*t**2+1)*values[3*i+1]+(t**3-2*t*t+t)*length*values[3*i+2]+(-2*t**3+3*t*t)*values[3*j+1]+(t**3-t*t)*length*values[3*j]
                elif method=='STEP' or i==j: value=values[i]
                elif dest['path']=='rotation':
                    first,last=values[i],values[j]; dot=float(np.dot(first,last))
                    if dot<0:last=-last;dot=-dot
                    angle=np.arccos(min(1.,dot))
                    value=first*(1.-t)+last*t if angle<.01 else (first*np.sin((1.-t)*angle)+last*np.sin(t*angle))/np.sin(angle)
                else: value=values[i]*(1.-t)+values[j]*t
                nodes[dest['node']][dest['path']]=value
        @lru_cache(None)
        def world(i):
            n=nodes[i]
            if 'matrix' in n: mat=np.array(n['matrix']).reshape(4,4).T
            else:
                mat=np.eye(4)
                x,y,z,w=np.asarray(n.get('rotation',[0,0,0,1]),dtype=float)
                norm=x*x+y*y+z*z+w*w
                rot=np.array([[1-2*(y*y+z*z)/norm,2*(x*y-w*z)/norm,2*(x*z+w*y)/norm],[2*(x*y+w*z)/norm,1-2*(x*x+z*z)/norm,2*(y*z-x*w)/norm],[2*(x*z-w*y)/norm,2*(y*z+w*x)/norm,1-2*(x*x+y*y)/norm]])
                mat[:3,:3]=rot*np.array(n.get('scale',[1,1,1]))
                mat[:3,3]=n.get('translation',[0,0,0])
            return world(self.parents[i])@mat if i in self.parents else mat
        return world
