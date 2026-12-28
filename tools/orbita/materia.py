"""Órbita: los materiales (seis capas de 1024² que se repiten) y las imágenes de planeta.c, comprimidas para el visor.
RG: inclinación; B: aspereza; A: tono. 0 pintura, 1 metal cepillado, 2 tela, 3 piso de goma, 4 lámina dorada, 5 celdas solares.
materia.py CRUDAS SALIDA"""
import numpy as np, sys, shutil
from pathlib import Path
from scipy.ndimage import gaussian_filter
import astc_encoder as A
sys.path.insert(0,str(Path(__file__).resolve().parents[1])); from astc import encode, context, SW
rng=np.random.default_rng(19); N=1024; j,i=np.mgrid[:N,:N]
k=np.fft.fftfreq(N)*N; kx,ky=np.meshgrid(k,k); r=np.hypot(kx,ky); r[0,0]=1
def unit(a): a=a-a.mean(); return a/a.std()
def field(s): return unit(np.real(np.fft.ifft2(np.fft.fft2(rng.normal(size=(N,N)))*s)))
soft=lambda a,b=400: field(r**-a*np.exp(-(r/b)**2)*(r>1)); blur=lambda a,s: gaussian_filter(a,s,mode='wrap')
def scratches(n,l0,l1,w):
    h=np.zeros((N,N))
    for _ in range(n):
        x,y=rng.random(2)*N; t=rng.uniform(0,np.pi); L=int(rng.uniform(l0,l1)); s=np.arange(L); c=rng.normal(0,.0012)
        X=(x+s*np.cos(t)).astype(int)%N; Y=(y+s*np.sin(t)+c*s*s).astype(int)%N; h[Y,X]=np.maximum(h[Y,X],rng.uniform(.3,1)*np.sin(np.pi*s/L)**.4)
    return blur(h,w)
layers=[]
def add(h,rough,tone,depth):
    gx=(np.roll(h,-1,1)-np.roll(h,1,1))*.5*depth; gy=(np.roll(h,-1,0)-np.roll(h,1,0))*.5*depth
    layers.append(np.stack([.5-np.clip(gx,-1,1)*.5,.5-np.clip(gy,-1,1)*.5,np.clip(rough,0,1),np.clip(tone,0,1)],-1))
# 0 pintura satinada: cáscara de naranja muy fina, marcas de manos y alguna raya
s=scratches(130,20,220,.7); f=soft(1.8,40); peel=field(np.exp(-((r-150)/70)**2)); add(peel*.10-s*1.2+soft(2.4,20)*2.,.42+.06*f+.30*s,.62+.012*f-.18*s+.02*peel,.5)
# 1 metal cepillado
hair=field(np.exp(-(ky/500.)**2)*np.exp(-(kx/7.)**2)*(np.abs(ky)>30)); f=soft(1.8,60); s=scratches(160,30,300,.7); add(hair*.02-s*.6,.32+.05*f+.05*hair+.25*s,.60+.018*hair+.015*f+.08*s,.5)
# 2 tela tejida
weave=np.where(((i//4)+(j//4))%2==0,np.sin(np.pi*((j%4)+.5)/4),np.sin(np.pi*((i%4)+.5)/4)); fold=soft(2.6,14)
add(weave*1.1+fold*14+field(np.exp(-((r-300)/120)**2))*.25,.88+.05*weave,.55+.16*(weave-.6)+.022*soft(1.5,200),.42)
# 3 piso de goma con puntos bajos, gastado donde se camina
P=32; a,b=(j%P)-P/2+.5,(i%P)-P/2+.5; dot=1/(1+np.exp((np.hypot(a,b)-9)*1.4)); g=field(np.exp(-((r-230)/130)**2)); f=soft(1.7,50); add(dot*3.0+g*.22,.56-.13*dot+.05*f+.05*g,.56+.10*dot+.025*f+.05*g,.6)
# 4 lámina dorada, arrugada: caras planas con quiebres
h=np.full((N,N),-1e9)
for _ in range(420):
    x,y,t=rng.random(3)*(N,N,2*np.pi); q=rng.uniform(.25,1.); dx=(j-x+N/2)%N-N/2; dy=(i-y+N/2)%N-N/2; h=np.maximum(h,-np.hypot(dx,dy)*.5+q*(dx*np.cos(t)+dy*np.sin(t))*.5+rng.uniform(0,18))
add(blur(h,1.2)*.9+soft(2.2,60)*2.5,.24+.05*soft(1.6,90),.60+.05*soft(1.6,90),.8)
# 5 celdas: apenas una trama
g=soft(1.8,30); add(soft(2.4,8)*1.5,.20+.04*g,.60+.10*g+.05*((j//8)%2),.3)
out=Path(sys.argv[2]); raw=Path(sys.argv[1])
(out/'orbita_materia').write_bytes(encode(np.uint8(np.stack(layers)*255+.5).tobytes(),6))
def pack(name,w,h,mips,to):   # una imagen sola, con sus copias chicas si las lleva
    a=np.frombuffer((raw/name).read_bytes(),'u1').reshape(h,w,4).astype('f4'); c=context(); b=[]
    while True:
        b.append(c.compress(A.ASTCImage(A.ASTCType.U8,w,h,1,data=np.uint8(a+.5).tobytes()),SW))
        if not mips or min(w,h)<=4: break
        a=a.reshape(h//2,2,w//2,2,4).mean((1,3)); w//=2; h//=2
    (out/to).write_bytes(b''.join(b))
pack('planeta.cruda',4096,2048,True,'orbita_planeta'); pack('vialactea.cruda',2048,1024,True,'orbita_cielo'); pack('luna.cruda',2048,1024,True,'orbita_luna')
pack('afuera.cruda',2048,2048,False,'orbita_sol'); pack('cabina.cruda',2048,2048,False,'orbita_cabina')
for n in ('orbita.malla','orbita_anillos'): shutil.copy(raw/n,out/n)
