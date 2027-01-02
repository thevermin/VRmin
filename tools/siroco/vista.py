"""Dibuja Siroco con los shaders y los archivos de verdad (Mesa). vista.py CARPETA SALIDA hora[,giro,inclinación,campo]…"""
import numpy as np, moderngl as gl, re, sys, os
from pathlib import Path
from PIL import Image
root=Path(__file__).resolve().parents[2]/'quest-app/app/src/main/cpp/siroco_glsl.h'
G=dict(re.findall(r'(SIROCO_\w+) = R"\((.*?)\)";',root.read_text(),re.S)); V='#version 300 es\n'
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from luz import LOOK, Light, uniforms
G['SIROCO_COMMON']=LOOK+G['SIROCO_COMMON']
SUN=uniforms(G['SIROCO_LIGHT'])
def scene(folder):
    d=Path(folder); ctx=gl.create_standalone_context(backend='egl'); draft=(d/'siroco_lejos').stat().st_size<9e6; FAR=(2048,288) if draft else (8192,576); NEAR=(1024,512) if draft else (2048,1024); R=lambda n:(d/n).read_bytes()
    sky=ctx.program(vertex_shader=V+G['SIROCO_SKY_VS'],fragment_shader=V+'precision highp float;\n'+SUN+G['SIROCO_COMMON']+G['SIROCO_SKY_FS'])
    land=ctx.program(vertex_shader=V+G['SIROCO_GROUND_VS'],fragment_shader=V+'precision highp float;\n'+SUN+G['SIROCO_COMMON']+G['SIROCO_GROUND_FS'])
    def tex(size,name,mip,ten=False,wrap=False):
        b=np.frombuffer(R(name),'<u4' if ten else 'u1')
        if ten: b=np.stack([(b>>s&1023) for s in (0,10,20)],-1).astype('f4')/1023; t=ctx.texture(size,3,b.astype('f2').tobytes(),dtype='f2')
        else: t=ctx.texture(size,4,b.tobytes())
        t.repeat_y=wrap
        if mip: t.build_mipmaps(); t.anisotropy=4
        return t
    T=[tex(FAR,'siroco_lejos_luz',0,True),tex(FAR,'siroco_lejos',0),tex(NEAR,'siroco_cerca_luz',1,True),tex(NEAR,'siroco_cerca',1),tex((1024,1024),'siroco_arena',1,wrap=True)]
    h=np.frombuffer(R('siroco_horizonte'),'<u2'); T.append(ctx.texture((FAR[0],1),1,(h/65535).astype('f2').tobytes(),dtype='f2'))
    for i,t in enumerate(T): t.use(i)
    A,Q=321,152; i,j=np.meshgrid(np.arange(320),np.arange(Q-1)); a=(j*A+i).ravel()
    ix=np.stack([a,a+1,a+A,a+A,a+1,a+A+1],-1).astype('u4')
    va=ctx.vertex_array(land,[(ctx.buffer(R('siroco.alt')),'1f','height')],ctx.buffer(ix.tobytes())); sv=ctx.vertex_array(sky,[])
    rocks=ctx.program(vertex_shader=V+G['SIROCO_ROCK_VS'],fragment_shader=V+'precision highp float;\n'+SUN+G['SIROCO_COMMON']+G['SIROCO_ROCK_FS'])
    b=R('siroco.rocas'); n=np.frombuffer(b,'<u4',2); rv=ctx.vertex_array(rocks,[(ctx.buffer(b[8:8+20*n[0]]),'3f 4f1 4f1','at','face','bake')],ctx.buffer(b[8+20*n[0]:]),index_element_size=2)
    sun=Light(ctx,G['SIROCO_LIGHT'])
    names=dict(farLight=0,farShape=1,nearLight=2,nearShape=3,grainMap=4,horizon=5)
    def draw(minute,yaw=0,pitch=0,fov=86,size=(1440,1080),phase=.7,off=(0,0,0)):
        S=2 if size[0]<1500 else 1
        fb=ctx.framebuffer([ctx.texture((size[0]*S,size[1]*S),3)],ctx.depth_renderbuffer((size[0]*S,size[1]*S))); fb.use(); fb.clear(depth=1.)
        y,p=np.radians(yaw),np.radians(pitch); tx=np.tan(np.radians(fov/2)); ty=tx*size[1]/size[0]
        f=np.array([np.sin(y)*np.cos(p),np.sin(p),np.cos(y)*np.cos(p)]); r=np.array([np.cos(y),0,-np.sin(y)]); u=np.cross(f,r)
        eye=np.array([off[0],1.6+off[1],off[2]])
        view=np.eye(4); view[0,:3]=r; view[1,:3]=u; view[2,:3]=-f; view[:3,3]=-view[:3,:3]@eye
        n,F=.05,2000.; P=np.array([[1/tx,0,0,0],[0,1/ty,0,0],[0,0,-(F+n)/(F-n),-2*F*n/(F-n)],[0,0,-1,0]])
        def put(q,**k):
            for a,b in k.items():
                if a in q: q[a].value=b
        for q in (sky,land,rocks): put(q,**sun(minute),phase=phase,linearOutput=False,aperture=(0,0,0,-2.),spill=(0,0,0),**names)
        for q in (land,rocks): put(q,vp=tuple((P@view@np.diag([1,1,-1,1.])).T.ravel()),base=(0,0,0),eye=tuple(eye),front=(0,-1.))
        # (la cámara está en coordenadas de la escena; con el frente en -z, como el visor, z cambia de signo)
        put(sky,basis=tuple(np.stack([r,u,-f],0).ravel()),tangents=(-tx,tx,-ty,ty))
        ctx.enable(gl.DEPTH_TEST); ctx.depth_func='<'; ctx.disable(gl.CULL_FACE)
        rv.render(); va.render(); ctx.depth_func='<='; sv.render(vertices=3)
        im=Image.frombytes('RGB',(size[0]*S,size[1]*S),fb.color_attachments[0].read()).transpose(1); fb.color_attachments[0].release(); fb.release()
        return im.resize(size,Image.Resampling.BOX) if S>1 else im
    return draw
if __name__=='__main__':
    draw=scene(sys.argv[1])
    for a in sys.argv[3:]:
        n=[float(x) for x in a.split(',')]; h=int(n[0]*60)
        draw(n[0]*60,*n[1:4]).save(f'{sys.argv[2]}_{a.replace(",","_")}.jpg',quality=92)
