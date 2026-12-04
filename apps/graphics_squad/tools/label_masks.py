"""Bake the few interface captions at native panel size with antialiased edges."""
from PIL import Image, ImageDraw, ImageFont
from pathlib import Path
app=Path(__file__).resolve().parents[1]
cn='/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc'
en='/usr/share/fonts/truetype/quicksand/Quicksand-Bold.ttf'
words=[('academy','学园联合演习',22),('victory','作战胜利',46),('defeat','重新集结',42),
       ('complete','MISSION COMPLETE',14),('fight','战术视角',13),('chase','跟随视角',13),
       ('deploy','小队就位',13),('advance','前往下一区域',13),('boss','重装战车',16),
       ('hoshino','星野',20),('kayoko','佳代子',20),('konoka','木乃香',20),('hina','日奈',20),
       ('h_en','HOSHINO',10),('k_en','KAYOKO',10),('s_en','KONOKA',10),('i_en','HINA',10),
       ('one','01',15),('two','02',15),('three','03',15),('four','B',15)]
out=['/* tools/label_masks.py: bitmap captions for the native 480px screen. */',
     'typedef struct { uint8_t width,height; const uint8_t *mask; } label_t;']
for key,title,size in words:
    font=ImageFont.truetype(en if title.isascii() else cn,size*3,index=0 if title.isascii() else 2)
    panel=Image.new('L',(900,240))
    ImageDraw.Draw(panel).text((0,0),title,font=font,fill=255)
    panel=panel.crop(panel.getbbox())
    panel=panel.resize((max(1,round(panel.width/3)),max(1,round(panel.height/3))),Image.LANCZOS)
    data=[(v+8)//17 for v in panel.getdata()]
    if len(data)%2: data.append(0)
    packed=[a*16+b for a,b in zip(data[::2],data[1::2])]
    out.append('static const uint8_t mask_'+key+'[]={' + ','.join(map(str,packed))+'};')
    out.append('static const label_t label_'+key+'={%d,%d,mask_%s};'%(panel.width,panel.height,key))
(app/'assets/labels.inc').write_text('\n'.join(out)+'\n')
