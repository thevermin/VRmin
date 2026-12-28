"""Offline cylindrical mountain relief for Aurora. Run with Python + numpy from repo root."""
import numpy as np
from pathlib import Path
rng = np.random.default_rng(381)
W,H = 6144,320
pixels = np.zeros((H,W,4),np.uint8)
x = np.arange(W)
# Each strip keeps the radial distance and the tangent-space slopes of the
# nearest visible ridge. Export only small irradiance maps, not seven panoramas.
relief = np.zeros((H,W,3),np.float32)
def field(n):
    # Periodic longitudinal noise with independent depth samples
    data = rng.normal(size=(max(2,n//16),n))
    return np.stack([np.interp(x*n/W,np.arange(n),row,period=n) for row in data])
for layer in range(3):
    maps = [field(n) for n in (18,41,93,203,479,1017,2201,4479)]
    heights=[]
    for z in range(240):
        h=0
        for i,grid in enumerate(maps):
            k=z*(len(grid)-1)/240
            j=int(k)
            v=grid[j]+(grid[j+1]-grid[j])*(k-j)
            h+= (0.54**i)*(1-abs(v))
        heights.append((.115+.068*h-.24*(z/120-1)**2)*[1,.68,.32][layer])
    h=np.stack(heights)
    dz=np.gradient(h*1000,axis=0)
    dx=(np.roll(h,-1,axis=1)-np.roll(h,1,axis=1))*500
    # Blend the opposing slopes at the central saddle, preserving its silhouette.
    dx*=np.minimum(1,np.minimum(x,W-x)/25)
    for z,row in enumerate(h):
        a,b=dx[z],dz[z]
        norm=np.sqrt(1+a*a+b*b)
        sun=np.clip((-.83*a+.47-.26*b)/norm,0,1)
        snow=np.clip((row-.09)*21+1/norm-1.05,0,1)
        mist=np.exp(-np.maximum(row,0)*22)
        light=(.18+.82*sun)*(.25+.72*snow)
        rgb=light[:,None]*[168,196,210]+[8,17,33]+mist[:,None]*[40,66,80]
        rgb=rgb*[.78,.65,.43][layer]+np.array([[31,43,59],[10,18,26],[0,0,0]])[layer]
        # Paint from far to near, filling vertical spans.
        y=np.clip((row*1000).astype(int),0,H-1)
        end=np.clip((h[z+1]*1000).astype(int),0,H-1) if z<239 else np.zeros(W,int)
        for i in range(max(0,(y-end).max())+1):
            hit=y-i>=end
            pixels[y[hit]-i,x[hit],:3]=np.minimum(rgb[hit],255)
            pixels[y[hit]-i,x[hit],3]=255
            dist=(3600,1480,620)[layer]*(1.20-.40*z/239)
            relief[y[hit]-i,x[hit],:2]=np.column_stack((a[hit],b[hit]))
            relief[y[hit]-i,x[hit],2]=500/dist
# Scattered groves below the tree line. Keep open snow ribbons between them.
cover=np.interp(x,np.arange(87)*W/87,rng.random(87),period=W)
for u in rng.integers(W,size=5300):
    y=int(rng.integers(13,105))
    if rng.random()>cover[u]**1.45*(1-y/125) or not pixels[y+7,u,3]:continue
    height=int(rng.integers(4,14)*(1.2-y/170))
    tone=np.array([12,31,36])*rng.uniform(.7,1.4)
    for k in range(height):
        radius=int((height-k)*rng.uniform(.09,.26))
        columns=(np.arange(-radius,radius+1)+u)%W
        pixels[y+k,columns,:3]=tone+([15,18,20] if k%4==2 else [0,0,0])
        pixels[y+k,columns,3]=255
assert pixels[0,:,3].min()==255 and pixels[-1,:,3].max()==0
assets=Path(__file__).resolve().parents[1]/'quest-app/app/src/main/assets/panos'
if __name__=='__main__':
    (assets/'aurora.rgba').write_bytes(pixels.tobytes())
