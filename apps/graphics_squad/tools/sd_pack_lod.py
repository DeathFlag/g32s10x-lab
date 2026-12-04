"""Add a distance LOD to the original mesh package. meshoptimizer 0.23 is build-time only.
Usage: python3 sd_pack_lod.py input.bin libmeshopt.so assets/
"""
from ctypes import CDLL,POINTER,byref,c_float,c_uint,c_size_t,c_void_p,create_string_buffer
from ctypes.util import find_library
import struct,sys
from pathlib import Path

src,library,out=map(Path,sys.argv[1:4])
meshopt=CDLL(str(library.resolve()))
simplify=meshopt.meshopt_simplifyWithAttributes
P=POINTER(c_float);I=POINTER(c_uint)
simplify.argtypes=[I,I,c_size_t,P,c_size_t,c_size_t,P,c_size_t,P,c_size_t,c_void_p,c_size_t,c_float,c_uint,P]
simplify.restype=c_size_t
data=bytearray(src.read_bytes())
def put(b):
    data.extend(bytes(-len(data)%4)); off=len(data);data.extend(b);return off
models=[]
for mi in range(4):
    vo,fo,po,mo,co,nv,nt,np,nm,nj,nc=struct.unpack_from('<5I6H',data,16+mi*32)
    entries=[];sumv=sumf=0
    for p in range(np):
        first,nfaces,mt,cut,bias,base,verts=struct.unpack_from('<I6H',data,po+p*16)
        ix=[s-base for s in struct.unpack_from('<%dH'%(nfaces*3),data,fo+first*6)]
        pos=[];attr=[]
        for i in range(verts):
            x,y,z,u,v,j0,j1,j2,j3,w0,w1,w2,light=struct.unpack_from('<3h10B',data,vo+(base+i)*16)
            pos.extend((x/4096,y/4096,z/4096))
            # UVs protect facial art and uniform features. Four skin-hash projections
            # discourage joining vertices that share a position but animate separately.
            att=[0.]*4
            for j,w in zip((j0,j1,j2,j3),(w0,w1,w2,255-w0-w1-w2)):
                for k in range(4):
                    h=(j*2654435761+(k+1)*1597334677)&0xffffffff
                    att[k]+=w/255.*(((h^(h>>13))>>((3*k)%19))&1)
            attr.extend((u/255,v/255,*att))
        if nfaces>=300 and not bias:
            source=(c_uint*len(ix))(*ix);dest=(c_uint*len(ix))()
            positions=(c_float*len(pos))(*pos);attributes=(c_float*len(attr))(*attr)
            weights=(c_float*6)(.052,.052,.065,.065,.065,.065)
            err=c_float()
            count=simplify(dest,source,len(ix),positions,verts,12,attributes,24,weights,6,None,
                           max(240,int(nfaces*.20)*3),.015,0,byref(err))
            ix=list(dest[:count])
        order=sorted(set(ix));remap={v:i for i,v in enumerate(order)}
        vmap=put(struct.pack('<%dH'%len(order),*order))
        faces=put(struct.pack('<%dH'%len(ix),*(remap[i] for i in ix)))
        entries.append(struct.pack('<IIHH',vmap,faces,len(order),len(ix)//3))
        sumv+=len(order);sumf+=len(ix)//3
    models.append(put(b''.join(entries)))
    print('student',mi,'far',sumv,sumf,'full',nv,nt)
put(struct.pack('<4I',*models))
struct.pack_into('<I',data,4,3);struct.pack_into('<I',data,12,len(data))
lib=CDLL(find_library('lz4'))
srcbuf=create_string_buffer(bytes(data));dest=create_string_buffer(lib.LZ4_compressBound(len(data)))
n=lib.LZ4_compress_HC(srcbuf,dest,len(data),len(dest),11)
assert n>0
(out/'sd-actors.lz4').write_bytes(dest.raw[:n]);(out/'sd_size.h').write_text('#define SD_RAW_SIZE %dU\n'%len(data))
print('package',len(data),'stored',n)
