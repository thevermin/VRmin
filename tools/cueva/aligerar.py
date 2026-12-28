"""Cueva: achica la malla sin que se note. La roca lisa y pareja de luz queda con triángulos grandes; los filos y los bordes de
sombra, con los chicos. Después ordena todo para la placa. aligerar.py CARPETA (lee cueva.cruda, escribe cueva.malla)."""
import numpy as np, meshoptimizer as mo, sys, ctypes as C
from pathlib import Path
U,F,Z=C.POINTER(C.c_uint),C.POINTER(C.c_float),C.c_size_t; f=mo.simplifier.lib.meshopt_simplifyWithAttributes   # (al paquete le faltan los tipos de esta función)
f.argtypes=[U,U,Z,F,Z,Z,F,Z,F,Z,C.POINTER(C.c_ubyte),Z,C.c_float,C.c_uint,F]; f.restype=Z
d=Path(sys.argv[1]); b=(d/'cueva.cruda').read_bytes(); nv,solid,water=map(int,np.frombuffer(b,'<u4',3))
v=np.frombuffer(b[12:12+32*nv],'u1').reshape(nv,32); ix=np.frombuffer(b[12+32*nv:],'<u4').copy()
pos=v[:,:12].copy().view('<f4').reshape(nv,3); a=v[:,12:].astype('f4')/255; kind=v[:,15]//40
rock=ix[:solid].reshape(-1,3); isrock=kind[rock[:,0]]==0; rest=rock[~isrock]; rock=rock[isrock].ravel().astype('u4')
# lo que se mira para decidir: normal, horas de sol, rebote, cielo, farol, calcita, musgo, humedad y si está bajo el agua
use=[0,1,2, 4,5,6,7, 8,9,10,11, 12,13, 16,17,18,19]; w=np.array([.10]*3+[.16]*4+[.05]*4+[.12,.14]+[.04,.05,.04,.10],'f4')
near=np.linalg.norm(pos*[1,.5,1],axis=1); E=float(sys.argv[2]) if len(sys.argv)>2 else .012
out=np.zeros(len(rock),'u4')
n=mo.simplify_with_attributes(out,rock,pos.astype('f4'),a[:,use].astype('f4').copy(),w,target_index_count=len(rock)//6,target_error=E,options=mo.SIMPLIFY_ERROR_ABSOLUTE)
rock=out[:n].reshape(-1,3); print('roca:',isrock.sum(),'→',len(rock),'triángulos')
# el que no recibe sol copia la hora de sus vecinos con sol, al revés (como darkSide en cueva.c: los vecinos ahora son otros)
v=v.copy(); e=np.vstack([rock[:,[0,1]],rock[:,[1,2]],rock[:,[2,0]]]); e=np.vstack([e,e[:,::-1]]).astype(int)
for c in (16,18):
    x,y=v[:,c]/255.,v[:,c+1]/255.; lit=x<y; A,B=e[~lit[e[:,0]]&lit[e[:,1]]].T; K=np.bincount(A,minlength=nv); k=np.flatnonzero(K); m=np.bincount(A,(x[B]+y[B])/2,nv)[k]/K[k]
    v[k,c]=np.clip((m+.054)*255+.5,0,255); v[k,c+1]=np.clip((m-.054)*255+.5,0,255)
# de cerca a lejos por zonas de 1,6 m (lo tapado se descarta sin pintarlo), y adentro de cada zona en el orden que menos puntos repite
# (primero toda la roca y después el farol y las hojas: cada grupo tiene su shader)
t=np.vstack([rock,rest]); prop=np.arange(len(t))>=len(rock); c=pos[t].mean(1); z=np.floor((c-pos.min(0))/1.6).astype(int); far=np.minimum(15,np.linalg.norm(c-[0,1.6,0],axis=1).astype(int)); key=prop*10**8+far*10**6+z[:,0]*10**4+z[:,1]*100+z[:,2]
o=np.argsort(key,kind='stable'); t=t[o]; key=key[o]; cut=np.flatnonzero(np.diff(key))+1; final=[]
for q in np.split(t,cut):
    f=q.ravel().astype('u4').copy(); u,g=np.unique(f,return_inverse=True); g=g.astype('u4').ravel(); r=np.zeros_like(g); mo.optimize_vertex_cache(r,g,len(g),len(u)); final.append(u[r])
S=np.concatenate(final+[ix[solid:]]).astype('u4'); used,first=np.unique(S,return_index=True); order=used[np.argsort(first)]; to=np.zeros(nv,'u4'); to[order]=np.arange(len(order)); S=to[S]
# dos tiras de datos: el lugar solo (8 bytes; la placa lo lee aparte para saber qué se ve) y el resto (20)
lo=pos.min(0)-.01; size=float((pos.max(0)-lo).max()+.01); p=np.zeros((len(order),4),'<u2'); p[:,:3]=np.round((pos[order]-lo)/size*65535); p[:,3]=v[order,26].astype(int)*257
with open(d/'cueva.malla','wb') as f:
    f.write(np.array([len(order),n//3*3+len(rest)*3,water,len(rock)*3],'<u4').tobytes()+np.array([*lo,size],'<f4').tobytes()+p.tobytes()+v[order,12:].tobytes()+S.astype('<u4').tobytes())
print('total:',len(order),'puntos,',len(S)//3,'triángulos')
