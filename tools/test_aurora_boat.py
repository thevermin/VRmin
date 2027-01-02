"""Render the two Quest passes offscreen. Use --preview for review frames."""
import math,re,struct,sys
from pathlib import Path
import numpy as np
import moderngl as gl
root=Path('quest-app/app/src/main')
assets=root/'assets/panos'
ctx=gl.create_standalone_context(backend='egl')
def program(name):
    src=(root/'cpp'/name).read_text()
    v,f=re.findall(r'R"\((#version .*?)\)"',src,re.S)[:2]
    look=re.search(r'SOFT_LOOK = R"\((.*?)\)";',(root/'cpp/soft_look.h').read_text(),re.S)[1]
    mark='uniform bool bakeSky' if name=='aurora.h' else 'out vec4 color;'; f=f.replace(mark,look+mark,1)
    return ctx.program(vertex_shader=v,fragment_shader=f)
sky=program('aurora.h')
mesh=program('places.h')
data=(assets/'aurora_boat.mesh').read_bytes()
base,total=struct.unpack_from('<II',data)
assert base%3==total%3==0 and 0<base<total<=100000 and len(data)==total*16+8
vertices=np.frombuffer(data[8:],dtype=[('pos','3f'),('rgb','3u1'),('kind','u1')])
assert np.isfinite(vertices['pos']).all()
assert np.all(vertices['kind'][base:]>=14) and np.all(vertices['kind'][:base]<14)
assert vertices['pos'][:base,1].min()>=np.float32(-.22)
skyvao=ctx.vertex_array(sky,[])
vao=ctx.vertex_array(mesh,[(ctx.buffer(data[8:]),'3f 4f1','local','paint')])
fb=ctx.simple_framebuffer((1152,864));fb.use()
terrain=ctx.texture((6144,320),4,(assets/'aurora.rgba').read_bytes())
shore=ctx.texture((6144,848),4,(assets/'shore.rgba').read_bytes())
wood=ctx.texture((1024,1024),2,(assets/'aurora.rg8').read_bytes())
wood.build_mipmaps()
terrain.repeat_y=shore.repeat_y=False
sky['hasTerrain'].value=sky['hasShore'].value=sky['meshOn'].value=True
sky['shore'].value=1
light=ctx.texture((2048,1792),4,(assets/'aurora_light.rgba').read_bytes())
light.repeat_y=False
sky['bakedLight'].value=True
sky['lightAtlas'].value=5
light.use(5)
sky['tangents'].value=(-1.,1.,-.75,.75)
mesh['front'].value=(0.,-1.)
def draw(hr,pitch,yaw,offset=0.,count=total,phase=.62):
    keys=[0,270,367,510,720,1060,1155,1440]
    minute=(hr*60)%1440
    idx=max(i for i,v in enumerate(keys) if v<=minute)
    u=(minute-keys[idx])/(keys[idx+1]-keys[idx])
    sky['lightKeys'].value=(float(idx),float((idx+1)%7),u*u*(3-2*u))
    a=(hr-12)*math.pi/12
    z=math.cos(a)
    solar=np.array([-.85*math.sin(a),.54*z+.12,.9])
    sky['solar'].value=tuple(solar/np.linalg.norm(solar))
    daylight=max(0,min(1,.5+1.75*z))
    sky['moonFade'].value=max(0,1-1.6*daylight)
    for p in sky,mesh:
        p['daylight'].value=daylight
        p['aperture'].value=(0.,0.,0.,-1.)
        p['phase'].value=phase
    cp,sp=math.cos(pitch),math.sin(pitch)
    cy,sy=math.cos(yaw),math.sin(yaw)
    basis=np.array([[cy,sy*sp,-sy*cp],[0,cp,sp],[-sy,cy*sp,-cy*cp]])
    sky['basis'].value=tuple(basis.T.flatten())
    sky['eye'].value=mesh['localEye'].value=(offset,1.56,0.)
    cam=np.eye(4)
    cam[:3,:3]=basis.T@np.diag([1,1,-1])
    cam[:3,3]=-cam[:3,:3]@np.array([offset,1.56,0])
    projection=np.array([[1,0,0,0],[0,1/.75,0,0],[0,0,-1.0001,-.05],[0,0,-1,0]])
    mesh['vp'].value=tuple((projection@cam).T.flatten())
    fb.clear()
    ctx.disable(gl.DEPTH_TEST)
    terrain.use(0);shore.use(1)
    skyvao.render(vertices=3)
    wood.use(0)
    ctx.enable(gl.DEPTH_TEST)
    if count:vao.render(vertices=count)
    return np.frombuffer(fb.read(),np.uint8).reshape(864,1152,3)[::-1].copy()
for name,h,p,y in [('bow',12,.83,0),('lantern',0,.54,.12),('islet',6,.06,-.57),('lake',12,.08,0)]:
    frame=draw(h,p,y)
    if '--preview' in sys.argv:
        from PIL import Image
        Image.fromarray(frame).save('docs/aurora/'+name+'.jpg',quality=95)
    assert frame.std()>10
left=draw(12,.85,0,-.032)
right=draw(12,.85,0,.032)
assert np.mean(np.abs(left.astype(float)-right))>3
assert np.array_equal(draw(12,.85,0,count=base)[220:],draw(12,.85,0)[220:])
assert not np.array_equal(draw(6,.1,-.7,count=base),draw(6,.1,-.7))
print('Aurora stereo, hull, thermal reflection cutoff OK',total//3,'triangles')
