"""Siroco: la textura que se repite (1024²). RG: inclinación de las ondas de arena; B: nubes y polvo; A: grano."""
import numpy as np, sys
from pathlib import Path
rng=np.random.default_rng(77); N=1024
k=np.fft.fftfreq(N)*N; kx,ky=np.meshgrid(k,k); r=np.hypot(kx,ky); r[0,0]=1
def field(shape): return np.real(np.fft.ifft2(np.fft.fft2(rng.normal(size=(N,N)))*shape))
def unit(a): a=a-a.mean(); return a/a.std()
v,u=np.mgrid[:N,:N]/N
# ondas asimétricas, con bifurcaciones (una textura de Gabor pasada por una forma de diente suave)
n=30
warp=unit(field(np.exp(-(r/3.2)**2)))*.26+unit(field(np.exp(-(r/9.)**2)))*.08
base=np.exp(2j*np.pi*(n*u))*np.exp(1j*warp*6)
gab=unit(field(np.exp(-((np.abs(kx)-n)**2/9.+ky**2/26.))))
quad=np.imag(np.fft.ifft2(np.fft.fft2(gab)*2*(kx>0)))
ph=np.angle(gab+1j*quad+1.1*base)
f=(ph/(2*np.pi))%1
h=np.where(f<.66,.5-.5*np.cos(np.pi*f/.66),.5+.5*np.cos(np.pi*(f-.66)/.34))
h=np.real(np.fft.ifft2(np.fft.fft2(h)*np.exp(-(r/170.)**2)))*(.75+.18*np.clip(unit(field(np.exp(-(r/5.)**2))),-2,2))
gx=(np.roll(h,-1,1)-np.roll(h,1,1))*.5; gy=(np.roll(h,-1,0)-np.roll(h,1,0))*.5
s=.5/np.percentile(np.abs(gx),99.5)
nx=np.clip(.5-gx*s,0,1); ny=np.clip(.5-gy*s,0,1)
# velos: ruido fractal estirado por sí mismo
q=unit(field(r**-1.75*(r>.5))); w1=unit(field(r**-2.2*(r>.5))); w2=unit(field(r**-2.2*(r>.5)))
iy=((np.arange(N)[:,None]+w1*34)%N).astype(int); ix=((np.arange(N)[None]+w2*34)%N).astype(int)
cl=q[iy,ix]; cl=np.real(np.fft.ifft2(np.fft.fft2(cl)*np.exp(-(r/230.)**2)))
order=np.argsort(np.argsort(cl.ravel())).reshape(N,N)/N**2
cloud=.5*order+.5*np.clip(.5+.22*unit(cl),0,1)
g=unit(field(np.exp(-((r-300)/150)**2))); grain=np.clip(.5+.2*g,0,1)
out=np.stack([nx,ny,cloud,grain],-1); Path(sys.argv[1]).joinpath('siroco_arena').write_bytes(np.uint8(out*255+.5).tobytes())
