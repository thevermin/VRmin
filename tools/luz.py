"""La luz de un paisaje a una hora, calculada una sola vez con su propio shader, como scene_light.h en el visor."""
import os, re, numpy as np
from pathlib import Path
# La imagen suave (soft_look.h); con SUAVE=0 o 1 antes de vista.py, otra fuerza para comparar
LOOK=re.search(r'SOFT_LOOK = R"\((.*?)\)";',(Path(__file__).resolve().parents[1]/'quest-app/app/src/main/cpp/soft_look.h').read_text(),re.S)[1]
if 'SUAVE' in os.environ: LOOK=LOOK.replace('suave=.2;','suave=%f;'%float(os.environ['SUAVE']))
def names(src): return [(n.strip(),int(k)) for k,l in re.findall(r'flat out vec(\d) ([^;]*);',src) for n in l.split(',')]
def uniforms(src,precision='highp'): return ''.join(f'uniform {precision} vec{k} {n};\n' for n,k in names(src))
class Light:
    def __init__(self,ctx,src):
        self.v=names(src); self.p=ctx.program(vertex_shader='#version 300 es\n'+src+'void main(){lights();gl_Position=vec4(0.,0.,0.,1.);}',varyings=[n for n,_ in self.v])
        self.b=ctx.buffer(reserve=4*sum(k for _,k in self.v)); self.a=ctx.vertex_array(self.p,[])
    def __call__(self,minute):
        self.p['minute'].value=minute; self.a.transform(self.b,mode=0,vertices=1); d=np.frombuffer(self.b.read(),'<f4'); out={}; i=0
        for n,k in self.v: out[n]=tuple(float(x) for x in d[i:i+k]); i+=k
        return out
def desk():   # un escritorio de mentira, con ventanas
    d=np.zeros((208,320,4),'u1'); d[...,3]=255; d[...,0]=np.linspace(40,120,320); d[...,1]=60; d[...,2]=np.linspace(190,90,208)[:,None]
    d[40:170,30:180,:3]=245; d[158:170,30:180,:3]=205; d[60:140:9,42:165,:3]=90; d[30:120,200:300,:3]=(28,30,36); d[45:105:8,208:280,:3]=(120,220,150); d[196:208,:,:3]=20
    return d.tobytes()
