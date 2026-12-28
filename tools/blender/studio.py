"""Bake a studio-only environment from the actual Aurora sky for Blender."""
from pathlib import Path
import re
import moderngl as gl
from PIL import Image
root=Path(__file__).resolve().parents[2]
src=root/'quest-app/app/src/main'
_,fs=re.findall(r'R"\((#version .*?)\)"',(src/'cpp/aurora.h').read_text(),re.S)
vs="""#version 300 es
out highp vec2 uv;
void main(){
    uv=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));
    gl_Position=vec4(uv*2.-1.,0.,1.);
}"""
fs=fs.replace('in highp vec3 ray;','in highp vec2 uv;').replace('vec3 d = normalize(ray);','''float az=(.5-uv.x)*tau;
    float alt=(uv.y-.5)*tau*.5;
    vec3 d=vec3(cos(alt)*cos(az),sin(alt),cos(alt)*sin(az));''')
ctx=gl.create_standalone_context(backend='egl')
p=ctx.program(vertex_shader=vs,fragment_shader=fs)
fb=ctx.simple_framebuffer((4096,2048))
fb.use()
for name,h,i in [('aurora',320,0),('shore',848,1)]:
    tex=ctx.texture((6144,h),4,(src/'assets/panos'/(name+'.rgba')).read_bytes())
    tex.repeat_y=False
    tex.use(i)
p['hasTerrain'].value=p['hasShore'].value=p['meshOn'].value=True
p['shore'].value=1
p['aperture'].value=(0,0,0,-1)
p['eye'].value=(0,1.56,0)
p['solar'].value=(-.68,.25,.69)
p['daylight'].value=.82
p['phase'].value=1.
ctx.vertex_array(p,[]).render(vertices=3)
Image.frombytes('RGB',fb.size,fb.read(),'raw','RGB',0,-1).save(root/'docs/aurora/studio.jpg',quality=96)
