"""Bake an original seamless oak grain in a single 8-bit channel."""
from pathlib import Path
import numpy as np
from PIL import Image
rng=np.random.default_rng(2004)
def fb(w,h):
    a=rng.normal(size=(h,w)).astype('f')
    return np.asarray(Image.fromarray(np.tile(a,(3,3))).resize((3072,3072),Image.Resampling.BICUBIC))[1024:2048,1024:2048]
v,u=np.mgrid[0:1024,0:1024]/1024
bends=fb(5,8)*.017+fb(13,24)*.0024
phase=(v+bends)*np.pi*88
grain=114+17*fb(6,68)+12*fb(19,168)+8*fb(45,363)+9*np.cos(phase)-19*np.maximum(0,np.sin(phase))**8
grain+=rng.normal(0,4,grain.shape)
out=Path(__file__).resolve().parents[2]/'quest-app/app/src/main/assets/panos/aurora_oak.r8'
# Four deterministic fir silhouettes. Store canopy density and light together.
from PIL import ImageDraw
import random, math
pines=Image.new('L',(1024,1024))
for index in range(4):
    tree=Image.new('L',(512,512))
    brush=ImageDraw.Draw(tree)
    r=random.Random(index+748)
    lean=r.uniform(-26,26)
    def stem(t):return 256+lean*t+3*math.sin(4*t)
    for j in range(500):
        t=j/500
        radius=10*(1-t)+1
        brush.line((stem(t)-radius,505-j,stem(t)+radius,505-j),fill=95)
    for j in range(175):
        t=.082+j*.00515
        y=505-t*500
        ht=1-t
        length=(ht**.89)*r.uniform(42,185)*(.83+.17*math.sin(j*.56))
        side=1 if j%2 else -1
        slope=r.uniform(-.29,.52)+.23*ht-.37*t
        lum=r.randint(94,194)
        if r.random()<.12:continue
        last=(stem(t),y)
        for k in range(1,31):
            u=k/30
            bx=stem(t)+side*length*u
            by=y+length*(slope*u-.25*u**3)+r.uniform(-1,1)
            brush.line((*last,bx,by),fill=lum,width=max(1,round(5*(1-u))))
            last=(bx,by)
            size=(1-u*.8)*r.uniform(.12,.38)*length
            for sign in [-1,1]:
                dy=size*r.uniform(.4,1.2)*sign
                dx=side*size*r.uniform(.06,.9)
                shade=min(255,int(lum+r.uniform(-18,33)-sign*18))
                brush.line((bx,by,bx+dx,by+dy),fill=shade,width=2)
                for m in range(5):
                    v=r.random()
                    ex=bx+dx*v
                    ey=by+dy*v
                    brush.line((ex,ey,ex+side*r.uniform(1,9),ey+r.uniform(-10,6)),fill=shade,width=2)
    pines.paste(tree,(512*(index%2),512*(index//2)))
pines.save(Path(__file__).with_name('canopy.png'))
packed=np.stack([np.clip(grain,24,215).astype('u1'),np.asarray(pines)[::-1]],axis=-1)
out.with_name('aurora.rg8').write_bytes(packed.tobytes())
