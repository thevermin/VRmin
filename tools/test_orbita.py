"""Órbita con sus shaders y archivos de verdad (Mesa): compila, se ve hacia todos lados, la animación cierra, las luces andan y hay profundidad."""
import sys, numpy as np
sys.path.insert(0,'tools/orbita')
from vista import scene
P='quest-app/app/src/main/assets/panos'; draw=scene(P)
A=lambda *a,**k: np.asarray(draw(*a,size=(640,480),**k)).astype(float)
for yaw in range(0,360,45):
    f=A(yaw,(yaw*7)%60-25); m=f.mean(); assert 5<m<200 and f.std()>8,(yaw,m)   # nunca negro, quemado ni liso
front=A(0); assert np.abs(front-A(0,turn=1)).mean()<.6 and np.abs(front-A(0,turn=.4)).mean()>.8   # la vuelta cierra, y se mueve
assert A(180,-5).mean()>1.5*A(180,-5,cabin=0).mean()   # las luces de la cabina
d=np.abs(front-A(0,off=(.064,0,0))).mean(2); assert d[360:].mean()>1.5*d[60:200,250:400].mean()   # lo cercano cambia entre los ojos y el planeta casi no
b=np.fromfile(P+'/orbita.malla','u1'); n=b[:32].view('<u4'); assert n[2]<=n[1]<3*70000 and len(b)==32+36*int(n[0])+4*int(n[1])
pos=np.frombuffer(b[32:32+36*n[0]].tobytes(),[('p','<f4',3),('r','V24')])['p']; assert np.isfinite(pos).all()
inside=np.frombuffer(b[32+36*int(n[0]):].tobytes(),'<u4')[:n[2]]; near=pos[inside]; assert np.hypot(near[:,0],near[:,2]).min()>.0 and not ((np.hypot(near[:,0],near[:,2])<.45)&(near[:,1]>.05)&(near[:,1]<2.2)).any()   # nada encima de vos
print('Órbita: vistas, animación, luces y profundidad OK;',n[0],'puntos,',n[1]//3,'triángulos')
