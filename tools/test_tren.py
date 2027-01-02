"""El Tren con sus shaders y archivos de verdad (Mesa): compila, se ve hacia todos lados, el paisaje pasa y cierra la vuelta sin saltos, hay profundidad, frena, llueve a la tarde y las lámparas andan."""
import sys, numpy as np
sys.path.insert(0,'tools/tren')
from vista import scene
P='quest-app/app/src/main/assets/panos'; draw=scene(P)
A=lambda *a,**k: np.asarray(draw(*a,size=(640,480),**k)).astype(float)
for yaw in range(0,360,45):
    f=A(yaw,(yaw*7)%60-25,turn=yaw/360); m=f.mean(); assert 5<m<215 and f.std()>8,(yaw,m)   # nunca negro, quemado ni liso
# El recorrido: 12 minutos y vuelve a empezar igual. Un cuadro (1/90 s) lo mueve; parado, no
assert np.abs(A(0,2,70)-A(0,2,70,turn=1)).mean()<.8
lap=720*90; near=np.abs(A(0,-12,40,.2)-A(0,-12,40,.2+1/lap)).mean(); assert near>.3,near
stop=np.abs(A(0,2,70,.2,fast=0.,rain=0.)-A(0,2,70,.2,fast=0.,rain=.002)).mean(); assert stop<.5,stop   # (las nubes siguen)
# Lo cercano pasa más rápido que lo lejano: cuánto hay que correr la imagen para que coincida, a dos alturas
def shift(rows,dt):
    a,b=(A(0,3,40,.13+d,at=13,ss=2).mean(2)[rows][:,150:490] for d in (0,dt)); a=a-a.mean(1,keepdims=True); b=b-b.mean(1,keepdims=True)
    return min(range(0,60),key=lambda s: np.abs(a[:,s:]-b[:,:b.shape[1]-s]).mean())
dt=6/lap; far,trees=shift(slice(150,210),dt),shift(slice(330,400),dt); assert trees>far,(far,trees)
lamps=A(-90,25,at=23)[100:300,200:440,0].mean()/A(-90,25,at=23,lamps=0)[100:300,200:440,0].mean(); assert lamps>1.5,lamps   # las lámparas, en el techo
assert min(A(90,-10,lamps=0,at=h).mean() for h in (1,6,12,17,22))>3   # y apagadas, a ninguna hora queda todo negro
falls=[h/4 for h in range(96) if draw.now(h/4)['now'][0]>0]; assert falls[0]==.75 and 1.5 in falls and 15 in falls and all(.75<=h<=2.75 or 14<=h<=16.75 for h in falls),falls   # llueve a media tarde y después de la medianoche, y nada más
out=lambda lamps: A(0,8,50,at=23,lamps=lamps)[120:260,200:440].mean(); assert abs(out(1)-out(0))<4,(out(1),out(0))   # de noche, apagar las lámparas no aclara lo de afuera
assert A(0,2,70,at=23,lamps=0).mean()<40 and A(0,2,70,at=1.5,lamps=0).mean()<30
import re
seats=re.findall(r'\{(-?[\d.]+)f?,(-?[\d.]+)f?,(-?\d+),\.\d+f\}',open('quest-app/app/src/main/cpp/limites.h').read().split('TRAIN_SEATS[]=')[1].split('\n')[0]); assert len(seats)==17,seats
for x,z,yaw in seats: f=A(float(yaw),0,at=13,off=(float(x),0,float(z))); assert 40<f.mean()<200 and f.std()>20,(x,z,f.mean())   # desde cada asiento se ve el coche y el valle
up=A(90,45,70,at=13,off=(1.325,0,1.36)); assert (up.max(2)<75).mean()<.12   # y el techo de vidrio de arriba tuyo, entero
java=open('quest-app/app/src/main/java/org/questvrbridge/client/HomeUi.java').read(); assert 'env==Panos.TRAIN ? minute>=14*60 && minute<16*60+48 || minute>=42 && minute<2*60+48' in java
b=np.fromfile(P+'/tren.malla','u1'); n=b[:32].view('<u4'); assert n[2]==n[1]<3*75000 and len(b)==32+36*int(n[0])+4*int(n[1])
pos=np.frombuffer(b[32:32+36*n[0]].tobytes(),[('p','<f4',3),('r','V24')])['p']; assert np.isfinite(pos).all()
seat=np.hypot(pos[:,0],pos[:,2]); assert not ((seat<.75)&(pos[:,1]>.05)&(pos[:,1]<2.2)).any()   # nada encima de vos
print('Tren: vistas, recorrido, profundidad, lluvia y lámparas OK;',n[0],'puntos,',n[1]//3,'triángulos')
