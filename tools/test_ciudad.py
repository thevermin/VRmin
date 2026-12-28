"""La Ciudad con sus shaders y archivos de verdad (Mesa): compila, se ve a toda hora, la animación cierra, refleja y hay profundidad."""
import sys, numpy as np
sys.path.insert(0,'tools/ciudad')
from vista import scene
P='quest-app/app/src/main/assets/panos'; draw=scene(P)
A=lambda *a,**k: np.asarray(draw(*a,size=(640,480),**k)).astype(float)
for h in range(0,24):
    f=A(h*60+30,yaw=(h*37)%360,pitch=5); m=f.mean()
    assert 5<m<225 and f.std()>5,(h,m)              # nunca negro, quemado ni liso
assert np.abs(A(1439.9)-A(0)).mean()<1.5            # la medianoche no salta
night=A(1235); assert np.abs(A(1235,phase=0)-A(1235,phase=2*np.pi)).mean()<.8   # autos, pantallas, koi y nubes cierran el ciclo
assert np.abs(night-A(1235,phase=2.)).mean()>.8     # y se mueven
d=np.abs(A(720)-A(720,off=(.064,0,0))).mean((1,2)); assert d[280:].mean()>1.8*d[80:240].mean()   # lo cercano cambia entre los ojos
floor=lambda **k:A(1235,pitch=-40,fov=70,**k)[150:330]
assert np.abs(floor()-floor(screen=(0,1.5,2.4,1.6,0))).mean()>1.5   # la pantalla se refleja en el piso mojado
assert not (np.fromfile(P+'/ciudad_neon','u1').reshape(-1,4)[:,:3]==255).all(1).any()   # sin puntos quemados en la luz horneada
b=np.fromfile(P+'/ciudad.malla','u1'); n=b[:32].view('<u4'); assert n[1]//3<60000 and len(b)==32+32*int(n[0])+4*int(n[1]+n[2])
print('Ciudad: horas, reflejos, animación y profundidad OK;',n[0],'puntos,',(n[1]+n[2])//3,'triángulos')
