"""Dibuja la Cueva con los shaders y los archivos de verdad (Mesa). vista.py CARPETA SALIDA hora[,giro,inclinación,campo]…"""
import numpy as np, moderngl as gl, re, sys
from pathlib import Path
from PIL import Image
root=Path(__file__).resolve().parents[2]/'quest-app/app/src/main/cpp/cueva_glsl.h'
G=dict(re.findall(r'(\w+) = R"\((.*?)\)";',root.read_text(),re.S)); V='#version 300 es\n'
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from astc import decode as unpack
from luz import LOOK, Light, uniforms
G['CUEVA_COMMON']=LOOK+G['CUEVA_COMMON']
SUN=uniforms(G['CUEVA_LIGHT'])
UNITS=dict(farLight=0,farShape=1,farColor=2,horizon=3,grainMap=4,rockMap=5,airMap=6,mirror=7,mirror0=8,mirror1=9,beamMap=10)
def scene(folder):
    d=Path(folder); R=lambda n:(d/n).read_bytes(); ctx=gl.create_standalone_context(backend='egl')
    F=(2048,640) if (d/'cueva_valle').stat().st_size<9e6 else (4096,1280)
    light=V+SUN; soft=V+uniforms(G['CUEVA_LIGHT'],'mediump'); frag=V+'precision highp float;\n'+SUN+G['CUEVA_COMMON']; half=V+'precision mediump float;\n'+uniforms(G['CUEVA_LIGHT'],'mediump')+G['CUEVA_COMMON']+G['SCREEN_ECHO']+G['CUEVA_ROCK_FS'];   # (Mesa también calcula lo «mediump» con 16 bits, como el visor)
    sun=Light(ctx,G['CUEVA_LIGHT'])
    sky=ctx.program(vertex_shader=light+G['CUEVA_SKY_VS'],fragment_shader=frag+G['CUEVA_VALLEY']+G['CUEVA_SKY_FS'])
    rock=ctx.program(vertex_shader=soft+G['CUEVA_ROCK_VS'],fragment_shader=half); props=ctx.program(vertex_shader=soft+G['CUEVA_ROCK_VS'],fragment_shader=half.replace(V,V+'#define PROPS\n',1))
    pool=ctx.program(vertex_shader=light+G['CUEVA_ROCK_VS'],fragment_shader=frag+G['SCREEN_ECHO']+G['CUEVA_VALLEY']+G['CUEVA_POOL_FS'])
    def tex(t,mip=False,wrap=False):
        t.repeat_y=wrap
        if mip: t.build_mipmaps(); t.anisotropy=4
        return t
    b=np.frombuffer(R('cueva_valle_luz'),'<u4'); b=np.stack([(b>>s&1023) for s in (0,10,20)],-1).astype('f4')/1023
    c=np.frombuffer(R('cueva_valle_color'),'<u2'); c=np.stack([np.round((c>>11)*255/31),np.round((c>>5&63)*255/63),np.round((c&31)*255/31)],-1).astype('u1')
    T=[tex(ctx.texture(F,3,b.astype('f2').tobytes(),dtype='f2')),tex(ctx.texture(F,4,R('cueva_valle'))),tex(ctx.texture(F,3,c.tobytes(),alignment=1)),
       tex(ctx.texture((F[0],1),1,(np.frombuffer(R('cueva_horizonte'),'<u2')/65535).astype('f2').tobytes(),dtype='f2')),
       tex(ctx.texture((1024,1024),4,R('siroco_arena')),True,True),tex(ctx.texture((1024,1024),4,unpack(R('cueva_roca'),1)),True,True)]
    air=ctx.texture3d((64,36,64),4,R('cueva_aire')); air.repeat_x=air.repeat_y=air.repeat_z=False; T+=[air,tex(ctx.texture((1024,512),4,R('cueva_espejo')))]
    from luz import desk
    T+=[ctx.texture((320,208),4,desk()),ctx.texture((1,1),4,bytes(4))]
    for i,t in enumerate(T): t.use(i)
    b=R('cueva.malla'); n=np.frombuffer(b,'<u4',4); at=32+8*int(n[0]); vb=ctx.buffer((np.frombuffer(b[32:at],'<u2')/65535).astype('f4').tobytes()); vb2=ctx.buffer(b[at:at+20*int(n[0])]); ib=ctx.buffer(b[at+20*int(n[0]):]); box=tuple(float(x) for x in np.frombuffer(b[16:32],'<f4'))
    beams=ctx.texture3d((48,24,48),4); beams.repeat_x=beams.repeat_y=beams.repeat_z=False; T+=[beams]; beams.use(10); flat=ctx.texture((48,24),4); flatFb=ctx.framebuffer([flat])
    beam=ctx.program(vertex_shader=V+G['CUEVA_BEAM_VS'],fragment_shader=V+'precision highp float;\n'+G['CUEVA_BEAM_FS']); ba=ctx.vertex_array(beam,[])
    names=('at','face','when','bounce','more','skin')
    def arrays(p): 
        use=[x for x in names[1:] if x in p]; fmt=' '.join('4f1' if x in p else '4x' for x in names[1:])
        return ctx.vertex_array(p,[(vb,'4f','at'),(vb2,fmt,*use)],ib,index_element_size=4)
    ra,oa,pa,sa=arrays(rock),arrays(props),arrays(pool),ctx.vertex_array(sky,[])
    def draw(minute,yaw=0,pitch=0,fov=95,size=(1440,1080),phase=.7,off=(0,0,0),screen=None):
        S=2 if size[0]<1500 else 1; w,h=size[0]*S,size[1]*S
        fb=ctx.framebuffer([ctx.texture((w,h),4)],ctx.depth_renderbuffer((w,h))); fb.use(); fb.clear(depth=1.)
        y,p=np.radians(yaw),np.radians(pitch); tx=np.tan(np.radians(fov/2)); ty=tx*size[1]/size[0]
        f=np.array([np.sin(y)*np.cos(p),np.sin(p),np.cos(y)*np.cos(p)]); r=np.array([np.cos(y),0,-np.sin(y)]); u=np.cross(f,r); eye=np.array([off[0],1.6+off[1],off[2]])
        view=np.eye(4); view[0,:3]=r; view[1,:3]=u; view[2,:3]=-f; view[:3,3]=-view[:3,:3]@eye
        N,Z=.05,100.; P=np.array([[1/tx,0,0,0],[0,1/ty,0,0],[0,0,-(Z+N)/(Z-N),-2*Z*N/(Z-N)],[0,0,-1,0]])
        def put(q,**k):
            for a,b in k.items():
                if a in q: q[a].write(np.array(b[:q[a].array_length],'<f4').tobytes()) if isinstance(b,list) else setattr(q[a],'value',b)
        # screen: (x, y, z, ancho, giro) de una pantalla, para ver su reflejo
        s=screen or (0,0,0,1,0); a=np.radians(s[4]); echo=dict(centers=[(*s[:3],1. if screen else 0.),(0,0,0,0)],sizes=[(s[3],s[3]*.65),(1,1)],echoRight=[(np.cos(a),0,-np.sin(a)),(1,0,0)],echoUp=[(0,1,0),(0,1,0)])
        flatFb.use(); put(beam,sky=sun(minute)['sky'],eye=tuple(eye),airMap=6); ctx.disable(gl.DEPTH_TEST|gl.BLEND)
        for k in range(48): put(beam,slice=float(k)); ba.render(vertices=3); beams.write(flatFb.read(components=4),viewport=(0,0,k,48,24,1))
        fb.use()
        for q in (sky,rock,props,pool): put(q,**echo,**sun(minute),phase=phase,linearOutput=False,aperture=(0,0,0,-2.),spill=(0,0,0),vp=tuple((P@view@np.diag([1,1,-1,1.])).T.ravel()),base=(0,0,0),box=box,eye=tuple(eye),front=(0,-1.),**UNITS)
        put(sky,basis=tuple(np.stack([r,u,-f],0).ravel()),tangents=(-tx,tx,-ty,ty))
        ctx.enable(gl.DEPTH_TEST); ctx.disable(gl.CULL_FACE); ctx.disable(gl.BLEND); ctx.depth_func='<'; ra.render(vertices=int(n[3])); oa.render(vertices=int(n[1]-n[3]),first=int(n[3])); ctx.depth_func='<='; sa.render(vertices=3)
        ctx.enable(gl.BLEND); ctx.blend_func=(gl.ONE,gl.SRC_ALPHA); pa.render(vertices=int(n[2]),first=int(n[1])); ctx.disable(gl.BLEND)
        im=Image.frombytes('RGBA',(w,h),fb.color_attachments[0].read()).convert('RGB').transpose(1); fb.color_attachments[0].release(); fb.release()
        return im.resize(size,Image.Resampling.BOX) if S>1 else im
    return draw
if __name__=='__main__':
    draw=scene(sys.argv[1])
    for a in sys.argv[3:]:
        n=[float(x) for x in a.split(',')]; draw(n[0]*60,*n[1:4]).save(f'{sys.argv[2]}_{a.replace(",","_")}.jpg',quality=92)
