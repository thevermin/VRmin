"""Cueva: la textura de la roca, que se repite (1024²). RG: inclinación; B: relieve (0 en las grietas); A: manchas."""
import numpy as np, sys
from pathlib import Path
rng=np.random.default_rng(426); N=1024
k=np.fft.fftfreq(N)*N; kx,ky=np.meshgrid(k,k); r=np.hypot(kx,ky); r[0,0]=1
def field(shape): return np.real(np.fft.ifft2(np.fft.fft2(rng.normal(size=(N,N)))*shape))
def unit(a): a=a-a.mean(); return a/a.std()
def warp(a,x,y): 
    j,i=np.mgrid[:N,:N]; u=i+x; v=j+y; i0=np.floor(u).astype(int); j0=np.floor(v).astype(int); f=u-i0; g=v-j0; at=lambda q,w:a[w%N,q%N]
    return (at(i0,j0)*(1-f)+at(i0+1,j0)*f)*(1-g)+(at(i0,j0+1)*(1-f)+at(i0+1,j0+1)*f)*g
def cells(n):   # distancia al borde entre bloques (Voronoi que se repite)
    p=rng.uniform(0,1,(n,2)); q=np.concatenate([p+[a,b] for a in (-1,0,1) for b in (-1,0,1)])*N
    from scipy.spatial import cKDTree
    j,i=np.mgrid[:N,:N]; d,_=cKDTree(q).query(np.stack([i.ravel(),j.ravel()],1),k=2); return (d[:,1]-d[:,0]).reshape(N,N)/N*np.sqrt(n), _[:,0].reshape(N,N)%n
soft=[unit(field(r**-1.9*(r>1)*np.exp(-(r/60.)**2))) for _ in range(6)]
# bloques partidos a dos escalas, cada uno a su altura y con su inclinación
h=np.zeros((N,N))
for n,amp,w in ((22,.9,46),(120,.34,26),(700,.13,12)):
    e,i=cells(n); wx,wy=soft[0]*w+soft[1]*w*.5,soft[2]*w-soft[3]*w*.5
    lift=rng.uniform(-.5,.5,n)[i]; crack=1-np.exp(-(e*2.6)**1.1)
    h+=amp*warp(lift*.55+crack*.55,wx,wy)
fine=unit(field(r**-1.35*(r>14)*np.exp(-(r/330.)**2))); pits=np.clip(unit(field(np.exp(-((r-95)/45)**2)))-1.05,0,2)
ledge=unit(field(np.exp(-(kx/9.)**2-((np.abs(ky)-22)/16.)**2)))
h=unit(h)*.8+.55*soft[4]+.24*fine-.34*pits+.16*ledge
h=np.real(np.fft.ifft2(np.fft.fft2(h)*np.exp(-(r/300.)**2)))
gx=(np.roll(h,-1,1)-np.roll(h,1,1))*.5; gy=(np.roll(h,-1,0)-np.roll(h,1,0))*.5; s=.5/np.percentile(np.abs(gx),99.3)
rank=lambda a:np.argsort(np.argsort(a.ravel())).reshape(N,N)/N**2
out=np.stack([np.clip(.5-gx*s,0,1),np.clip(.5-gy*s,0,1),.65*np.clip(.5+.22*unit(h),0,1)+.35*rank(h),rank(soft[5]+.35*fine)],-1)
sys.path.insert(0,str(Path(__file__).resolve().parents[1])); from astc import encode
Path(sys.argv[1]).joinpath('cueva_roca').write_bytes(encode(np.uint8(out*255+.5).tobytes(),1))
