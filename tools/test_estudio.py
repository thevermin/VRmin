"""El Estudio con sus shaders y archivos de verdad (Mesa): compila, se ve hacia todos lados, llueve sin saltos, las lámparas andan y hay profundidad."""
import sys, numpy as np
sys.path.insert(0,'tools/estudio')
from vista import scene
P='quest-app/app/src/main/assets/panos'; draw=scene(P)
A=lambda *a,**k: np.asarray(draw(*a,size=(640,480),**k)).astype(float)
for yaw in range(0,360,45):
    f=A(yaw,(yaw*7)%60-25); m=f.mean(); assert 5<m<200 and f.std()>8,(yaw,m)   # nunca negro, quemado ni liso
front=A(0,5,80); assert np.abs(front-A(0,5,80,turn=1)).mean()<.6 and np.abs(front-A(0,5,80,turn=.004)).mean()>.6   # la vuelta cierra, y llueve
lamps=A(130,-20).mean()/A(130,-20,lamps=0).mean(); assert lamps>1.35,lamps   # las lámparas
assert min(A(130,-20,lamps=0,at=h).mean() for h in (1,6,12,17,22))>4   # y apagadas, a ninguna hora queda todo negro
# Llueve al mediodía y a la noche, y nada más. Seco, los vidrios quedan limpios
falls=[h/4 for h in range(96) if draw.now(h/4)['now'][0]>0]; gaps=[b-a for a,b in zip(falls,falls[1:]) if b-a>.3]; assert len(gaps)==1 and falls[0]>9 and falls[-1]<24 and 20 in falls and 23 in falls and 12 in falls,falls
sharp=lambda h: np.abs(np.diff(A(0,22,40,.3,at=h)[:200].mean(2),axis=1)).mean(); assert sharp(20)>1.5*sharp(19),(sharp(20),sharp(19))
java=open('quest-app/app/src/main/java/org/questvrbridge/client/HomeUi.java').read(); assert 'minute>=9*60+36 && minute<13*60+12 || minute>=19*60+15 && minute<23*60+36' in java   # (lo que dice el centro de control)
assert A(0,10,60,at=13.9).mean()>2.5*A(0,10,60,at=2).mean()   # de día y de noche
sun=A(180,-8,at=18.3)[...,0]; assert np.percentile(sun,97)>215 and np.percentile(A(180,-8,at=12)[...,0],90)<200   # el sol entra por el ventanal; nublado, no
fire=[A(158,-22,30,t) for t in (.1,.1005)]; assert np.abs(fire[0]-fire[1]).max()>40   # el fuego se mueve
b=np.fromfile(P+'/estudio.malla','u1'); n=b[:32].view('<u4'); assert n[2]==n[1]<3*70000 and len(b)==32+36*int(n[0])+4*int(n[1])
pos=np.frombuffer(b[32:32+36*n[0]].tobytes(),[('p','<f4',3),('r','V24')])['p']; assert np.isfinite(pos).all()
assert not ((np.hypot(pos[:,0],pos[:,2])<.75)&(pos[:,1]>.05)&(pos[:,1]<2.2)).any()   # nada encima de vos
print('Estudio: vistas, lluvia, lámparas, fuego y profundidad OK;',n[0],'puntos,',n[1]//3,'triángulos')
