"""Ciudad: cinco modelos de autos voladores, en 3D. Metros; +z hacia adelante, el centro del auto en el origen.
Cada punto (12 bytes): lugar en milímetros (i16×3), material, normal (i8×4). Materiales: 0 pintura, 1 vidrio, 2 plástico oscuro,
3 faro, 4 luz de atrás, 5 tira de neón, 6 turbina, 7 cartel del techo."""
import numpy as np, struct, sys
from pathlib import Path
V=[];N=[];M=[];F=[]
def mesh(p,f,m,n=None):
    p=np.asarray(p,float); f=np.asarray(f,int); fn=np.cross(p[f[:,1]]-p[f[:,0]],p[f[:,2]]-p[f[:,0]])
    if n is None:
        n=np.zeros_like(p)
        for k in range(3): np.add.at(n,f[:,k],fn)
        c=p.mean(0)
        if (n*(p-c)).sum()<0: n=-n
    n=n/(np.linalg.norm(n,axis=1)[:,None]+1e-9); b=len(V); V.extend(p); N.extend(n); M.extend(np.broadcast_to(m,len(p))); F.extend(f+b)
def flat(q,m):   # un cuadrilátero con su normal, mirando hacia afuera del auto
    q=np.asarray(q,float); n=np.cross(q[1]-q[0],q[3]-q[0]); n=n if n@(q.mean(0))>0 else -n; mesh(q,[[0,1,2],[0,2,3]],m,np.tile(n,(4,1)))
def box(x0,x1,y0,y1,z0,z1,m):
    c=np.array([(x0+x1)/2,(y0+y1)/2,(z0+z1)/2]); L=[[x0,y0,z0],[x1,y1,z1]]
    for a in range(3):
        for s in (0,1):
            u,v=[(1,2),(2,0),(0,1)][a]; q=[]
            for i,j in ((0,0),(1,0),(1,1),(0,1)): p=[0,0,0]; p[a]=L[s][a]; p[u]=L[i][u]; p[v]=L[j][v]; q.append(p)
            n=np.zeros(3); n[a]=2*s-1; mesh(q,[[0,1,2],[0,2,3]],m,np.tile(n,(4,1)))
def loft(rows,m,k=10,e=.6,caps=True,mat=None):   # rows: (z, alto del centro, medio ancho, medio alto)
    t=(np.arange(k)+.5)/k*2*np.pi; c,s=np.cos(t),np.sin(t); sg=lambda a:np.sign(a)*np.abs(a)**e
    p=np.array([[w*x,y+h*q,z] for z,y,w,h in rows for x,q in zip(sg(c),sg(s))]); f=[]
    for r in range(len(rows)-1):
        for i in range(k): a=r*k+i; b=r*k+(i+1)%k; f+=[[a,b,a+k],[b,b+k,a+k]]
    mesh(p,f,m if mat is None else mat(p))
    if caps:
        for r in (0,len(rows)-1): q=p[r*k:(r+1)*k]; n=np.array([0,0,-1. if r==0 else 1.]); mesh(q,[[0,i,i+1] for i in range(1,k-1)],m if mat is None else 2,np.tile(n,(k,1)))
def pod(x,y,z,r,h=.16):   # turbina: el aro y la luz de abajo
    t=np.arange(7)/7*2*np.pi; ring=lambda R,Y:[[x+R*np.cos(a),y+Y,z+R*np.sin(a)] for a in t]
    p=ring(r*.86,h)+ring(r,0); f=[[i,(i+1)%7,i+7] for i in range(7)]+[[(i+1)%7,(i+1)%7+7,i+7] for i in range(7)]; mesh(p,f,2)
    mesh(ring(r*.86,h),[[0,i,i+1] for i in range(1,6)],2,np.tile([0,1.,0],(7,1))); mesh(ring(r*.80,-.004),[[0,i,i+1] for i in range(1,6)],6,np.tile([0,-1.,0],(7,1)))
def lights(z,y,w,h,m,a=.30,b=.80,t=.42):   # en la tapa de adelante (o de atrás) del casco, apenas afuera
    e=.02 if z>0 else -.02
    for x in(-1,1): flat([[x*w*a,y-h*t,z+e],[x*w*b,y-h*t,z+e],[x*w*b,y+h*t,z+e],[x*w*a,y+h*t,z+e]],m)
