"""Check two unsigned builds with Windows catalog hashes (independent of list ID and creation time)."""
import sys,hashlib,subprocess,msvcrt
from pathlib import Path
from ctypes import WinDLL,c_void_p,c_wchar_p,byref,c_uint,create_string_buffer
assert __debug__
left,right=map(Path,sys.argv[1:3])
def files(base):
 result={p.relative_to(base).as_posix():p for p in base.rglob('*') if p.is_file() and p.relative_to(base).parts[0] in ('Display-Lab','HubMusic.exe','NOTICE')}
 if 'HubMusic.exe' not in result:
  for name in ['HubMusic.exe','NOTICE']: result[name]=base/'HubDisplay/Music'/name
 return result
a,b=files(left),files(right)
assert a.keys()==b.keys()
assert len(a)==18,sorted(a)
for name,f in a.items():
 g=b[name]
 if name.lower().endswith('.cat') or name.endswith('Build.json'):continue
 assert f.read_bytes()==g.read_bytes(),name
 print(name,hashlib.sha256(g.read_bytes()).hexdigest(),'identical')
import json
manifests=[]
for root in left,right:
 base=root/'Display-Lab'
 manifest=json.loads((base/'Build.json').read_text(encoding='utf-8-sig'))
 assert len(manifest)==14
 for file,digest in manifest.items():
  assert hashlib.sha256((base/file).read_bytes()).hexdigest()==digest.lower(),file
 manifests.append(manifest)
print("manifest differing entries",[k for k in manifests[0] if manifests[0][k]!=manifests[1][k]])
assert all(k.endswith('.cat') or manifests[0][k]==manifests[1][k] for k in manifests[0])
def dump(cat):
 raw=subprocess.check_output(['certutil.exe','-dump',str(cat)])
 return raw.decode('gb18030','replace').lower().splitlines()
cats=[m['Display-Lab/Driver/hubidd.cat'] for m in (a,b)]
x,y=map(dump,cats)
dif=[(i+1,l,r) for i,(l,r) in enumerate(zip(x,y)) if l!=r]
print('CAT diff',dif)
assert len(x)==len(y) and all(i in (12,13) for i,l,r in dif)
ctl=WinDLL('wintrust')
for algo in ['SHA1','SHA256']:
 h=c_void_p()
 assert ctl.CryptCATAdminAcquireContext2(byref(h),None,c_wchar_p(algo),None,0)
 for file in ['HubIdd.dll','HubIdd.inf']:
  with (cats[1].parent/file).open('rb') as f:
   stream=c_void_p(msvcrt.get_osfhandle(f.fileno()))
   n=c_uint(64);buf=create_string_buffer(64)
   assert ctl.CryptCATAdminCalcHashFromFileHandle2(h,stream,byref(n),buf,0)
   member=buf.raw[:n.value].hex()
   assert all(any(member in line for line in rows) for rows in (x,y))
   print(file,algo,'catalog member',member)
 ctl.CryptCATAdminReleaseContext(h,0)
for root in left,right:
 assert not (root/'Display-Lab/Signed.json').exists()
 assert hashlib.sha256(files(root)['HubMusic.exe'].read_bytes()).hexdigest()=='c2f17dd01f67f0d6cb6c99b8e6f3e2cfe7d819a6f950155db1464a91535c5f84'
 assert 'DriverVer=12/14/2026,1.0.16.0' in (root/'Display-Lab/Driver/HubIdd.inf').read_text(encoding='utf-8-sig')
def verify_files(root):
 return {p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in (root/'Verify').iterdir() if p.is_file()}
x,y=map(verify_files,(left,right))
assert x==y and 'Probe.exe' in x
for key in sorted(x):print('Verify/'+key,x[key],'identical')
print('PASS')
