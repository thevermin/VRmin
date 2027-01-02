"""Run from the repository root with Mesa EGL, moderngl and numpy."""
import moderngl as gl
import re
s=open('quest-app/app/src/main/cpp/aurora.h').read()
v,f=re.findall(r'R"\((#version .*?)\)"',s,re.S)
look=re.search(r'SOFT_LOOK = R"\((.*?)\)";',open('quest-app/app/src/main/cpp/soft_look.h').read(),re.S)[1]; f=f.replace('uniform bool bakeSky',look+'uniform bool bakeSky',1)
ctx=gl.create_standalone_context(backend='egl')
p=ctx.program(vertex_shader=v,fragment_shader=f)
tex=ctx.texture((6144,320),4,open('quest-app/app/src/main/assets/panos/aurora.rgba','rb').read()); tex.repeat_y=False; tex.use(); p['hasTerrain'].value=True
shore=ctx.texture((6144,848),4,open('quest-app/app/src/main/assets/panos/shore.rgba','rb').read()); shore.repeat_y=False; shore.use(1); p['shore'].value=1; p['hasShore'].value=True
vao=ctx.vertex_array(p,[])
fb=ctx.simple_framebuffer((1024,768));fb.use()
p['basis'].value=(1.,0.,0.,0.,1.,0.,0.,0.,-1.)
p['tangents'].value=(-1.,1.,-.75,.75)
p['linearOutput'].value=False
import numpy as np
def render():
 vao.render(vertices=3)
 return np.frombuffer(fb.read(),np.uint8).reshape(768,1024,3)[::-1].copy()
p['eye'].value=(0,1.58,0)
p['solar'].value=(0,-.4,.9)
p['moonFade'].value=1.
old=render()
p['aperture'].value=(0.,0.,1.,.85)
masked=render()
assert not masked[:,0].any()
assert np.array_equal(masked[365:400,480:540],old[365:400,480:540])
p['aperture'].value=(0.,0.,0.,-1.)
p['spillAt'].value=(0.,2.5)
p['spill'].value=(.7,.2,.05)
lit=render()
assert np.array_equal(lit[:384],old[:384]) and lit[700:].mean()>old[700:].mean()
p['spill'].value=(0.,0.,0.)
a=np.full((40,64,4),[231,158,76,255],dtype=np.uint8)
a[5:32,7:55]=[243,234,225,255]
t=ctx.texture((64,40),4,a.tobytes()); t.use(2)
p['mirror0'].value=2
p['sizes'].value=[(2.,1.4),(1.,1.)]
p['echoRight'].value=[(1.,0.,0.)]*2
p['echoUp'].value=[(0.,1.,0.)]*2
# An exact mirror in the water, 22 cm below the deck. lake_echo.h only skips what the boat hides completely.
import ctypes,subprocess,tempfile
from pathlib import Path
lib=Path(tempfile.mkdtemp())/'echo.so'
subprocess.run(['c++','-std=c++17','-shared','-fPIC','-x','c++','-','-o',lib],check=True,text=True,
 input='#include "'+str(Path('quest-app/app/src/main/cpp/lake_echo.h').resolve())+'"\nextern "C" bool f(float ex,float ey,float x,float y,float z,float w,float h){float c[]={x,y,z},r[]={1,0,0},u[]={0,1,0};return lakeEchoSeen(ex,ey,0,c,r,u,w,h);}')
seen=ctypes.CDLL(str(lib)).f
seen.restype=ctypes.c_bool; seen.argtypes=[ctypes.c_float]*7
def screen(x,z,y=1.6,ex=0.):
 p['eye'].value=(ex,1.58,0)
 p['centers'].value=[(0.,0.,0.,0.)]*2
 a=render()
 p['centers'].value=[(x,y,z,1.),(0.,0.,0.,0.)]
 return np.any(a!=render(),axis=2)
# A window at arm's length: its mirror image falls inside the boat, so nothing shows, wherever you move it sideways.
for x in (-.5,0,.5):
 assert not screen(x,1.8).any() and not seen(0,1.58,x,1.6,1.8,2,1.4)
# Far away it shows exactly where a mirror puts it: the bottom edge at angle (.44+bottom+eye)/distance below the horizon.
far=screen(0,9)
row=np.where(far.any(axis=1))[0].min()
assert abs((row-384)/384*.75-(.44+.9+1.58)/9)<.012,row
assert seen(0,1.58,0,1.6,9,2,1.4)
# Sliding it sideways or leaning does not move it up or down.
for x,ex in ((2,0),(-2,0),(0,.3)):
 other=screen(x,9,ex=ex)
 assert abs(np.where(other.any(axis=1))[0].min()-row)<=4
# Raising the window lowers the reflection by the same amount.
high=screen(0,9,2.1)
assert abs((np.where(high.any(axis=1))[0].min()-row)/384*.75-.5/9)<.012
p['eye'].value=(0,1.58,0)
p['centers'].value=[(0.,0.,0.,0.)]*2
p['phase'].value=.14
waves=render()
assert np.any(waves[410:565]!=old[410:565])
assert np.array_equal(waves[705:,450:574],old[705:,450:574])
p['phase'].value=0.

# Check the tone of the upper pass against adjacent rock in three lighting states.
import math
p['centers'].value=[(0.,0.,0.,0.)]*2
p['tangents'].value=(-.18,.49,-.11,.22)
for hr in (0,6,12):
    a=(hr-12)*math.pi/12
    z=math.cos(a)
    solar=np.array([-.85*math.sin(a),.54*z+.12,.9])
    p['solar'].value=tuple(solar/np.linalg.norm(solar))
    p['daylight'].value=max(0,min(1,.5+1.75*z))
    p['moonFade'].value=max(0,1-1.6*p['daylight'].value)
    frame=render()
    slope=frame[320:360,510:550].mean((0,1))
    rock=frame[330:370,890:930].mean((0,1))
    print(hr,slope.round(),rock.round())
    assert max(abs((slope-slope.mean())-(rock-rock.mean())))<10

# Daylight weather is baked into the unused half of the road atlas.
# The sky and its reflection evolve, the boat stays fixed, and the loop closes.
p['daylight'].value=1
p['tangents'].value=(-1.,1.,-.75,.75)
p['phase'].value=0.
midday=render()
p['phase'].value=1.2
later=render()
assert np.any(midday[:180]!=later[:180])
assert np.any(midday[420:560]!=later[420:560])
assert np.array_equal(midday[710:,450:574],later[710:,450:574])
p['phase'].value=math.tau
assert np.abs(midday.astype(float)-render()).mean()<.1
# Stereo disparity at the gunwale, near-zero translation at infinity.
def eye(offset):
    p['eye'].value=(offset,1.58,0.)
    return render()
left,right=eye(-.032),eye(.032)
assert np.array_equal(left[:180],right[:180])
assert (left[690:]!=right[690:]).mean()>.02
print("Aurora: clouds, animated reflections, stable boat, stereo and periodicity passed")
