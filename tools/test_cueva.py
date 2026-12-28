"""La Cueva con sus shaders y archivos de verdad (Mesa): compila, se ve a toda hora, la animación cierra y hay profundidad."""
import sys, numpy as np
sys.path.insert(0,'tools/cueva')
from vista import scene
P='quest-app/app/src/main/assets/panos'; draw=scene(P)
A=lambda *a,**k: np.asarray(draw(*a,size=(640,480),**k)).astype(float)
for h in range(0,24):
    f=A(h*60+30,yaw=(h*37)%360,pitch=5); m=f.mean()
    assert 5<m<225 and f.std()>5,(h,m)              # nunca negro, quemado ni liso
assert np.abs(A(1439.9)-A(0)).mean()<1.5            # la medianoche no salta
assert np.abs(A(1110,phase=0)-A(1110,phase=2*np.pi)).mean()<.6   # el agua y la brisa cierran el ciclo
dusk=A(1110); assert np.abs(dusk-A(1110,phase=2.)).mean()>.3     # y se mueven
d=np.abs(dusk-A(1110,off=(.064,0,0))).mean((1,2)); assert d[-90:].mean()>1.5*d[190:240].mean()   # lo cercano cambia entre los ojos
pool=lambda t:A(t,yaw=45,pitch=-28,fov=60)[200:400,180:460].mean()
assert pool(725)>1.12*pool(600)                     # al mediodía el rayo del techo cae en la pileta
up=A(1410,yaw=0,pitch=55); assert (up.max(-1)>120).sum()>150      # de noche, las luciérnagas
b=np.fromfile(P+'/cueva.malla','u1'); n=b[:12].view('<u4'); assert n[1]//3<180000 and len(b)==32+28*int(n[0])+4*int(n[1]+n[2])
print('Cueva: horas, agua, luz y profundidad OK;',n[0],'puntos,',n[1]//3,'triángulos')
