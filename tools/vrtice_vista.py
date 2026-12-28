"""Dibuja con los shaders de verdad (Mesa) lo que armó vrtice_prueba.cpp, al lado de lo que se vería en realidad.
vrtice_vista.py PROGRAMA ESCENA SALIDA.jpg giro,inclinación,campo,x,y,z…   (x, y, z: cuánto se corre la cabeza, en metros)"""
import numpy as np, moderngl as gl, re, sys, subprocess, tempfile
from pathlib import Path
from PIL import Image
G=dict(re.findall(r'(VRTICE_\w+) = R"\((.*?)\)";',(Path(__file__).resolve().parents[1]/'quest-app/app/src/main/cpp/vrtice_glsl.h').read_text(),re.S)); V='#version 300 es\n'
def scene(data,size=(960,720),side=4096):
    """data: cuántos vértices y triángulos hay de cada clase (4 u32), el centro (3 f32), vértices, índices y textura"""
    n=np.frombuffer(data,'<u4',4); at=28; vs=data[at:at+20*int(n[0])]; at+=len(vs); ix=data[at:at+4*int(n[1:].sum())]; at+=len(ix)
    ctx=gl.create_standalone_context(backend='egl')
    solid,cut=[ctx.program(vertex_shader=V+G['VRTICE_VS'],fragment_shader=V+d+G['VRTICE_FS']) for d in ('','#define CUT\n')]
    back=ctx.program(vertex_shader=V+G['VRTICE_BACK_VS'],fragment_shader=V+G['VRTICE_BACK_FS'])
    tex=ctx.texture((side,side),4,data[at:]); tex.repeat_y=False; tex.use(0)
    r=np.frombuffer(vs,[('p','<f4',3),('u','<u2',2),('k','u1',2),('_','u1',2)])
    vb=ctx.buffer(np.hstack([r['p'],r['u']/65535.,r['k']/255.]).astype('f4').tobytes()); ib=ctx.buffer(ix)
    va=[ctx.vertex_array(p,[(vb,'3f 2f 2f','at','uv','kind')],ib,index_element_size=4) for p in (solid,cut)]; full=ctx.vertex_array(back,[])
    def draw(yaw,pitch,fov,x,y,z):
        fb=ctx.framebuffer([ctx.texture(size,4)],ctx.depth_renderbuffer(size)); fb.use(); fb.clear(1,0,1,1,depth=1.); ctx.enable(gl.DEPTH_TEST); ctx.depth_func='<'
        a,b=np.radians(yaw),np.radians(pitch); tx=np.tan(np.radians(fov/2)); ty=tx*size[1]/size[0]
        f=np.array([np.sin(a)*np.cos(b),np.sin(b),np.cos(a)*np.cos(b)]); r=np.array([np.cos(a),0,-np.sin(a)]); u=np.cross(f,r)
        view=np.eye(4); view[0,:3]=r; view[1,:3]=u; view[2,:3]=-f; view[:3,3]=-view[:3,:3]@np.array([x,y,z])
        N,F=.05,400.; P=np.array([[1/tx,0,0,0],[0,1/ty,0,0],[0,0,-(F+N)/(F-N),-2*F*N/(F-N)],[0,0,-1,0]])
        for q in (solid,cut): q['vp'].value=tuple((P@view).T.ravel()); q['linearOutput'].value=False
        first=np.cumsum([0,*n[1:]])
        for i in range(3):
            if n[1+i]: va[i==1].render(vertices=int(n[1+i]),first=int(first[i]))
        back['basis'].value=tuple(np.stack([r,u,-f]).ravel()); back['tangents'].value=(-tx,tx,-ty,ty); back['linearOutput'].value=False
        ctx.depth_func='<='; full.render(vertices=3)
        return np.frombuffer(fb.color_attachments[0].read(),'u1').reshape(size[1],size[0],4)[::-1,:,:3]
    return draw
if __name__=='__main__':
    prog,path,out,*views=sys.argv[1:]; data=Path(path).read_bytes(); home=np.frombuffer(data,'<f4',3,16); draw=scene(data); rows=[]
    for a in views:
        v=[float(x) for x in a.split(',')]
        with tempfile.NamedTemporaryFile() as t:
            subprocess.run([prog,'verdad',t.name,*map(str,v[:3]),*[f'{v[3+k]+home[k]:.6f}' for k in range(3)]],check=True)
            real=np.fromfile(t.name,'u1').reshape(720,960,4)[::-1,:,:3]
        img=draw(*v); print(a,'parecido %.1f dB'%(10*np.log10(65025/((img.astype(float)-real)**2).mean()))); rows.append(np.hstack([img,real]))
    Image.fromarray(np.vstack(rows)).save(out,quality=88)
