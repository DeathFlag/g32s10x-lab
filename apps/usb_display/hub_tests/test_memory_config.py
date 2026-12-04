"""Package-level checks: actual linked header, boot bounds, CRC and config."""
from pathlib import Path
import struct,sys,hashlib,argparse,json
base=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(base/'tools'))
from configure_aps256 import patch_spl,crc7,PATCHES,configure_text,NEW_SPL
parser=argparse.ArgumentParser();parser.add_argument('--theme');args=parser.parse_args()
theme=args.theme or json.loads((base/'source/app/usb_display/theme_config.json').read_text())['theme']
assert theme and all(c.islower() or c.isdigit() or c=='_' for c in theme)
artifacts=base/'artifacts'/theme

old=(base/'source/spl-16m.bin').read_bytes()
new=(base/'source/spl-32m.bin').read_bytes()
assert patch_spl(old)==new and crc7(b'123456789')==0x75
assert len(old)==len(new)==32768
length=struct.unpack_from('<I',new,16)[0]
assert new[9]==crc7(new[2048:length])
assert {i for i,(a,b) in enumerate(zip(old,new)) if a!=b}=={9,0xb09,0xef5,0xf0b}
for offset,(before,after) in PATCHES.items():
    word=struct.unpack_from('<I',new,offset)[0]
    assert word==after and word&0x7f==0x37 # LUI, same destination register
    assert word&0xfff==before&0xfff
broken=bytearray(old);broken[0x800]^=1
try:patch_spl(bytes(broken))
except ValueError:pass
else:raise AssertionError('Unknown SPL accepted')

app=(artifacts/'g32s10_v1.bin').read_bytes()
magic,version,entry,image_end,heap_start,heap_end,bss_end,start=struct.unpack_from('<8I',app,0x114)
assert magic==0x534f5452 and version==1 and start==0x80000000
assert start<=entry<image_end<=heap_start==bss_end<heap_end==0x82000000
assert struct.unpack_from('<I',new,0xf08)[0]&0xfffff000==heap_end
assert struct.unpack_from('<I',new,0xef2)[0]&0xfffff000==heap_end-start
assert (artifacts/'spl_with_zero.bin').read_bytes().startswith(new)
for name in ('sdk.config','usb_display_defconfig'):
    text=(base/'source'/name).read_text(encoding='utf-8')
    assert configure_text(text)==text
    assert 'CONFIG_G32S10_V1_MEM_SIZE=0x2000000' in text and NEW_SPL in text
print('Memory PASS: 32 MiB linked image/heap, exact three SPL LUI changes, NAND CRC7, unknown-SPL rejection')
print('Linker heap capacity:',heap_end-heap_start,'B; upper bank not hardware tested')
print('Theme:',theme,'Full image SHA256:',hashlib.sha256((artifacts/'spl_with_zero.bin').read_bytes()).hexdigest())
