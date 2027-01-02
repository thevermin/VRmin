"""Dibuja la Ciudad con los shaders y los archivos de verdad (Mesa). vista.py CARPETA SALIDA hora[,giro,inclinación,campo]…"""
import numpy as np, moderngl as gl, re, sys
from pathlib import Path
from PIL import Image
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from astc import decode as unpack
from luz import LOOK, Light, uniforms, desk
cpp=Path(__file__).resolve().parents[2]/'quest-app/app/src/main/cpp'
G=dict(re.findall(r'(\w+) = R"\((.*?)\)";',(cpp/'ciudad_glsl.h').read_text()+(cpp/'cueva_glsl.h').read_text(),re.S)); V='#version 300 es\n'; G['CIUDAD_COMMON']=LOOK+G['CIUDAD_COMMON']
UNITS=dict(sunMap=0,neonMap=1,signMap=2,grainMap=3,envMap=4,mirror0=5,mirror1=6,materiaMap=7)
FACES=[((0,0,-1),(0,-1,0),(1,0,0)),((0,0,1),(0,-1,0),(-1,0,0)),((1,0,0),(0,0,1),(0,1,0)),((1,0,0),(0,0,-1),(0,-1,0)),((1,0,0),(0,-1,0),(0,0,1)),((-1,0,0),(0,-1,0),(0,0,-1))]
def rnd(x):
    x=(x*374761393+668265263)&0xffffffff; x=((x^(x>>13))*1274126177)&0xffffffff; x^=x>>15; x=(x*2246822519)&0xffffffff; return ((x^(x>>16))&0xffffff)/16777216
def traffic(t,eye):   # como en ciudad.h
    near=[[] for _ in range(5)]; flat=[]; S=lambda a:np.sin(a*2*np.pi)
    for i in range(360):
        lane=i%12; n=i//12/30; h,tone,kind=rnd(i*4),rnd(i*4+1),rnd(i*4+2); d=-1 if lane%2 else 1
        if h>.86: continue
        m=0 if kind<.34 else 1 if kind<.58 else 2 if kind<.74 else 3 if kind<.92 else 4
        if lane<8:
            l=lane//2; m=1 if l==2 and m==4 else m; p=[d*(6,11,7,14)[l]+(tone-.5)*3,(-92,-46,19,58)[l]+(h-.5)*7+3*np.sin(t*2*np.pi*3+h*20),((n+h*.022+d*t*(2 if l<2 else 1))%1)*2600-120,0 if d>0 else 1]
        else: l=(lane-8)//2; p=[((n+h*.02+d*t*2)%1)*1900-950,(44 if l else -22)+(h-.5)*4+2*np.sin(t*2*np.pi*2+h*20),(307 if l else 111)+d*4,2 if d>0 else 3]
        c=[*p,tone,h/.86,0,2 if m==3 else 0]
        if np.linalg.norm(np.subtract(p[:3],eye))>260: flat.append(c)
        else: near[m].append(c); flat+=[[*c[:6],k,1 if m==4 else 0] for k in (1,2)]
    return near,flat
