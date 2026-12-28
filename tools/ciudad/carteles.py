"""Ciudad: los carteles de neón (1024²). R: el trazo; G: el resplandor. Ocho verticales arriba y ocho apaisados abajo.
Palabras comunes, ninguna marca."""
import numpy as np, sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont, ImageFilter
CJK='/usr/share/fonts/opentype/noto/NotoSansCJK-Black.ttc'; LAT='/usr/share/fonts/opentype/inter/Inter-ExtraBold.otf'
if not Path(CJK).exists(): CJK='/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc'
im=Image.new('L',(1024,1024),0); d=ImageDraw.Draw(im)
def fit(t,font,w,h):
    s=8
    while True:
        f=ImageFont.truetype(font,s+2); b=d.textbbox((0,0),t,font=f)
        if b[2]-b[0]>w or b[3]-b[1]>h: return ImageFont.truetype(font,s)
        s+=2
def centre(t,font,x,y,w,h): f=fit(t,font,w,h); b=d.textbbox((0,0),t,font=f); d.text((x+(w-b[2]-b[0])/2,y+(h-b[3]-b[1])/2),t,font=f,fill=255)
tall=['麺屋','夜市','未来','酒場','HOTEL','カフェ','無限','電気街']
for i,t in enumerate(tall):
    x=i*128; d.rounded_rectangle([x+8,8,x+120,504],16,outline=255,width=5)
    n=len(t); h=470/n
    for k in range(n):
        centre(t[k],LAT if t.isascii() else CJK,x+22,20+k*h+5,84,h-12)
wide=['VRMIN','24 HORAS','NEÓN','KARAOKE','SAKE BAR','RAMEN 24','NOODLES','MIRADOR']
for i,t in enumerate(wide):
    x,y=(i%2)*512,512+(i//2)*128
    if i%3: d.rounded_rectangle([x+8,y+8,x+504,y+120],20,outline=255,width=5)
    centre(t,LAT,x+30,y+22,452,84)
core=np.asarray(im.filter(ImageFilter.GaussianBlur(1.1)),float); glow=np.asarray(im.filter(ImageFilter.GaussianBlur(9)),float)*.6+np.asarray(im.filter(ImageFilter.GaussianBlur(24)),float)*.9
out=np.stack([core,np.clip(glow,0,255)],-1).astype('u1'); Path(sys.argv[1],'ciudad_carteles').write_bytes(out[::-1].copy().tobytes())
