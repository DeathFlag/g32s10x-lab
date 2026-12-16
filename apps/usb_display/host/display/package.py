"""Assemble only the permitted members, never a lab or compiler output tree."""
from pathlib import Path
import sys, hashlib, zipfile, struct, subprocess, os

if not __debug__: raise SystemExit("Enable assertions")
import re
version=re.search(r'^#define HUB_RELEASE\(f\) f\(([0-9,]+)\)$',
    Path(__file__).with_name('display_version.h').read_text('utf8'),re.M)[1].replace(',','.')
filename=f'THE-HUB-Windows-x64-{version}.zip'
members=('HubDisplay.exe','README.md','NOTICE','Music/HubMusic.exe','Music/NOTICE','VDD-modes.xml')
pin='c2f17dd01f67f0d6cb6c99b8e6f3e2cfe7d819a6f950155db1464a91535c5f84'
def sha(b):return hashlib.sha256(b).hexdigest()

def verify_pe(path,expected):
    b=path.read_bytes()
    for directory in (str(Path(__file__).resolve().parent),str(path.resolve().parent)):
        for encoding in ('utf8','utf-16le'):
            assert directory.lower().encode(encoding) not in b.lower(),'Local path embedded in binary'
    p=struct.unpack_from('<I',b,60)[0]
    assert b[p:p+4]==b'PE\0\0' and struct.unpack_from('<H',b,p+4)[0]==0x8664
    assert struct.unpack_from('<H',b,p+24)[0]==523
    assert struct.unpack_from('<II',b,p+24+112+4*8)==(0,0)
    actual=subprocess.check_output(['powershell.exe','-NoProfile','-NonInteractive','-Command',
        '(Get-Item -LiteralPath $env:CHECKPE).VersionInfo.FileVersion'],env=dict(os.environ,CHECKPE=str(path))).strip()
    assert actual.decode()==expected,actual
    print(path.name,expected,'x64 embedded signature absent')

def check(root):
    user=root/'HubDisplay'
    assert sorted(p.relative_to(user).as_posix() for p in user.rglob('*') if p.is_file())==sorted(members)
    assert not (user/'Official').exists()
    with zipfile.ZipFile(root/filename) as z:
        assert z.testzip() is None and tuple(z.namelist())==members
        for name in members:
            data=z.read(name)
            assert data==(user/name).read_bytes()
            print(name,len(data),sha(data))
    verify_pe(user/members[0],version)
    verify_pe(user/members[3],'2.26.0.0')
    assert sha((user/members[3]).read_bytes())==pin
    print(filename,sha((root/filename).read_bytes()))

def build(root):
    src=Path(__file__).resolve().parent
    assert pin.upper() in (src/'music_policy.hpp').read_text(encoding='utf8')
    assert sha((root/'basic/obj/HubMusic.exe').read_bytes())==pin,'Unrecognized helper build'
    inputs=[root/'basic'/name for name in members[:3]]+[root/'basic/obj/HubMusic.exe',src.parent/'mini/NOTICE',root/'basic'/members[5]]
    user=root/'HubDisplay'
    (user/'Music').mkdir(parents=True)
    with zipfile.ZipFile(root/filename,'x') as z:
        for name,path in zip(members,inputs):
            data=path.read_bytes()
            if not name.endswith('.exe'): data=data.replace(b'\r\n',b'\n')
            (user/name).write_bytes(data)
            item=zipfile.ZipInfo(name,(2026,12,16,0,0,0))
            item.create_system=0
            z.writestr(item,data,compress_type=zipfile.ZIP_DEFLATED,compresslevel=9)
    check(root)

if __name__=='__main__':build(Path(sys.argv[1]).resolve())
