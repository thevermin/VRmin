"""Ciudad: los materiales de la terraza (cinco capas de 1024² que se repiten, una por metro y medio).
RG: inclinación; B: aspereza; A: tono. 0 hormigón, 1 chapa, 2 listones de madera, 3 piedra del piso, 4 tela."""
import numpy as np, sys
from pathlib import Path
from scipy.ndimage import gaussian_filter
rng=np.random.default_rng(77); N=1024; j,i=np.mgrid[:N,:N]
k=np.fft.fftfreq(N)*N; kx,ky=np.meshgrid(k,k); r=np.hypot(kx,ky); r[0,0]=1
def unit(a): a=a-a.mean(); return a/a.std()
def field(s): return unit(np.real(np.fft.ifft2(np.fft.fft2(rng.normal(size=(N,N)))*s)))
soft=lambda a,b=400: field(r**-a*np.exp(-(r/b)**2)*(r>1)); blur=lambda a,s: gaussian_filter(a,s,mode='wrap')
def pits(n,lo,hi):
    h=np.zeros((N,N))
    for x,y,s in zip(rng.integers(0,N,n),rng.integers(0,N,n),lo*(hi/lo)**(rng.random(n)**2.2)):
        m=int(s*2)+2; a=np.arange(-m,m+1); d=np.hypot(*np.meshgrid(a,a)); q=np.clip(1-(d/s)**2,0,1)**.5; I=np.ix_((y+a)%N,(x+a)%N); h[I]=np.maximum(h[I],q*s)
    return h
def scratches(n,l0,l1,w):
    h=np.zeros((N,N))
    for _ in range(n):
        x,y=rng.random(2)*N; t=rng.normal(0,.5)+(rng.random()<.25)*1.5; L=int(rng.uniform(l0,l1)); s=np.arange(L); c=rng.normal(0,.0012)
        X=(x+s*np.cos(t)).astype(int)%N; Y=(y+s*np.sin(t)+c*s*s).astype(int)%N; h[Y,X]=np.maximum(h[Y,X],rng.uniform(.3,1)*np.sin(np.pi*s/L)**.4)
    return blur(h,w)
layers=[]
def add(h,rough,tone,depth):   # depth: qué tan marcada queda la inclinación
    gx=(np.roll(h,-1,1)-np.roll(h,1,1))*.5*depth; gy=(np.roll(h,-1,0)-np.roll(h,1,0))*.5*depth
    layers.append(np.stack([.5-np.clip(gx,-1,1)*.5,.5-np.clip(gy,-1,1)*.5,np.clip(rough,0,1),np.clip(tone,0,1)],-1))
# 0 hormigón visto: burbujas de aire, grano, manchas de humedad que chorrean y alguna grieta
p=pits(900,1.2,11); grain=field(np.exp(-((r-190)/120)**2)); wave=soft(2.); drip=field(np.exp(-(kx/40.)**2-(ky/3.)**2)*(r>1)); crack=np.exp(-(np.abs(soft(1.9,200))*26)**1.2)*(soft(2.2)>.5)
add(-p*.8+grain*.32+wave*2.2-crack*1.6,.62+.10*grain*.4+.08*wave-.05*drip+.12*(p>0),.56+.07*wave+.035*drip+.05*grain-.30*np.clip(p/5,0,1)-.25*crack,.75)
# 1 chapa pintada: casi lisa, con rayas, marcas de dedos y bordes gastados
s=scratches(420,40,420,.7); f=soft(1.7,60); hair=field(np.exp(-(kx/500.)**2-(ky/500.)**2)*np.exp(-(kx/14.)**2)*(np.abs(ky)>40))
add(-s*2.2+hair*.10+soft(2.4,30)*3.0,.40+.13*f+.45*s+.04*hair,.60+.07*f+.45*s+.04*hair,.55)
# 2 listones: ocho por baldosa, con la veta a lo largo y la junta entre uno y otro
P=128; u=j%P; b=j//P; edge=np.minimum(u,P-1-u); H=np.zeros((N,N)); T=np.zeros((N,N)); warp=soft(2.1,24)
for q in range(8):
    o=rng.random()*N; a=(j-(q+.5)*P)+warp*9*rng.uniform(.6,1.5); ring=np.sin((a*rng.uniform(.10,.17)+np.sin(2*np.pi*(i+o)/N)*rng.uniform(1,3)+np.roll(warp,int(o),1)*2.4)); H=np.where(b==q,ring,H); T=np.where(b==q,rng.uniform(-.13,.13),T)
fibre=field(np.exp(-(kx/10.)**2)*np.exp(-(ky/330.)**2)*(np.abs(ky)>30)); gap=np.exp(-(edge/3.2)**2); round_=-np.exp(-edge/7.)*5
add(round_-gap*3+H*.30+fibre*.34,.46+.07*H*.5+.07*fibre+.35*gap,.55+T+.10*H+.07*fibre-.5*gap,.55)
# 3 piedra del piso: porosa, con vetas suaves
p=pits(2600,.8,4.5); g=field(np.exp(-((r-260)/150)**2)); v=soft(1.6,120)
add(-p*.55+g*.28+v*1.1,.52+.10*v+.07*g+.10*(p>0),.55+.13*v+.07*g-.22*np.clip(p/3,0,1),.70)
# 4 tela tejida
W=N/128; weave=np.where(((i//4)+(j//4))%2==0,np.sin(np.pi*((j%4)+.5)/4),np.sin(np.pi*((i%4)+.5)/4)); fold=soft(2.6,14)
add(weave*1.1+fold*16+field(np.exp(-((r-300)/120)**2))*.25,.86+.05*weave,.55+.16*(weave-.6)+.09*soft(1.5,200),.42)
sys.path.insert(0,str(Path(__file__).resolve().parents[1])); from astc import encode
Path(sys.argv[1],'ciudad_materia').write_bytes(encode(np.uint8(np.stack(layers)*255+.5).tobytes(),5))
