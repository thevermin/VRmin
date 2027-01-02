"""Nieve de Aurora: las horas, y los copos dibujados con los shaders de verdad (Mesa EGL, moderngl, numpy).
    python3 tools/test_nieve.py [carpeta donde dejar las imágenes]"""
import math, re, subprocess, sys, tempfile
from pathlib import Path
import moderngl as gl
import numpy as np
SRC = Path('quest-app/app/src/main/cpp')
exe = Path(tempfile.mkdtemp())/'horas'
subprocess.run(['c++', '-std=c++17', '-x', 'c++', '-', '-o', exe], check=True, text=True,
    input=f'#include "{(SRC/"nieve.h").resolve()}"\n#include <cstdio>\nint main(){{for(int m=0;m<1440;m++)printf("%f\\n",snowAt(float(m)));}}')
hours = np.array([float(x) for x in subprocess.run([exe], capture_output=True, text=True, check=True).stdout.split()])
on = np.where(hours > 0)[0]
assert on[-1] < 1440 and np.array_equal(np.unique(on//60), [5, 6, 22, 23]) and hours[360] == hours[1380] == 1   # (las 6 y las 23 del menú)
assert hours[0] == 0 and abs(np.diff(hours)).max() < .1   # (sin saltos, tampoco a medianoche)

ctx = gl.create_standalone_context(backend='egl')
shaders = lambda name: re.findall(r'R"\((#version .*?)\)"', (SRC/name).read_text(), re.S)
v, f = shaders('aurora.h')
look = re.search(r'SOFT_LOOK = R"\((.*?)\)";', (SRC/'soft_look.h').read_text(), re.S)[1]
back = ctx.program(vertex_shader=v, fragment_shader=f.replace('uniform bool bakeSky', look+'uniform bool bakeSky', 1))
for unit, (name, h, has) in enumerate((('aurora', 320, 'hasTerrain'), ('shore', 848, 'hasShore'))):
    t = ctx.texture((6144, h), 4, Path(f'quest-app/app/src/main/assets/panos/{name}.rgba').read_bytes()); t.repeat_y = False; t.use(unit)
    back[has].value = True
back['shore'].value = 1
W = H = 1600
T = 1.1
fb = ctx.simple_framebuffer((W, H)); fb.use()
back['basis'].value = (-1., 0., 0., 0., 1., 0., 0., 0., -1.)   # (mira a +z, al lago)
back['tangents'].value = (-T, T, -T, T)
snow = ctx.program(vertex_shader=shaders('nieve_visor.h')[0], fragment_shader=shaders('nieve_visor.h')[1])
quad, sky = ctx.vertex_array(snow, []), ctx.vertex_array(back, [])

def frame(hour, time=.3, amount=1., x=0., only=False):
    a = (hour-12)*math.pi/12; z = math.cos(a); sun = np.array([-.85*math.sin(a), .54*z+.12, .9]); d = max(0, min(1, .5+1.75*z))
    eye = (x, 1.58, 0.)
    ctx.disable(gl.BLEND); fb.clear()
    if not only:
        back['eye'].value = eye; back['solar'].value = tuple(sun/np.linalg.norm(sun)); back['daylight'].value = d
        back['moonFade'].value = max(0, 1-1.6*d); back['phase'].value = time*math.tau
        sky.render(vertices=3)
    n, far = .05, 100.
    P = np.array([[1/T, 0, 0, 0], [0, 1/T, 0, 0], [0, 0, -(far+n)/(far-n), -2*far*n/(far-n)], [0, 0, -1, 0]])
    V = np.array([[-1, 0, 0, x], [0, 1, 0, -1.58], [0, 0, -1, 0], [0, 0, 0, 1]])
    snow['vp'].write((P@V).T.astype('f4').tobytes()); snow['eye'].value = eye
    snow['lens'].value = (1/T, 1/T); snow['pixel'].value = (1/W, 1/H); snow['time'].value = time; snow['amount'].value = amount
    snow['light'].value = (.50+.47*d, .60+.38*d, .76+.23*d); snow['aperture'].value = (0., 0., 0., -1.)
    ctx.enable(gl.BLEND); ctx.blend_func = gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA, gl.ZERO, gl.ONE
    quad.render(gl.TRIANGLE_STRIP, vertices=4, instances=1600)
    return np.frombuffer(fb.read(), np.uint8).reshape(H, W, 3)[::-1].astype(int)

full, half = frame(6, only=True), frame(6, amount=.4, only=True)
share = (full.max(2) > 40).mean()
assert .0005 < share < .01, share   # (se ve, y es poca)
assert 0 < (half.max(2) > 40).mean() < share*.7                               # (empieza con pocos copos)
assert not frame(6, amount=0., only=True).any()
assert np.abs(frame(6, 0., only=True)-frame(6, 1., only=True)).mean() < .02 # (el reloj vuelve a cero sin salto)
assert np.array_equal(full, frame(6, only=True))                             # (los dos ojos ven los mismos copos)
# Dos cuadros seguidos (1/90 s): todo baja muy poco. La fila media de la imagen no salta
a, b = frame(6, .3, only=True).sum((1, 2)), frame(6, .3+1/90/96, only=True).sum((1, 2))
assert 0 <= (b*np.arange(H)).sum()/b.sum()-(a*np.arange(H)).sum()/a.sum() < 8
if len(sys.argv) > 1:
    from PIL import Image
    for hour in (6, 23):
        Image.fromarray(frame(hour).astype(np.uint8)).save(Path(sys.argv[1])/f'nieve{hour}.png')
print(f'Nieve: horas, cantidad ({share:.2%} de la imagen) y reloj sin saltos')
