from pathlib import Path
import re
import moderngl as gl
import numpy as np
src = Path('quest-app/app/src/main/cpp/vrtice.h').read_text()
vs, fs = re.findall(r'R"\((#version .*?)\)"', src, re.S)
assert 'uniform bool linearOutput,relief' in fs
ctx = gl.create_standalone_context(backend='egl')
prog = ctx.program(vertex_shader=vs, fragment_shader=fs)
vao = ctx.vertex_array(prog, [])
img = np.zeros((2048,2048,4),dtype=np.uint8)
img[:1024,:,0] = img[1024:,:,1] = img[:,:,3] = 255
img[:, :128] = 0
tex = ctx.texture((2048,2048),4,img.tobytes())
tex.use()
f = ctx.simple_framebuffer((9,9))
f.use()
prog['tangents'].value = (-1,1,-1,1)
for z in [-1,1]:
    prog['basis'].write(np.diag([1,1,z]).astype('f4').tobytes())
    for e in [0,1]:
        prog['eye'].value = e
        vao.render(vertices=3)
        pix = np.frombuffer(f.read(components=3),dtype=np.uint8).reshape(9,9,3)
        if z == -1:
            assert pix[4,4,e]==255 and pix[4,4,1-e]==0
        else:
            assert 0 < pix[4,5].max() < 20 or 0 < pix[4,3].max() < 20

# Con distancias: una marca a 1 m adelante se corre al moverte a la derecha lo que tiene que correrse; lejos, casi nada.
prog['relief'].value = True
prog['eye'].value = 0
prog['basis'].write(np.diag([1,1,-1]).astype('f4').tobytes())
prog['tangents'].value = (-.5,.5,-.5,.5)
g = ctx.simple_framebuffer((801,9))
g.use()
def mark(dist, move):
    img = np.zeros((2048,2048,4),dtype=np.uint8)
    img[:,:,3] = 1+round(254*min(1,.5/dist))
    img[:,1022:1026,:3] = 255
    tex.write(img.tobytes())
    prog['offset'].value = (move,0,0)
    vao.render(vertices=3)
    pix = np.frombuffer(g.read(components=3),dtype=np.uint8).reshape(9,801,3)[4,:,0].astype(float)
    return ((np.arange(801)*pix).sum()/pix.sum()-400)/801
assert abs(mark(1,0)) < .004
assert abs(mark(1,.2)+.2) < .02, mark(1,.2)
assert abs(mark(40,.2)) < .01

# El lugar en 3D: un cuadrado a 1 m adelante, con media textura «de adelante»; se recorta por la mitad, y lo demás es el fondo
import sys, struct
sys.path.insert(0,'tools')
from vrtice_vista import scene
tex=np.zeros((64,64,4),np.uint8); tex[:32,:,2]=200; tex[32:,:,0]=255; tex[32:,:,3]=np.where(np.arange(64)<32,200,20)
def vert(x,y,z,u,v,side): return struct.pack('<3f2H4B',x,y,z,int(u*65535),int(v*65535),110,side,0,0)
quad=lambda side:b''.join(vert(x,y,1,.5+x,.75+y*.2,side) for y in (-.4,.4) for x in (-.4,.4))
def picture(side,x=0):
    head=struct.pack('<4I3f',4,0,6,0,0,0,0) if side else struct.pack('<4I3f',4,6,0,0,0,0,0)
    return scene(head+quad(side)+struct.pack('<6I',0,1,2,2,1,3)+tex.tobytes(),(200,200),64)(0,0,90,x,0,0)
whole,front,behind=picture(0),picture(1),picture(2)
assert (whole[100,62:138,0]>250).all() and whole[100,20,2]>190 and whole[100,20,0]==0
assert (front[100,62:95,0]>250).all() and (front[100,105:138,0]==0).all()
assert (behind[100,62:95,0]==0).all() and (behind[100,105:138,0]>250).all()
moved=picture(0,.2)   # (la cabeza 20 cm a la derecha: el cuadrado, a 1 m, se corre 20 puntos a la izquierda)
assert moved[100,43,0]>250 and moved[100,122,0]==0
