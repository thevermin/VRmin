"""Dibuja el Tren con los shaders y los archivos de verdad (Mesa). vista.py CARPETA SALIDA giro,inclinación,campo[,vuelta,lámparas,hora]…"""
import numpy as np, moderngl as gl, re, sys
from pathlib import Path
from PIL import Image
import astc_encoder as A
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from astc import decode, context, SW
from luz import LOOK, Light, uniforms
cpp=Path(__file__).resolve().parents[2]/'quest-app/app/src/main/cpp'
G=dict(re.findall(r'(\w+) = R"\((.*?)\)";',(cpp/'tren_glsl.h').read_text(),re.S)); V='#version 300 es\n'; G['TREN_COMMON']=LOOK+G['TREN_COMMON']
UNITS=dict(skyLight=0,lampLight=1,wayMap=2,nearMap=3,treeMap=4,farMap=5,envMap=6,materiaMap=7,backMap=8,dropMap=9,sunMap=10,groundMap=11)
FACES=[((0,0,-1),(0,-1,0),(1,0,0)),((0,0,1),(0,-1,0),(-1,0,0)),((1,0,0),(0,0,1),(0,1,0)),((1,0,0),(0,0,-1),(0,-1,0)),((1,0,0),(0,-1,0),(0,0,1)),((-1,0,0),(0,-1,0),(0,0,-1))]
def unpack(b,w,h):
    im=A.ASTCImage(A.ASTCType.U8,w,h,1); r=context().decompress(b[:w*h],im,SW); return bytes(getattr(r,'data',None) or im.data)
