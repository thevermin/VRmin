"""Bake a seamless lakeside strip in cylindrical coordinates, 180 m radius."""
import numpy as np
from pathlib import Path
W,H=6144,224
def bake(lit):
    rng=np.random.default_rng(901)
    scene=np.zeros((H,W,4),np.uint8)
    x=np.arange(W)
    def noise(n):
        return np.interp(x,np.arange(n)*W/n,rng.random(n),period=W)
    def draw(ix,y,rgb):
        scene[y,ix%W,:3]=rgb
        scene[y,ix%W,3]=255
    # Open view in the middle, taller trees to the sides and behind the observer.
    density=.18+.82*np.sin(x/W*np.pi*5)**2
    # Gradually thin the foreground canopy along the road, retaining clusters of pines.
    bearing=(x+W//2)%W-W//2
    clearing=.045+sum(height*np.exp(-((bearing-u)/width)**2) for u,width,height in
                      [(-289,25,.48),(-95,19,.52),(121,36,.33),(323,20,.61)])
    density=np.minimum(density,clearing+np.clip((abs(bearing)-413)/60,0,1))
    for layer in range(3):
        base=(density*(noise(21)*39+noise(113)*11)*(1-layer*.32)+6).astype(int)
        for i in range(1650):
            u=rng.integers(W)
            h=int((32+rng.random()**3*112)*density[u]*(1-.15*layer))
            y0=base[u]-4
            lum=(1-.32*layer)*rng.uniform(.64,1.12)
            tone=np.array([22,44,60])*lum
            # Staggered branches with uneven tips.
            for j in range(h):
                radius=int((h-j)*(.028+.052*rng.random()))
                branch=tone*(.77+.36*((j%7)/6)+.22*j/max(1,h))
                scene[y0+j,max(0,u-radius):min(W,u+radius+1)]=[*branch,255]
                if u<radius: scene[y0+j,u-radius:]=[*branch,255]
                if u+radius>=W: scene[y0+j,:u+radius+1-W]=[*branch,255]
        for i in range(W):
            scene[:base[i],i]=[10,21,31,255]
    # Continuous, irregular wooded foothill behind the individual silhouettes.
    # Close gaps around the horizon while retaining the upper branch tips.
    back=(8+density*(23+noise(57)*40+noise(509)*14)).astype(int)
    for i in range(W):
        bank=scene[:back[i],i]
        bank[bank[:,3]==0]=[29,51,66,255]
        # Scattered rocks catching skylight at the waterline.
        if rng.random()<.09:
            r=int(rng.integers(2,9))
            for k in range(-r,r+1):
                z=int((r*r-k*k)**.5*.72)
                scene[:z,(i+k)%W]=[17,29,41,255]
                draw(i+k,z,[42,62,76])
    # Distant cottages. Coordinates in metres, floor above the waterline.
    # center, width, eaves, rise, ridge offset, foundation, side wall, chimney
    for cx,width,h,rise,offset,base,wing,flue in [
     (618,6.1,2.3,2.2,-.13,.85,1.3,True), (1886,5,2.1,1.2,.18,.55,0,False),
     (2968,9.,4.8,1.9,.05,1.3,1.,True), (4107,6.,1.7,4.1,0.,.7,0,False),
     (4240,5.,2.4,1.3,-.12,.65,2.,False), (5731,6.,2.8,1.6,.15,.88,3.2,True)]:
        sx,sy=W/(2*np.pi*135),H/15
        ridge=width*offset
        for dx in range(int(-width*sx/2)-3,int((width/2+wing)*sx)+4):
            x=dx/sx
            t=(x-ridge)/(width/2-np.sign(x-ridge)*ridge)
            side=x>width/2
            z=h+rise*(1-abs(t)) if not side else h+(x-width/2)*.18
            if side and wing==0: z=h+rise*(1-abs(t))
            y0=int(base*sy)
            roof=int((base+z)*sy)
            u=(cx+dx)%W
            if flue and abs(x+width*.28)<.23:
                scene[roof:roof+19,u]=[35,42,52,255]
            if -width/2<=x<=width/2+wing:
                scene[:y0,u]=[15,25,32,255]
                for y in range(y0,roof):
                    dy=(y-y0)/sy
                    light=(y%3)*2
                    wall=np.array([29+light,31+light,36+light])*(.7 if side else 1.)
                    if abs(x)<.5 and dy<2.15: wall=[53,42,34]
                    for wx in (-width*.29,width*.29,width/2+wing*.55):
                        if wx>width/2 and wing<1.4: continue
                        if abs(x-wx)<.49 and .82<dy<h-.4 and dy%2.5<2.04:
                            wall=[53,38,26] if abs(x-wx)<.08 or abs(dy%2.5-1.44)<.07 else ([238,160,77] if lit else [30,54,72])
                    if rise>2 and abs(x-ridge)<.34 and h+.25<dy<h+1: wall=[219,142,69] if lit else [29,52,68]
                    scene[y,u]=[*wall,255]
            # Deep overhanging eaves and a pitched slate surface behind the gable.
            pitch=7 if side else int(9+6*(1-abs(t)))
            for k in range(pitch):
                tile=(k%4)*3+(dx%4)*2
                lum=(.65 if x<ridge else 1.)*(.52 if k<3 else 1.)
                scene[roof+k,u]=[int(v*lum) for v in [55+tile,68+tile,80+tile]]+[255]
            scene[roof+pitch:roof+pitch+2,u]=[99,112,124,255]
        for y in range(50):
            for i in range(-55,56):
                u=(cx+i)%W
                if scene[y,u,3]:
                    glow=float(lit)*np.exp(-((y-23)**2/240+i*i/720))
                    draw(u,y,np.minimum(255,scene[y,u,:3]+glow*np.array([48,23,7])))
    # Place sparse foreground firs across the foundations and along the shore.
    for center,count in [(597,9),(671,23),(5640,32),(5790,13),(315,15),(-209,7)]:
        for _ in range(count):
            u=int(center+rng.normal()*22)%W
            h=int(rng.integers(42,178))
            tree=np.array([11,25,29])*rng.uniform(.6,1.4)
            for j in range(h):
                radius=int((h-j)*(.032+.039*rng.random()))
                col=tree*(.62+.51*(j%11)/11+.26*j/h)
                scene[j,(u+np.arange(-radius,radius+1))%W]=[*col,255]
    return scene


# Bake both lighting states without changing geometry or alpha.
night=bake(True)
day=bake(False)
assert np.array_equal(night[:,:,3],day[:,:,3])
day[:,:,:3]=np.minimum(255,day[:,:,:3]*[1.82,1.59,1.25]+(day[:,:,3:]>0)*[19,23,17])
# A separate forested ridge at 430 m, with an uneven canopy and exposed rock.
rng=np.random.default_rng(718)
x=np.arange(W)
def band(n):
    return np.interp(x,np.arange(n)*W/n,rng.random(n),period=W)
hills=np.zeros((160,W,4),np.uint8)
# Overlapping ridgelines and clusters of firs. Avoid column-shaped lighting.
for layer in range(4):
    ridge=42-layer*10+band(14)*37+band(35)*21+band(171)*5+band(901)*2
    ridge+=10*np.sin(x*6*np.pi/W+layer*1.6)
    shade=np.array([38,53,69])*(1-layer*.14)
    for u in range(W):
        z=max(1,int(ridge[u]))
        hills[:z,u,:3]=shade
        hills[:z,u,3]=255
    for i in range(6500):
        u=int(rng.integers(W)); z=max(0,int(ridge[u])-7)
        h=int(rng.integers(5,16))+layer*2
        tone=shade*rng.uniform(.68,1.07)
        for k in range(h):
            r=int((h-k)*rng.uniform(.04,.19))
            hills[z+k,(np.arange(u-r,u+r+1)%W)]=[*tone,255]

# Valle intermedio. Dos laderas de pinos separadas por el collado central.
def lane(lit):
    g=np.random.default_rng(922)
    road=np.zeros((240,1536,4),np.uint8)
    x=np.arange(1536)
    def ridge(n):
        return np.interp(x,np.linspace(0,1535,n),g.random(n))
    for layer in range(3):
        z=(171-51*layer+ridge(13)*29+ridge(76)*8-
           60*np.exp(-((x-746)/120)**2)-np.maximum(0,abs(x-768)-280)*1.21).astype(int)
        for i in range(290,1240):
            h=max(0,z[i])
            base=np.array([33,51,59])-layer*6
            road[:h,i]=[*base,255]
            if h<4: continue
            tone=base*g.uniform(.64,1.18)
            height=g.integers(4,13+layer*6)
            for k in range(height):
                r=int((height-k)*g.uniform(.07,.22))
                road[h-3+k,i-r:i+r+1]=[*tone,255]
    # Uneven stands with shared shadows, scree and gaps in the canopy.
    field=np.zeros((240,1536))
    for n,weight in [(22,8),(75,5),(310,5),(1536,4)]:
        from PIL import Image
        field+=weight*np.asarray(Image.fromarray(g.standard_normal((max(3,n//6),n)).astype('f')).resize((1536,240)))
    for i in range(7800):
        u=g.integers(295,1240); y=g.integers(0,200)
        if not road[y,u,3] or field[y,u]<-2: continue
        h=g.integers(6,24)
        tone=np.array([16,34,36])*g.uniform(.57,1.34)
        for k in range(h):
            r=int((h-k)*g.uniform(.075,.24))
            road[y+k,u-r:u+r+1]=[*(tone*(.76+.36*k/h)),255]
    road[:,:,:3]=np.clip(road[:,:,:3]+field[:,:,None]*.56,0,255)
    # Pick up the actual rock colour behind each bearing. Keep a darker
    # evergreen understory at lake level, increasing aerial haze at the pass.
    rock=np.fromfile('quest-app/app/src/main/assets/panos/aurora.rgba',np.uint8).reshape(320,W,4)
    row=np.arange(240)[:,None]
    az=(np.arange(1536)-768)%W
    cliff=rock[(row*.49).astype(int),az,:3].astype(float)
    grade=np.clip((row-15)/130,0,1)[:,:,None]
    reference=cliff*.45+np.array([31,46,62])*.55
    canopy=road[:,:,:3].astype(float)
    detail=canopy.mean(2,keepdims=True)-29.
    pigment=reference*(.76+.19*grade)+detail*.82
    pigment+=(1-grade)*[-4,0,-6]
    road[:,:,:3]=np.clip(pigment,0,255)
    # Hairpins projected up the slope. Perspective narrows the pavement and posts.
    nodes=np.array([(1158,11),(1080,25),(950,39),(897,53),(1017,74),(993,83),
                    (842,98),(822,106),(867,113),(827,119),(737,118)])
    from PIL import Image,ImageDraw
    im=Image.fromarray(road)
    pen=ImageDraw.Draw(im)
    pts=[]
    for i in range(len(nodes)-1):
        a,b,c,d=nodes[np.clip(np.arange(i-1,i+3),0,len(nodes)-1)]
        for t in np.arange(0,1,.01):
            pts.append(.5*(2*b+(c-a)*t+(2*a-5*b+4*c-d)*t*t+(3*b-a-3*c+d)*t**3))
    for edge,color in [(4,(38,43,42)),(2,(66,68,65)),(0,(55,61,63))]:
        for a,b in zip(pts,pts[1:]):
            w=max(1,round((7+edge)*(1-a[1]/157)))
            pen.line([tuple(a),tuple(b)],fill=color,width=w)
    road=np.array(im)
    for i,(u,v) in enumerate(pts):
        x,y=round(u),round(v)
        if i%13<5: road[y,x]=[102,104,98,255]
        if i%48==22 and y<119:
            h=round(17-y*.10)
            road[y:y+h,x]=[36,39,38,255]
            road[y+h,x-1:x+2]=[42,46,47,255]
            if lit:
                road[y+h,x-1:x+2]=[255,203,112,255]
                r=np.arange(-12,13)**2
                glow=np.exp(-(r[:,None]+r[None,:])/40)
                patch=road[y-12:y+13,x-12:x+13]
                patch[:,:,:3]=np.minimum(255,patch[:,:,:3]+glow[:,:,None]*[99,58,19])
    if not lit:
        road[:,:,:3]=np.minimum(255,road[:,:,:3]*[1.33,1.19,1.04]+(road[:,:,3:]>0)*[25,33,38])
    road[road[:,:,3]==0]=0
    return road
lanes=np.zeros((240,W,4),np.uint8)
lanes[:,:1536]=lane(True)
lanes[:,1536:3072]=lane(False)
assert np.array_equal(lanes[:,:1536,3],lanes[:,1536:3072,3])
# Reuse the unused right half of the valley atlas. Longitude wraps.
from PIL import Image
def weather():
    rng=np.random.default_rng(8182)
    field=np.zeros((240,3072))
    for level in range(8):
        w,h=24<<level,3<<level
        src=rng.standard_normal((h,w)).astype('f')
        extended=np.pad(src,((0,0),(w//4,w//4)),mode='wrap')
        field+=.65**level*np.asarray(Image.fromarray(extended).resize((4608,240),Image.Resampling.BICUBIC))[:,768:-768]
    y=np.linspace(0,1,240)[:,None]
    density=np.clip((field-.50)*.52,0,1)*np.sin(np.pi*y)**.8
    light=np.clip(.72+(field-np.roll(field,(-5,9),(0,1)))*.16,.26,1)
    waves=np.clip(.5+field*.16,0,1)
    return np.uint8(255*np.stack((density,light,waves,np.ones_like(field)),axis=2))
lanes[:,3072:]=weather()
Path('quest-app/app/src/main/assets/panos/shore.rgba').write_bytes(np.concatenate((night,day,hills,lanes)).tobytes())
