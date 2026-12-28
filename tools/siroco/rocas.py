"""Siroco: la repisa donde estás, las rocas cercanas y el farol. Escribe rocas.bin para terreno.c, que les hornea la luz."""
import numpy as np, sys
from pathlib import Path
rng=np.random.default_rng(31)
def ico(n):
    t=(1+5**.5)/2; v=np.array([[-1,t,0],[1,t,0],[-1,-t,0],[1,-t,0],[0,-1,t],[0,1,t],[0,-1,-t],[0,1,-t],[t,0,-1],[t,0,1],[-t,0,-1],[-t,0,1]],float)
    f=np.array([[0,11,5],[0,5,1],[0,1,7],[0,7,10],[0,10,11],[1,5,9],[5,11,4],[11,10,2],[10,7,6],[7,1,8],[3,9,4],[3,4,2],[3,2,6],[3,6,8],[3,8,9],[4,9,5],[2,4,11],[6,2,10],[8,6,7],[9,8,1]])
    v/=np.linalg.norm(v,axis=1)[:,None]
    for _ in range(n):
        e=np.sort(np.concatenate([f[:,[0,1]],f[:,[1,2]],f[:,[2,0]]]),1); u,ix=np.unique(e,axis=0,return_inverse=True); ix=ix.ravel()
        m=v[u].sum(1); m/=np.linalg.norm(m,axis=1)[:,None]; k=len(f); a,b,c=[len(v)+ix[i*k:(i+1)*k] for i in range(3)]
        f=np.concatenate([np.stack(x,1) for x in ([f[:,0],a,c],[a,f[:,1],b],[c,b,f[:,2]],[a,b,c])]); v=np.concatenate([v,m])
    return v,f
P=rng.normal(size=(64,3))
def rough(p,scale,octaves,seed):   # suma de senos cruzados: barata y sin costuras
    s=0; a=1
    for o in range(octaves):
        for k in range(5):
            w=P[(seed*7+o*5+k)%64]; s=s+a*np.sin(p@w*scale*2**o+k*1.7+seed); 
        a*=.5
    return s/5
def rock(center,size,level,seed,flat=False,turn=0):
    d,f=ico(level); n=[];h=[]
    if flat:   # losa: tapa plana, costados facetados
        k=17; ang=np.sort(np.arange(k)/k*2*np.pi+rng.uniform(-.22,.22,k))
        for a in ang: n.append([np.cos(a),rng.uniform(-.10,.16),np.sin(a)]); h.append(rng.uniform(.90,1.03))
        n+=[[0,1,0],[0,-1,0]]; h+=[1.,1.]
    else:
        for _ in range(15): q=rng.normal(size=3); q[1]*=.75; n.append(q); h.append(rng.uniform(.70,1.05))
        n+=[[rng.uniform(-.2,.2),1,rng.uniform(-.2,.2)],[0,-1,0]]; h+=[.80,.9]
    n=np.array(n,float); n/=np.linalg.norm(n,axis=1)[:,None]; h=np.array(h); s=np.array(size)
    # la losa se arma en su escala real (rayos en el espacio del elipsoide)
    c=np.maximum(d@n.T,1e-3)/h; e=26. if not flat else 22.
    r=1/((c**e).sum(1)**(1/e)); p=d*r[:,None]*s
    c_,s_=np.cos(turn),np.sin(turn); R=np.array([[c_,0,s_],[0,1,0],[-s_,0,c_]])
    p=p@R.T
    out=p/np.linalg.norm(p,axis=1)[:,None]
    side=1-np.clip((np.abs(out[:,1])-.5)*3,0,1) if not flat else np.clip(1.04-np.abs(p[:,1])/s[1],0,1)**.5
    m=min(size[0],size[2])
    bed=np.sin(p[:,1]*2*np.pi/(.17 if not flat else .13)+rough(p,1.1,2,seed)*1.6)   # estratos
    push=(.035*m**.5*bed*side+.075*m*rough(p,1.7/m,4,seed)*(1 if not flat else side*.6)+(.012*rough(p,5.,3,seed+3) if flat else .02*m*rough(p,8/m,2,seed+3)))
    flatdir=out*[1,.25 if flat else .8,1]; p=p+flatdir*push[:,None]
    if flat: p[:,1]=np.where(p[:,1]>s[1]*.80,s[1]*.985+.010*rough(p,2.6,3,seed),p[:,1])
    tone=np.clip(.5+.23*bed*side+.18*rough(p,3/m,3,seed+9),0,1)
    return p+center,f,tone,np.zeros(len(p))
