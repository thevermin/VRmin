"""Run with Blender -b --factory-startup -P tools/blender/aurora_light.py."""
from pathlib import Path
import sys
import numpy as np
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from aurora_terrain import assets,relief
# 2048 x 128 irradiance + 2048 x 128 sky per hour. Source remains at 6144.
# Filter slopes only inside a ridge. Extend its last edge into the sky for
# subpixel parallax at silhouettes and sunlight that does not bleed to black.
width=2048
r=relief.reshape(320,width,3,3).mean(2)
for i in range(1,len(r)):
    sky=r[i,:,2]==0
    r[i,sky]=r[i-1,sky]
r=r[np.floor((np.arange(128)+.5)*2.5).astype(int)]
slope,falloff,inv=np.moveaxis(r,-1,0)
az=(np.arange(width)+.5)*2*np.pi/width
y=(np.arange(128)[:,None]+.5)/128
norm=np.sqrt(1+slope*slope+falloff*falloff)
keys=[
 # minute, sky zenith, horizon, ambient, sun
 (0,[.031,.049,.137],[.22,.36,.53],[.62,.72,.92],[.08,.10,.13]),
 (270,[.075,.116,.258],[.76,.40,.39],[.65,.70,.94],[.27,.14,.11]),
 (367,[.146,.268,.51],[1.,.56,.30],[.84,.87,.99],[.81,.39,.15]),
 (510,[.144,.39,.68],[.97,.90,.78],[1.,1.,1.],[.56,.36,.19]),
 (720,[.122,.367,.686],[.94,.97,1.],[1.03,1.04,1.06],[.40,.36,.27]),
 (1060,[.176,.265,.52],[1.,.435,.155],[.90,.82,.89],[.84,.33,.12]),
 (1155,[.048,.085,.243],[.38,.36,.59],[.68,.74,.96],[.20,.10,.12])]
atlas=[]
for minute,top,base,ambient,direct in keys:
    angle=(minute-720)*np.pi/720
    sx,sy,sz=-.85*np.sin(angle),.54*np.cos(angle)+.12,.9
    lateral=sx*np.cos(az)-sz*np.sin(az)
    radial=sx*np.sin(az)+sz*np.cos(az)
    lambert=np.clip((sy-slope*lateral+falloff*radial)/norm,0,1)
    light=np.array(ambient)+lambert[...,None]*direct
    haze=np.exp(-4.8*y)
    cloudless=np.array(top)*(1-haze[...,None])+np.array(base)*haze[...,None]
    warmth=np.exp(-9*y)*np.maximum(radial,0)**4
    cloudless=cloudless+warmth[...,None]*np.array([.13,.056,.014])
    layer=np.zeros((256,width,4))
    layer[:128,:,:3]=light*.5
    layer[:128,:,3]=inv
    layer[128:,:,:3]=cloudless
    layer[128:,:,3]=1
    atlas.append(np.round(np.clip(layer,0,1)*255).astype('uint8'))
assert np.min(atlas[0][:128,:,3])>0
target=assets/'aurora_light.rgba'
target.write_bytes(np.stack(atlas).tobytes())
print('Aurora',target.stat().st_size,'bytes',len(atlas),'times')
