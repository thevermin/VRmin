"""El Estudio: los materiales (siete capas de 1024² que se repiten), el jardín y las gotas de jardin.c, comprimidos para el visor.
RG: inclinación; B: aspereza; A: tono. 0 revoque, 1 metal, 2 tela, 3 madera, 4 cuero, 5 lana, 6 ladrillo. materia.py CRUDAS SALIDA"""
import numpy as np, sys, shutil
from pathlib import Path
from scipy.ndimage import gaussian_filter, map_coordinates
import astc_encoder as A
sys.path.insert(0,str(Path(__file__).resolve().parents[1])); from astc import encode, context, SW
rng=np.random.default_rng(29); N=1024; j,i=np.mgrid[:N,:N]
k=np.fft.fftfreq(N)*N; kx,ky=np.meshgrid(k,k); r=np.hypot(kx,ky); r[0,0]=1
def unit(a): a=a-a.mean(); return a/a.std()
def field(s): return unit(np.real(np.fft.ifft2(np.fft.fft2(rng.normal(size=(N,N)))*s)))
soft=lambda a,b=400: field(r**-a*np.exp(-(r/b)**2)*(r>1)); blur=lambda a,s: gaussian_filter(a,s,mode='wrap')
def cells(n):   # manchones con bordes: distancia al más cercano y al segundo
    p=rng.random((n,2))*N; a=np.full((N,N),1e9); b=a.copy()
    for x,y in p:
        d=np.hypot((j-x+N/2)%N-N/2,(i-y+N/2)%N-N/2); m=d<a; b=np.where(m,a,np.minimum(b,d)); a=np.minimum(a,d)
    return a,b
layers=[]
def add(h,rough,tone,depth):
    gx=(np.roll(h,-1,1)-np.roll(h,1,1))*.5*depth; gy=(np.roll(h,-1,0)-np.roll(h,1,0))*.5*depth
    layers.append(np.stack([.5-np.clip(gx,-1,1)*.5,.5-np.clip(gy,-1,1)*.5,np.clip(rough+0*h,0,1),np.clip(tone,0,1)],-1))
# 0 revoque a la cal: ondas de la llana y poros
f=soft(1.7,60); add(soft(2.2,30)*3+soft(1.4,250)*.35,.80+.04*f,.60+.020*f+.008*soft(1.,300),.5)
# 1 metal, apenas trabajado
f=soft(1.8,60); add(soft(1.9,90)*.5,.34+.06*f,.60+.015*f,.4)
# 2 tela tejida
weave=np.where(((i//4)+(j//4))%2==0,np.sin(np.pi*((j%4)+.5)/4),np.sin(np.pi*((i%4)+.5)/4)); slub=field(np.exp(-(kx/4.)**2)*np.exp(-(ky/200.)**2)*(np.abs(ky)>3))+field(np.exp(-(ky/4.)**2)*np.exp(-(kx/200.)**2)*(np.abs(kx)>3))
add(weave*1.1+soft(2.6,14)*12,.90,.55+.16*(weave-.6)+.022*slub+.015*soft(1.5,60),.42)
# 3 madera: anillos cortados a lo largo (la veta corre en x), poros y algún nudo
warp=field(np.exp(-(kx/2.2)**2)*(np.abs(ky)+1)**-1.3*(np.abs(ky)<30)*(r>1))*22
v=j+warp; kn=np.zeros((N,N))
for _ in range(5):
    x,y=rng.random(2)*N; dx=((i-x+N/2)%N-N/2)/3.2; dy=(j-y+N/2)%N-N/2; g=np.exp(-(dx*dx+dy*dy)/(2*22**2)); v=v+g*60; kn=np.maximum(kn,np.exp(-(dx*dx+dy*dy)/(2*7**2)))
ring=(v/N*26)%1; ring=ring**2.2*(1-np.clip((ring-.93)/.07,0,1)); fine=field(np.exp(-(kx/2.5)**2)*np.exp(-(ky/330.)**2)*(np.abs(ky)>40)); pores=np.clip(field(np.exp(-(kx/11.)**2)*np.exp(-(ky/420.)**2)*(np.abs(ky)>90))-1.25,0,3)
big=field(np.exp(-(kx/3.)**2)*np.exp(-(ky/9.)**2)*(r>1)); tone=.63-.17*ring+.028*fine+.045*big-.11*pores-.33*kn
add(-ring*1.1+fine*.16-pores*1.1,.46+.10*ring+.03*fine+.10*pores,tone,.55)
# 4 cuero: granos irregulares y arrugas largas
a,b=cells(2600); g=np.clip((b-a)/9,0,1); w=np.abs(soft(1.9,24)); crease=np.exp(-(w/.045)**2)*np.clip(soft(2.,6),0,1.5); f=soft(1.7,50)
add(blur(g,1.)*3.2-blur(crease,1.2)*3.5+soft(2.3,20)*2,.46-.07*g+.06*f+.12*crease,.60+.05*g+.030*f-.12*crease,.42)
# 5 lana: hebras cortas para todos lados
h=np.zeros((N,N))
for _ in range(26000):
    x,y=rng.random(2)*N; t=rng.uniform(0,np.pi); L=int(rng.uniform(9,24)); s=np.arange(L); c=rng.normal(0,.05); X=(x+s*np.cos(t+c*s)).astype(int)%N; Y=(y+s*np.sin(t+c*s)).astype(int)%N; h[Y,X]=np.maximum(h[Y,X]*.6,rng.uniform(.35,1)*np.sin(np.pi*(s+.5)/L)**.5)
h=blur(h,.8); add(h*4.5+soft(2.2,30)*3,.95-.05*h,.47+.26*h+.025*soft(1.6,40),.5)
# 6 ladrillo y piedra: poros, granos y manchas
f=soft(1.6,120); pit=np.clip(field(np.exp(-((r-90)/60)**2))-1.5,0,3); add(f*1.8-pit*2.6+field(np.exp(-((r-260)/90)**2))*.3,.84+.04*f,.58+.05*f-.10*pit+.03*soft(2.,8),.6)
if __name__=='__main__':
    out=Path(sys.argv[2]); raw=Path(sys.argv[1]); luz=sys.argv[3:]==['luz']   # (con «luz» al final, solo lo del horno)
    if not luz: (out/'estudio_materia').write_bytes(encode(np.uint8(np.stack(layers)*255+.5).tobytes(),7))
    def pack(name,w,h,mips,to):
        a=np.frombuffer((raw/name).read_bytes(),'u1').reshape(h,w,4).astype('f4'); c=context(); b=[]
        while True:
            b.append(c.compress(A.ASTCImage(A.ASTCType.U8,w,h,1,data=np.uint8(a+.5).tobytes()),SW))
            if not mips or min(w,h)<=4: break
            a=a.reshape(h//2,2,w//2,2,4).mean((1,3)); w//=2; h//=2
        (out/to).write_bytes(b''.join(b))
    for n,to in enumerate(() if luz else ('fondo','arboleda','arboles','borde')): pack(f'jardin{n}.cruda',2048,1024,False,'estudio_'+to)   # (sin números: la bajada solo acepta letras)
    if not luz: pack('luces.cruda',2048,1024,False,'estudio_luces'); pack('gotas.cruda',1024,1024,True,'estudio_gotas')
    for n in ('cielo','lamparas','rumbo'): pack(n+'.cruda',2048,2048,False,'estudio_'+n)
    shutil.copy(raw/'estudio.malla',out/'estudio.malla')