out=[]
def done(): out.append(len(F)*3)
low=lambda y0,m=0:(lambda p:np.where(p[:,1]<y0,2,m))
# 0: sedán
loft([(-2.35,.02,.62,.22),(-2.2,.04,.88,.33),(-1.3,.04,.96,.38),(.2,.02,.98,.38),(1.4,-.03,.94,.32),(2.15,-.08,.82,.23),(2.45,-.12,.60,.13)],0,mat=low(-.2))
loft([(-1.75,.36,.55,.05),(-1.1,.48,.72,.30),(.1,.50,.74,.33),(1.25,.30,.66,.07)],1,8,.7,False)
for x in(-1,1): flat([[x*.99,-.12,-1.7],[x*.995,-.12,1.2],[x*.995,-.17,1.2],[x*.99,-.17,-1.7]],5); pod(x*.98,-.40,1.35,.34); pod(x*.98,-.40,-1.45,.38)
lights(2.45,-.12,.60,.13,3); lights(-2.35,.02,.62,.22,4,.05,.88,.22); done()
# 1: deportivo, en cuña y con alerón
loft([(-2.3,.02,.86,.24),(-1.6,.03,1.02,.30),(-.4,.0,1.0,.28),(1.0,-.07,.94,.20),(2.0,-.14,.80,.12),(2.6,-.19,.52,.05)],0,mat=low(-.17))
loft([(-1.5,.24,.62,.06),(-.7,.36,.66,.22),(.1,.33,.64,.19),(1.15,.13,.52,.04)],1,8,.75,False)
for x in(-1,1): box(x*.70-.03,x*.70+.03,.26,.52,-2.25,-2.0,2); flat([[x*1.03,-.14,-1.9],[x*1.0,-.16,1.0],[x*1.0,-.20,1.0],[x*1.03,-.18,-1.9]],5); pod(x*.94,-.34,1.2,.28); pod(x*1.0,-.34,-1.5,.42)
box(-.92,.92,.52,.56,-2.42,-1.98,0); lights(2.6,-.19,.52,.05,3,.2,.85,.5); lights(-2.3,.02,.86,.24,4,.02,.90,.14); done()
# 2: furgón de reparto
loft([(-2.9,.42,1.02,.82),(-2.7,.42,1.12,.92),(1.2,.42,1.12,.92),(1.75,.34,1.08,.82),(2.5,.02,1.02,.48),(2.8,-.08,.90,.34)],0,mat=low(-.28))
flat([[-.92,1.12,1.62],[.92,1.12,1.62],[.94,.42,2.36],[-.94,.42,2.36]],1)
for x in(-1,1): flat([[x*1.115,.98,.55],[x*1.10,.92,1.5],[x*1.07,.40,1.85],[x*1.125,.40,.55]],1); flat([[x*1.13,.9,-2.6],[x*1.13,.9,.3],[x*1.13,.82,.3],[x*1.13,.82,-2.6]],5); pod(x*1.12,-.55,1.7,.42); pod(x*1.12,-.55,-1.9,.46)
box(-.7,.7,1.34,1.46,-2.2,-.8,2); lights(2.8,-.08,.90,.34,3,.45,.88,.30); lights(-2.9,.42,1.02,.82,4,.68,.88,.42); done()
# 3: taxi, con cartel
loft([(-2.3,.05,.80,.30),(-2.05,.06,.94,.40),(-.8,.05,1.0,.42),(.7,.04,1.0,.42),(1.8,-.02,.92,.33),(2.3,-.06,.74,.22)],0,mat=low(-.22))
loft([(-1.7,.46,.70,.10),(-1.25,.62,.80,.32),(.35,.62,.80,.33),(1.15,.42,.72,.10)],1,8,.55,False)
box(-.46,.46,.98,1.22,-.62,-.34,7)
for x in(-1,1): flat([[x*1.01,-.02,-1.6],[x*1.01,-.02,1.3],[x*1.01,-.07,1.3],[x*1.01,-.07,-1.6]],5); pod(x*1.0,-.42,1.3,.34); pod(x*1.0,-.42,-1.4,.34)
lights(2.3,-.06,.74,.22,3,.42,.86,.36); lights(-2.3,.05,.80,.30,4,.55,.88,.40); done()
# 4: colectivo largo de dos pisos
loft([(-5.4,.55,1.12,1.25),(-5.1,.55,1.24,1.40),(4.3,.55,1.24,1.40),(5.0,.42,1.18,1.22),(5.6,.10,1.05,.80)],0,mat=low(-.55))
for x in(-1,1):
    for y in(.25,1.22): flat([[x*1.25,y+.50,-4.8],[x*1.25,y+.50,4.0],[x*1.25,y,4.0],[x*1.25,y,-4.8]],7)
    flat([[x*1.255,1.02,-5.0],[x*1.255,1.02,4.2],[x*1.255,.94,4.2],[x*1.255,.94,-5.0]],5)
    for z in(-3.9,0.,3.9): pod(x*1.2,-.95,z,.55,.2)
flat([[-1.0,1.55,4.62],[1.0,1.55,4.62],[1.05,.45,5.32],[-1.05,.45,5.32]],1); lights(5.6,.10,1.05,.80,3,.5,.88,.16); lights(-5.4,.55,1.12,1.25,4,.70,.88,.36); done()
V=np.round(np.array(V)*1000).astype('<i2'); N=np.round(np.array(N)*127).astype('i1'); M=np.array(M).astype('<u2'); F=np.array(F).astype('<u2'); assert len(V)<65536
b=struct.pack('<8I',len(V),len(F)*3,*out,0)
for p,m,n in zip(V,M,N): b+=p.tobytes()+m.tobytes()+n.tobytes()+b'\0'
Path(sys.argv[1],'ciudad_autos').write_bytes(b+F.tobytes()); print(len(V),'puntos; triángulos por modelo',np.diff([0]+out)//3)
