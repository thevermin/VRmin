"""Siroco con sus shaders y archivos de verdad (Mesa): compila, se ve a toda hora, la animación cierra y hay profundidad."""
import sys, numpy as np
sys.path.insert(0,'tools/siroco')
from vista import scene
draw=scene('quest-app/app/src/main/assets/panos')
A=lambda *a,**k: np.asarray(draw(*a,size=(640,480),**k)).astype(float)
dusk=A(18.4*60)
for h in range(0,24):
    f=A(h*60+30,yaw=h*37%360); m=f.mean()
    assert 6<m<215 and f.std()>5,(h,m)             # nunca negro, quemado ni liso
assert np.abs(A(1439.9)-A(0)).mean()<1.5            # la medianoche no salta
assert np.abs(A(18.4*60,phase=0)-A(18.4*60,phase=2*np.pi)).mean()<.4   # el viento cierra el ciclo
assert np.abs(dusk-A(18.4*60,phase=2.)).mean()>.15  # y se mueve
d=np.abs(dusk-A(18.4*60,off=(.064,0,0))).mean((1,2))
assert d[-90:].mean()>4*d[150:210].mean()           # lo cercano cambia entre los ojos; lo lejano, casi nada
a,b=A(16*60),A(18.2*60); assert np.abs(a-b)[260:].mean()>8   # las sombras avanzan
print('Siroco: horas, viento, sombras y profundidad OK')