def scene(folder):
    d=Path(folder); R=lambda n:(d/n).read_bytes(); ctx=gl.create_standalone_context(backend='egl'); spare=ctx.simple_framebuffer((1,1)); spare.use(); sun=Light(ctx,G['CIUDAD_LIGHT'])
    frag=V+'precision highp float;\n'+'precision highp sampler2DArray;\n'+uniforms(G['CIUDAD_LIGHT'])+G['CIUDAD_TUBES']+G['CIUDAD_COMMON']
    half=V+'precision mediump float;\nprecision mediump sampler2DArray;\n'+uniforms(G['CIUDAD_LIGHT'],'mediump')+G['CIUDAD_TUBES']+G['CIUDAD_COMMON']   # (Mesa también calcula lo «mediump» con 16 bits, como el visor)
    P=lambda vs,fs,extra='':ctx.program(vertex_shader=V+(G['CIUDAD_TUBES'] if vs=='CIUDAD_TUBE_VS' else '')+G[vs],fragment_shader=((half if fs in ('CIUDAD_FS','CIUDAD_AUTO_FS') else frag)+G['SCREEN_ECHO']+G[fs]).replace(V,V+extra,1))
    sky,city,here,rail,car,koi,tube,autos=P('CIUDAD_SKY_VS','CIUDAD_SKY_FS'),P('CIUDAD_VS','CIUDAD_FS'),P('CIUDAD_VS','CIUDAD_FS','#define NEAR_PASS\n'),P('CIUDAD_VS','CIUDAD_FS','#define RAIL_PASS\n'),P('CIUDAD_CAR_VS','CIUDAD_CAR_FS'),P('CIUDAD_KOI_VS','CIUDAD_KOI_FS'),P('CIUDAD_TUBE_VS','CIUDAD_TUBE_FS'),P('CIUDAD_AUTO_VS','CIUDAD_AUTO_FS')
    b=R('ciudad.malla'); n=np.frombuffer(b,'<u4',4); H=int(n[3]); at=32+32*int(n[0]); near=int(np.frombuffer(b,'<u4',5)[4])
    q=np.frombuffer(b[32:at],[('p','<f4',3),('u','<f4',2),('l','<u2',2),('k','u1',4),('c','u1',4)])
    vb=ctx.buffer(np.hstack([q['p'],q['u'],q['l']/65535,q['k']/255,q['c']/255]).astype('f4').tobytes()); ib=ctx.buffer(b[at:])
    names=('at','uv','lm','what','tint')
    def arrays(p): use=[x for x in names if x in p]; return ctx.vertex_array(p,[(vb,' '.join(f'{k}f' if x in p else f'{k}x4' for x,k in zip(names,(3,2,2,4,4))),*use)],ib,index_element_size=4)
    ab=R('ciudad_autos'); ah=np.frombuffer(ab,'<u4',8); aq=np.frombuffer(ab[32:32+12*int(ah[0])],[('p','<i2',3),('m','<u2'),('n','i1',4)]); av=ctx.buffer(np.hstack([aq['p']/32767,aq['m'][:,None],aq['n'][:,:3]/127]).astype('f4').tobytes()); ai=ctx.buffer(ab[32+12*int(ah[0]):]); cars=ctx.buffer(reserve=360*3*32)
    vm=ctx.vertex_array(autos,[(av,'3f 1f 3f','at','what','face'),(cars,'4f 4f /i','place','look')],ai,index_element_size=2); vq=ctx.vertex_array(car,[(cars,'4f 4f /i','place','look')])
    va,vh,vr,vs,vc,vk,vt=arrays(city),arrays(here),arrays(rail),ctx.vertex_array(sky,[]),None,ctx.vertex_array(koi,[]),ctx.vertex_array(tube,[])
    l=np.frombuffer(R('ciudad_sol'),'<u4'); l=np.stack([(l>>s&1023) for s in (0,10,20)],-1).astype('f4')/1023
    def tex(t,mip=False,wrap=False):
        t.repeat_x=t.repeat_y=wrap
        if mip: t.build_mipmaps(); t.anisotropy=4
        return t
    T=[tex(ctx.texture((4096,H),3,l.astype('f2').tobytes(),dtype='f2')),tex(ctx.texture((4096,H),4,R('ciudad_neon'))),tex(ctx.texture((1024,1024),2,R('ciudad_carteles')),True,True),tex(ctx.texture((1024,1024),4,R('siroco_arena')),True,True)]
    env=ctx.texture_cube((384,384),4); env.filter=(gl.LINEAR_MIPMAP_LINEAR,gl.LINEAR); T+=[env,ctx.texture((320,208),4,desk()),ctx.texture((1,1),4,bytes(4))]
    mat=ctx.texture_array((1024,1024,5),4,unpack(R('ciudad_materia'),5)); mat.build_mipmaps(); mat.anisotropy=4; T+=[mat]
    done=[None]
    def put(q,**k):
        for a,b in k.items():
            if a in q: q[a].write(np.array(b[:q[a].array_length],'<f4').tobytes()) if isinstance(b,list) else setattr(q[a],'value',b)
    def render(vp,basis,tan,eye,common,movers=True):
        for q in (sky,city,here,rail,car,koi,tube,autos): put(q,**common,vp=tuple(vp.T.ravel()),base=(0,0,0),front=(0,-1.),eye=tuple(eye),basis=basis,tangents=tan)
        ctx.enable(gl.DEPTH_TEST); ctx.disable(gl.CULL_FACE); ctx.disable(gl.BLEND); ctx.depth_func='<'; vh.render(vertices=near); va.render(vertices=int(n[1])-near,first=near); near_,flat=traffic(common['phase']/(2*np.pi),(0,1.6,0))
        for k,c in enumerate(near_):
            if c: cars.write(np.array(c,'f4').tobytes()); a=int(ah[2+k-1]) if k else 0; vm.render(vertices=int(ah[2+k])-a,first=a,instances=len(c))
        ctx.depth_func='<='; vs.render(vertices=3)
        ctx.enable(gl.BLEND); ctx.depth_mask=False; ctx.blend_func=(gl.ONE,gl.SRC_ALPHA); vk.render(vertices=(40*14+6*60)*6); cars.write(np.array(flat,'f4').tobytes()); vq.render(mode=gl.TRIANGLE_STRIP,vertices=4,instances=len(flat)); vr.render(vertices=int(n[2]),first=int(n[1])); ctx.blend_func=(gl.ONE,gl.ONE); movers and vt.render(mode=gl.TRIANGLE_STRIP,vertices=4,instances=6); ctx.depth_mask=True; ctx.disable(gl.BLEND)
    def draw(minute,yaw=0,pitch=0,fov=95,size=(1440,1080),phase=.7,off=(0,0,0),screen=None):
        spare.use(); s=screen or (0,0,0,1,0); a=np.radians(s[4]); common=dict(centers=[(*s[:3],1. if screen else 0.),(0,0,0,0)],sizes=[(s[3],s[3]*.65),(1,1)],echoRight=[(np.cos(a),0,-np.sin(a)),(1,0,0)],echoUp=[(0,1,0),(0,1,0)],**sun(minute),phase=phase,linearOutput=False,envPass=False,aperture=(0,0,0,-2.),spill=(0,0,0),**UNITS)
        for i,t in enumerate(T): t.use(i)
        flip=np.diag([1,1,-1,1.]); N,Z=.05,4000.; A=-(Z+N)/(Z-N); B=-2*Z*N/(Z-N)
        if done[0]!=(minute,phase):
            black=ctx.texture_cube((1,1),4,bytes(24)); black.use(4); c=np.array([0,1.2,1.]); zero=dict(common,envPass=True,centers=[(0,0,0,0)]*2)
            fb=ctx.framebuffer([ctx.texture((384,384),4)],ctx.depth_renderbuffer((384,384)))
            for i,(s_,t_,m) in enumerate(FACES):
                s_,t_,m=map(np.array,(s_,t_,m)); M=np.zeros((4,4)); M[0,:3]=s_; M[1,:3]=t_; M[2,:3]=-A*m; M[3,:3]=m; M[0,3]=-s_@c; M[1,3]=-t_@c; M[2,3]=A*(m@c)+B; M[3,3]=-m@c
                fb.use(); fb.clear(depth=1.); render(M@flip,tuple(np.stack([s_,t_,-m]).ravel().astype(float)),(-1.,1.,-1.,1.),c,zero,False); env.write(i,fb.read(components=4))
            env.build_mipmaps(); env.filter=(gl.LINEAR_MIPMAP_LINEAR,gl.LINEAR); env.use(4); done[0]=(minute,phase)
        S=2 if size[0]<1500 else 1; w,h=size[0]*S,size[1]*S; fb=ctx.framebuffer([ctx.texture((w,h),4)],ctx.depth_renderbuffer((w,h))); fb.use(); fb.clear(depth=1.)
        y,p=np.radians(yaw),np.radians(pitch); tx=np.tan(np.radians(fov/2)); ty=tx*size[1]/size[0]
        f=np.array([np.sin(y)*np.cos(p),np.sin(p),np.cos(y)*np.cos(p)]); r=np.array([np.cos(y),0,-np.sin(y)]); u=np.cross(f,r); eye=np.array([off[0],1.6+off[1],off[2]])
        view=np.eye(4); view[0,:3]=r; view[1,:3]=u; view[2,:3]=-f; view[:3,3]=-view[:3,:3]@eye; pr=np.array([[1/tx,0,0,0],[0,1/ty,0,0],[0,0,A,B],[0,0,-1,0]])
        render(pr@view@flip@flip if 0 else pr@view@flip,tuple(np.stack([r,u,-f]).ravel()),(-tx,tx,-ty,ty),eye,common)
        im=Image.frombytes('RGBA',(w,h),fb.color_attachments[0].read()).convert('RGB').transpose(1); fb.color_attachments[0].release(); fb.release()
        return im.resize(size,Image.Resampling.BOX) if S>1 else im
    return draw
if __name__=='__main__':
    draw=scene(sys.argv[1])
    for a in sys.argv[3:]:
        n=[float(x) for x in a.split(',')]; draw(n[0]*60,*n[1:4]).save(f'{sys.argv[2]}_{a.replace(",","_")}.jpg',quality=92)