def scene(folder):
    d=Path(folder); R=lambda n:(d/n).read_bytes(); ctx=gl.create_standalone_context(backend='egl')
    spare=ctx.simple_framebuffer((1,1)); spare.use(); light=Light(ctx,G['TREN_LIGHT'])
    P=lambda vs,fs,common='TREN_COMMON':ctx.program(vertex_shader=V+uniforms(G['TREN_LIGHT'])+G['TREN_SUN']+G[vs],fragment_shader=V+'precision mediump float;\nprecision mediump sampler2DArray;\nprecision mediump sampler2DShadow;\n'+uniforms(G['TREN_LIGHT'])+(G[common] if common else LOOK+'out vec4 color;')+G[fs])
    dress,cast=P('TREN_STRIP_VS','TREN_STRIP_FS',None),P('TREN_SUN_VS','TREN_SUN_FS',None)
    sky,room=P('TREN_SKY_VS','TREN_SKY_FS'),P('TREN_VS','TREN_FS')
    b=R('tren.malla'); nv,ni,_=(int(x) for x in np.frombuffer(b[:12],'<u4')); ib=ctx.buffer(b[32+36*nv:])
    q=np.frombuffer(b[32:32+36*nv],[('p','<f4',3),('u','<f4',2),('l','<u2',2),('n','i1',4),('t','i1',4),('c','u1',4)]); vb=ctx.buffer(np.hstack([q['p'],q['u'],q['l']/65535,np.maximum(q['n']/127,-1),np.maximum(q['t']/127,-1),q['c']/255]).astype('f4').tobytes())
    names=('at','uv','lm','face','along','tint'); vr=ctx.vertex_array(room,[(vb,'3f 2f 2f 4f 4f 4f',*names)],ib,index_element_size=4); vs=ctx.vertex_array(sky,[]); vd=ctx.vertex_array(dress,[]); vc=ctx.vertex_array(cast,[(vb,'3f 64x','at')],ib,index_element_size=4)
    def tex(n,w,h,mip=True,wrap=(True,False)):
        t=ctx.texture((w,h),4,unpack(R(n),w,h)); t.repeat_x,t.repeat_y=wrap
        if mip: t.build_mipmaps()
        return t
    flat=lambda n: tex(n,2048,2048,False,(False,False)); env=ctx.texture_cube((256,256),4); mat=ctx.texture_array((1024,1024,7),4,decode(R('tren_materia'),7)); mat.build_mipmaps(); mat.anisotropy=4
    T=[flat('tren_cielo'),flat('tren_lamparas'),flat('tren_rumbo'),None,None,None,env,mat,None,tex('tren_gotas',1024,1024,True,(True,True)),None,tex('tren_suelo',1024,1024,True,(True,True))]
    raw=[tex('tren_'+k,4096,1024,False) for k in ('cerca','arboles','lejos','fondo')]; shine=tex('tren_luces',2048,512,False); lit=[ctx.texture((4096,1024),4) for _ in raw]
    for t in lit: t.repeat_x=True; t.repeat_y=False
    T[3],T[4],T[5],T[8]=lit
    dark=ctx.depth_texture((1024,1024)); dark.compare_func='<='; dark.filter=(gl.LINEAR,gl.LINEAR); dark.repeat_x=dark.repeat_y=False; shade=ctx.framebuffer([],dark)
    done=[None,None]
    def hour(L,fast):   # lo que hace updateTren cuando cambia la hora o la marcha
        ctx.disable(gl.DEPTH_TEST); ctx.disable(gl.BLEND); ctx.disable(gl.CULL_FACE)
        for i,t in enumerate(raw):
            fb=ctx.framebuffer([lit[i]]); fb.use(); t.use(0); shine.use(1); put(dress,layer_=i,plateMap=0,shineMap=1,fast=fast,**L); vd.render(vertices=3); lit[i].build_mipmaps(); lit[i].filter=(gl.LINEAR_MIPMAP_LINEAR,gl.LINEAR); fb.release()
        shade.use(); shade.clear(depth=1.); ctx.enable(gl.DEPTH_TEST); ctx.depth_func='<'; put(cast,**L); vc.render()
    def put(q,**k):
        for a,b in k.items():
            if a in q: q[a].value=b
    def render(vp,basis,tan,eye,common):
        for q in (sky,room): put(q,**common,vp=tuple(vp.T.ravel()),base=(0,0,0),front=(0,-1.),eye=tuple(eye),basis=basis,tangents=tan)
        ctx.enable(gl.DEPTH_TEST); ctx.disable(gl.CULL_FACE); ctx.disable(gl.BLEND); ctx.depth_func='<'; vr.render(); ctx.depth_func='<='; vs.render(vertices=3)
    def draw(yaw=0,pitch=0,fov=95,turn=0,lamps=1,at=None,size=(1440,1080),off=(0,0,0),ss=None,srgb=False,fast=1.,rain=None):
        at=18.6 if at is None else at; spare.use(); L=light(at*60); rain=turn if rain is None else rain   # (rain: el tiempo de las gotas; turn, el recorrido)
        if done[1]!=(at,fast): hour(L,fast); done[:]=None,(at,fast)
        common=dict(phase=rain*2*np.pi,trip=turn*2*np.pi,fast=fast,cabin=lamps,linearOutput=srgb,envPass=False,aperture=(0,0,0,-2.),spill=(0,0,0),fall=1.,**L,**UNITS)
        for i,t in enumerate(T):
            if t: t.use(i)
        dark.use(10)
        flip=np.diag([1,1,-1,1.]); N,Z=.05,400.; A=-(Z+N)/(Z-N); B=-2*Z*N/(Z-N)
        if done[0]!=lamps:
            black=ctx.texture_cube((1,1),4,bytes(24)); black.use(6); c=np.array([0,1.35,.1]); fb=ctx.framebuffer([ctx.texture((256,256),4)],ctx.depth_renderbuffer((256,256)))
            for i,(s_,t_,m) in enumerate(FACES):
                s_,t_,m=map(np.array,(s_,t_,m)); M=np.zeros((4,4)); M[0,:3]=s_; M[1,:3]=t_; M[2,:3]=-A*m; M[3,:3]=m; M[0,3]=-s_@c; M[1,3]=-t_@c; M[2,3]=A*(m@c)+B; M[3,3]=-m@c
                fb.use(); fb.clear(depth=1.); render(M@flip,tuple(np.stack([s_,t_,-m]).ravel().astype(float)),(-1.,1.,-1.,1.),c,dict(common,envPass=True)); env.write(i,fb.read(components=4))
            env.build_mipmaps(); env.filter=(gl.LINEAR_MIPMAP_LINEAR,gl.LINEAR); env.use(6); done[0]=lamps
        S=ss or (2 if size[0]<1500 else 1); w,h=size[0]*S,size[1]*S; fb=ctx.framebuffer([ctx.texture((w,h),4)],ctx.depth_renderbuffer((w,h))); fb.use(); fb.clear(depth=1.)
        y,p=np.radians(yaw),np.radians(pitch); tx=np.tan(np.radians(fov/2)); ty=tx*size[1]/size[0]
        f=np.array([np.sin(y)*np.cos(p),np.sin(p),np.cos(y)*np.cos(p)]); r=np.array([np.cos(y),0,-np.sin(y)]); u=np.cross(f,r); eye=np.array([off[0],1.35+off[1],off[2]])   # (sentado)
        view=np.eye(4); view[0,:3]=r; view[1,:3]=u; view[2,:3]=-f; view[:3,3]=-view[:3,:3]@eye; pr=np.array([[1/tx,0,0,0],[0,1/ty,0,0],[0,0,A,B],[0,0,-1,0]])
        render(pr@view@flip,tuple(np.stack([r,u,-f]).ravel()),(-tx,tx,-ty,ty),eye,common)
        im=Image.frombytes('RGBA',(w,h),fb.color_attachments[0].read()).convert('RGB').transpose(1); fb.color_attachments[0].release(); fb.release()
        return im.resize(size,Image.Resampling.BOX) if S>1 else im
    def now(at): spare.use(); return light(at*60)
    draw.now=now   # (la luz de una hora: test_tren.py)
    return draw
if __name__=='__main__':
    draw=scene(sys.argv[1])
    for a in sys.argv[3:]: draw(*[float(x) for x in a.split(',')]).save(f'{sys.argv[2]}_{a.replace(",","_")}.jpg',quality=92)
