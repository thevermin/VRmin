"""Dibuja Órbita con los shaders y los archivos de verdad (Mesa). vista.py CARPETA SALIDA giro,inclinación,campo[,vuelta,luces]…"""
import numpy as np, moderngl as gl, re, sys
from pathlib import Path
from PIL import Image
import astc_encoder as A
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from astc import decode, context, SW
from luz import LOOK
cpp=Path(__file__).resolve().parents[2]/'quest-app/app/src/main/cpp'
G=dict(re.findall(r'(\w+) = R"\((.*?)\)";',(cpp/'orbita_glsl.h').read_text(),re.S)); V='#version 300 es\n'; G['ORBITA_COMMON']=LOOK+G['ORBITA_COMMON']
UNITS=dict(sunMap=0,cabinMap=1,planetMap=2,skyMap=3,moonMap=4,ringMap=5,envMap=6,materiaMap=7)
FACES=[((0,0,-1),(0,-1,0),(1,0,0)),((0,0,1),(0,-1,0),(-1,0,0)),((1,0,0),(0,0,1),(0,1,0)),((1,0,0),(0,0,-1),(0,-1,0)),((1,0,0),(0,-1,0),(0,0,1)),((-1,0,0),(0,-1,0),(0,0,-1))]
def unpack(b,w,h):
    im=A.ASTCImage(A.ASTCType.U8,w,h,1); r=context().decompress(b[:w*h],im,SW); return bytes(getattr(r,'data',None) or im.data)