def lathe(prof,seg,center,mat):
    prof=np.array(prof); a=np.arange(seg)/seg*2*np.pi; v=[];f=[]
    for i in range(len(prof)-1):   # cada tramo con sus vértices: aristas marcadas
        b=len(v)*0+sum(map(len,v)); q=np.concatenate([np.stack([prof[j,0]*np.cos(a),np.full(seg,prof[j,1]),prof[j,0]*np.sin(a)],1) for j in (i,i+1)])
        v.append(q); k=np.arange(seg); n=(k+1)%seg; f+= [np.stack([b+k,b+seg+k,b+n],1),np.stack([b+n,b+seg+k,b+seg+n],1)]
    v=np.concatenate(v); return v+center,np.concatenate(f),np.full(len(v),.5),np.full(len(v),float(mat))
parts=[]
# la repisa: tres losas escalonadas, con el piso en 0
parts.append(rock([0.05,-.21,.35],[2.45,.21,2.65],5,3,True,.4))
parts.append(rock([.45,-.58,1.35],[2.9,.24,2.9],4,5,True,1.3))
parts.append(rock([-.7,-.98,1.9],[3.2,.27,3.2],4,8,True,2.2))
B=[(-4.3,4.9,1.15,.95,.9,4),(-5.7,3.7,.75,.62,.7,3),(5.1,2.6,.95,.66,.75,4),(4.4,3.7,.42,.30,.38,3),(-7.4,8.2,1.9,1.55,1.5,4),(-3.5,6.9,.45,.33,.4,3),(6.9,-3.4,1.5,1.2,1.2,3),
   (-6.4,-4.4,1.3,1.0,1.1,3),(1.6,-6.6,1.1,.7,.9,3),(8.6,7.3,1.0,.6,.85,3),(3.2,-3.1,.35,.24,.3,3),(-2.9,-2.2,.28,.18,.25,3),(-9.4,12.6,2.3,1.5,2.,4),(2.95,3.35,.26,.17,.22,2),(-3.0,3.9,.22,.14,.2,2),(3.6,1.4,.18,.11,.16,2)]
sizes=[(b[2],b[3],b[4]) for b in B]
for i,b in enumerate(B): parts.append(rock([b[0],None,b[1]],[b[2],b[3],b[4]],b[5],11+i*3,False,i*1.3) if 0 else (*rock([b[0],0,b[1]],[b[2],b[3],b[4]],b[5],11+i*3,False,i*1.3),(b[0],b[1],b[3])))
# farol de bronce, sobre la losa
L=np.array([-1.18,.0,1.72])
parts.append(lathe([[0,0],[.092,0],[.096,.012],[.078,.030],[.070,.036]],24,L,1))
parts.append(lathe([[.058,.036],[.066,.085],[.066,.165],[.056,.205]],12,L,2))
parts.append(lathe([[.074,.205],[.080,.214],[.050,.250],[.026,.268],[.026,.285],[0,.292]],24,L,1))
for k in range(6):
    a=k*np.pi/3; parts.append(lathe([[.0035,.034],[.0035,.208]],5,L+[.071*np.cos(a),0,.071*np.sin(a)],1))
a=np.linspace(0,np.pi,19); ring=[]
for q0,q1 in zip(a[:-1],a[1:]):
    p0,p1=[np.array([.074*np.cos(q),.215+.115*np.sin(q),0]) for q in (q0,q1)]; ax=np.cross(p1-p0,[0,0,1]); ax/=np.linalg.norm(ax)
    c=[(np.cos(t)*ax+np.sin(t)*np.array([0,0,1]))*.0035 for t in np.arange(5)*2*np.pi/5]; v=np.array([p0+x for x in c]+[p1+x for x in c])
    f=[[k,(k+1)%5,k+5] for k in range(5)]+[[(k+1)%5,(k+1)%5+5,k+5] for k in range(5)]; parts.append((v+L,np.array(f),np.full(10,.5),np.full(10,1.)))
V=[];F=[];n=0
for q in parts:
    p,f,t,m=q[:4]; cx,cz,ry=(q[4] if len(q)>4 else (0,0,0))
    a=p[f[:,1]]-p[f[:,0]];b=p[f[:,2]]-p[f[:,0]];fn=np.cross(a,b); N=np.zeros_like(p)
    for k in range(3): np.add.at(N,f[:,k],fn)
    N/=np.linalg.norm(N,axis=1)[:,None]+1e-12
    c=p.mean(0) 
    if (N*(p-c)).sum(1).mean()<0: N=-N
    V.append(np.column_stack([p,N,t,m,np.full(len(p),cx),np.full(len(p),cz),np.full(len(p),ry)])); F.append(f+n); n+=len(p)
V=np.concatenate(V).astype('<f4'); F=np.concatenate(F).astype('<u4')
print('rocas:',len(V),'vértices',len(F),'triángulos'); assert len(V)<65536
Path(sys.argv[1],'rocas.bin').write_bytes(np.array([len(V),len(F)],'<u4').tobytes()+V.tobytes()+F.tobytes())