def scene(folder):
    d=Path(folder); R=lambda n:(d/n).read_bytes(); ctx=gl.create_standalone_context(backend='egl')
    half=V+'%sprecision mediump float;\nprecision mediump sampler2DArray;\n'+G['ORBITA_COMMON']
    P=lambda vs,fs,extra='':ctx.program(vertex_shader=V+G[vs],fragment_shader=half%extra+G[fs])
    sky,near,far=P('ORBITA_SKY_VS','ORBITA_SKY_FS'),P('ORBITA_VS','ORBITA_FS'),P('ORBITA_VS','ORBITA_FS','#define FAR\n')
    b=R('orbita.malla'); nv,ni,ns=(int(x) for x in np.frombuffer(b,'<u4',3)); vb=ctx.buffer(b[32:32+36*nv]); ib=ctx.buffer(b[32+36*nv:])
    # (moderngl no lee enteros cortos normalizados: a float)
    q=np.frombuffer(b[32:32+36*nv],[('p','<f4',3),('u','<f4',2),('l','<u2',2),('n','i1',4),('t','i1',4),('c','u1',4)]); vb=ctx.buffer(np.hstack([q['p'],q['u'],q['l']/65535,np.maximum(q['n']/127,-1),np.maximum(q['t']/127,-1),q['c']/255]).astype('f4').tobytes())
    def arrays(p): names=('at','uv','lm','face','along','tint'); return ctx.vertex_array(p,[(vb,' '.join(f'{k}f' if x in p else f'{k}x4' for x,k in zip(names,(3,2,2,4,4,4))),*[x for x in names if x in p])],ib,index_element_size=4)
    vn,vf,vs=arrays(near),arrays(far),ctx.vertex_array(sky,[])
    def tex(w,h,data,mip=True,wrap=True):
        t=ctx.texture((w,h),4,data); t.repeat_x=wrap; t.repeat_y=False
        if mip: t.build_mipmaps()
        return t
    T=[tex(2048,2048,unpack(R('orbita_sol'),2048,2048),False,False),tex(2048,2048,unpack(R('orbita_cabina'),2048,2048),False,False),tex(4096,2048,unpack(R('orbita_planeta'),4096,2048)),tex(2048,1024,unpack(R('orbita_cielo'),2048,1024)),tex(2048,1024,unpack(R('orbita_luna'),2048,1024)),tex(4096,1,R('orbita_anillos'),True,False)]
    env=ctx.texture_cube((256,256),4); T+=[env]; mat=ctx.texture_array((1024,1024,6),4,decode(R('orbita_materia'),6)); mat.build_mipmaps(); mat.anisotropy=4; T+=[mat]
    done=[None]
    def put(q,**k):
        for a,b in k.items():
            if a in q: q[a].write(np.array(b[:q[a].array_length],'<f4').tobytes()) if isinstance(b,list) else setattr(q[a],'value',b)
    def render(vp,basis,tan,eye,common):
        for q in (sky,near,far): put(q,**common,vp=tuple(vp.T.ravel()),base=(0,0,0),front=(0,-1.),eye=tuple(eye),basis=basis,tangents=tan)
        ctx.enable(gl.DEPTH_TEST); ctx.disable(gl.CULL_FACE); ctx.disable(gl.BLEND); ctx.depth_func='<'; vn.render(vertices=ns); vf.render(vertices=ni-ns,first=ns); ctx.depth_func='<='; vs.render(vertices=3)
    def draw(yaw=0,pitch=0,fov=95,turn=0,cabin=1,size=(1440,1080),off=(0,0,0),ss=None):
        common=dict(phase=turn*2*np.pi,cabin=cabin,linearOutput=False,envPass=False,aperture=(0,0,0,-2.),spill=(0,0,0),**UNITS)
        for i,t in enumerate(T): t.use(i)
        flip=np.diag([1,1,-1,1.]); N,Z=.05,400.; A=-(Z+N)/(Z-N); B=-2*Z*N/(Z-N)
        if done[0]!=(turn,cabin):
            black=ctx.texture_cube((1,1),4,bytes(24)); black.use(6); c=np.array([0,1.4,.2]); fb=ctx.framebuffer([ctx.texture((256,256),4)],ctx.depth_renderbuffer((256,256)))
            for i,(s_,t_,m) in enumerate(FACES):
                s_,t_,m=map(np.array,(s_,t_,m)); M=np.zeros((4,4)); M[0,:3]=s_; M[1,:3]=t_; M[2,:3]=-A*m; M[3,:3]=m; M[0,3]=-s_@c; M[1,3]=-t_@c; M[2,3]=A*(m@c)+B; M[3,3]=-m@c
                fb.use(); fb.clear(depth=1.); render(M@flip,tuple(np.stack([s_,t_,-m]).ravel().astype(float)),(-1.,1.,-1.,1.),c,dict(common,envPass=True)); env.write(i,fb.read(components=4))
            env.build_mipmaps(); env.filter=(gl.LINEAR_MIPMAP_LINEAR,gl.LINEAR); env.use(6); done[0]=(turn,cabin)
        S=ss or (2 if size[0]<1500 else 1); w,h=size[0]*S,size[1]*S; fb=ctx.framebuffer([ctx.texture((w,h),4)],ctx.depth_renderbuffer((w,h))); fb.use(); fb.clear(depth=1.)
        y,p=np.radians(yaw),np.radians(pitch); tx=np.tan(np.radians(fov/2)); ty=tx*size[1]/size[0]
        f=np.array([np.sin(y)*np.cos(p),np.sin(p),np.cos(y)*np.cos(p)]); r=np.array([np.cos(y),0,-np.sin(y)]); u=np.cross(f,r); eye=np.array([off[0],1.6+off[1],off[2]])
        view=np.eye(4); view[0,:3]=r; view[1,:3]=u; view[2,:3]=-f; view[:3,3]=-view[:3,:3]@eye; pr=np.array([[1/tx,0,0,0],[0,1/ty,0,0],[0,0,A,B],[0,0,-1,0]])
        render(pr@view@flip,tuple(np.stack([r,u,-f]).ravel()),(-tx,tx,-ty,ty),eye,common)
        im=Image.frombytes('RGBA',(w,h),fb.color_attachments[0].read()).convert('RGB').transpose(1); fb.color_attachments[0].release(); fb.release()
        return im.resize(size,Image.Resampling.BOX) if S>1 else im
    return draw
if __name__=='__main__':
    draw=scene(sys.argv[1])
    for a in sys.argv[3:]: draw(*[float(x) for x in a.split(',')]).save(f'{sys.argv[2]}_{a.replace(",","_")}.jpg',quality=92)
