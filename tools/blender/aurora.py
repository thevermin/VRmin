"""Build the editable foreground and the exact Quest mesh. Run in factory-startup background Blender."""
from pathlib import Path
import bpy, math, random, struct
from mathutils import Vector
from math import sin, cos, pi, sqrt
if not bpy.app.background:
    raise RuntimeError("Run from a separate background Blender process")
root=Path(__file__).resolve().parents[2]
out=root/'quest-app/app/src/main/assets/panos'
docs=root/'docs/aurora'
rng=random.Random(367)
bpy.ops.wm.read_factory_settings(use_empty=True)
scene=bpy.context.scene
scene.name="Aurora • Nordfjord"
scene.unit_settings.system='METRIC'
scene.render.engine='CYCLES'
scene.cycles.samples=16
scene.render.resolution_x=1280
scene.render.resolution_y=800
scene.render.resolution_percentage=100
scene.render.image_settings.file_format='PNG'
scene.render.film_transparent=False
scene.view_settings.view_transform='Standard'
mats={}
def material(name,hexcode,kind):
    m=bpy.data.materials.new(name)
    rgb=bytes.fromhex(hexcode)
    m['pigment']=list(rgb)
    m['kind']=kind
    m.diffuse_color=(*(pow(t/255,2.2) for t in rgb),1)
    m.use_nodes=True
    b=m.node_tree.nodes.get('Principled BSDF')
    b.inputs['Base Color'].default_value=m.diffuse_color
    b.inputs['Roughness'].default_value=.34 if kind in (7,8) else .8
    if kind==8:b.inputs['Metallic'].default_value=.76
    if kind==9:
        b.inputs['Emission Color'].default_value=m.diffuse_color
        b.inputs['Emission Strength'].default_value=3
    if kind in (7,13):
        nodes=m.node_tree.nodes
        links=m.node_tree.links
        noise=nodes.new('ShaderNodeTexNoise')
        noise.inputs['Scale'].default_value=4
        noise.inputs['Detail'].default_value=4
        mapping=nodes.new('ShaderNodeVectorMath')
        mapping.operation='MULTIPLY'
        mapping.inputs[1].default_value=(9,1,16)
        links.new(nodes.new('ShaderNodeTexCoord').outputs['Object'],mapping.inputs[0])
        links.new(mapping.outputs[0],noise.inputs['Vector'])
        mix=nodes.new('ShaderNodeMixRGB')
        mix.inputs[1].default_value=tuple(t*.22 for t in m.diffuse_color[:3])+(1,)
        mix.inputs[2].default_value=tuple(t*1.75 for t in m.diffuse_color[:3])+(1,)
        links.new(noise.outputs['Fac'],mix.inputs[0])
        links.new(mix.outputs[0],b.inputs['Base Color'])
    mats[name]=m
for n,h,k in [('Oak','99603B',7),('Chestnut','75452E',7),('Keel','573428',7),
              ('Ash','C58C55',7),('Hull','1E4242',13),('Brass','C59958',8),
              ('Iron','344044',8),('Rope','B59973',12),('Glow','FFAA49',9),
              ('Granite','667177',10),('Slate','45545A',10),('Lichen','696746',10),
              ('Moss','485334',10),('Fir','23433A',11),('Pine','365846',11),
              ('Bark','574337',10),('Snow','C6D0CE',10)]:material(n,h,k)
def group(name):
    global collection
    collection=bpy.data.collections.new(name)
    scene.collection.children.link(collection)
def mesh(name,verts,faces,mat):
    data=bpy.data.meshes.new(name)
    data.from_pydata(verts,[],faces)
    data.update()
    obj=bpy.data.objects.new(name,data)
    collection.objects.link(obj)
    obj["reflect"]=collection.name.startswith("03")
    obj["studio_only"]=collection.name.startswith("05")
    data.materials.append(mats[mat])
    return obj
def rings(name,rows,mat,caps=True):
    n=len(rows[0])
    faces=[]
    for i in range(len(rows)-1):
        for j in range(n):
            a=i*n+j;b=i*n+(j+1)%n
            faces.append((a,b,b+n,a+n))
    if caps:faces.extend([tuple(reversed(range(n))),tuple(range((len(rows)-1)*n,len(rows)*n))])
    return mesh(name,[v for row in rows for v in row],faces,mat)
def rod(name,a,b,r,mat,n=7,r2=None):
    a,b=Vector(a),Vector(b)
    z=(b-a).normalized()
    x=z.orthogonal().normalized()
    y=z.cross(x)
    return rings(name,[[p+rad*(x*cos(i*2*pi/n)+y*sin(i*2*pi/n)) for i in range(n)]
                       for p,rad in [(a,r),(b,r if r2 is None else r2)]],mat)
def plank(name,x,y,z,w,l,h,mat):
    # Chamfer each long edge.
    a=w/2;b=h/2;t=min(.006,b*.45)
    shape=[(-a+t,-b),(a-t,-b),(a,-b+t),(a,b-t),(a-t,b),(-a+t,b),(-a,b-t),(-a,-b+t)]
    return rings(name,[[(x+dx,u,z+dz) for dx,dz in shape] for u in (y+l/2,y-l/2)],mat)
group('01 • Clinker hull')
L=2.12
def hull(y,t):
    f=y/L
    return (.88-.05*f)*max(.003,1-f*f)**.7*(.68+.32*sqrt(t)), -.085+t*(.53+.245*f*f+.038*f)
stations=[L*(i/15) for i in range(-15,16)]
for sign in (-1,1):
    for i in range(7):
        rows=[]
        for y in stations:
            x,z=hull(y,i/7);xx,zz=hull(y,(i+1)/7)
            rows.append([(sign*(x-.017),y,z-.004),(sign*(x+.018),y,z-.004),
                         (sign*(xx+.009),y,zz),(sign*(xx-.013),y,zz)])
        rings('Lapstrake %02d'%i,rows,['Keel','Chestnut','Oak'][i%3])
    for dz,r,mat in [(0,.037,'Hull'),(.035,.026,'Ash'),(-.054,.009,'Brass')]:
        rows=[]
        for y in stations:
            x,z=hull(y,1)
            rows.append([(sign*(x+r*cos(i*pi/4)),y,z+dz+r*sin(i*pi/4)) for i in range(8)])
        rings('Gunwale',rows,mat)
    for y in [-1.75,-1.38,-1,-.6,-.19,.19,.6,1,1.38,1.75]:
        rows=[]
        for t in (.06,.19,.48,.78,.95):
            x,z=hull(y,t)
            rows.append([(sign*(x-u),y+v,z) for u,v in [(.011,-.025),(.045,-.025),(.045,.025),(.011,.025)]])
        rings('Steam bent frame',rows,'Ash')
        rod('Copper fastener',(sign*(x-.052),y,z-.05),(sign*(x-.068),y,z-.05),.011,'Brass',6)
for i in range(-6,7):
    x=i*.103
    length=2*L*sqrt(max(.01,1-((abs(x)+.05)/.71)**(1/.7)))
    plank('Floorboard',x,0,-.017,.099,length,.035,'Oak' if i%3 else 'Chestnut')
for sign in [-1,1]:
    for j in range(2):
        y=sign*(.815+.168*j)
        w=2*(hull(y,.76)[0]-.026)
        plank('Thwart',0,y,.322,w,.162,.053,'Ash' if j==0 else 'Oak')
        for x in [-1,1]:rod('Bolt',(x*(w/2-.08),y,.345),(x*(w/2-.08),y,.352),.012,'Brass')
    for i in range(7):
        y=sign*(1.45+.094*i)
        plank('Foredeck',0,y,.404,hull(y,.84)[0]*1.92,.092,.04,'Chestnut' if i%2 else 'Oak')
    rod('Stem',(0,sign*2.066,-.06),(0,sign*2.13,hull(sign*L,1)[1]+.09),.055,'Hull',8,.04)
group('02 • Oars and fittings')
for s in (-1,1):
    x=s*.52
    rod('Oar shaft',(x,-1.18,.39),(x,.85,.39),.029,'Ash',10,.036)
    rod('Leather wrap',(x,-.13,.39),(x,.18,.39),.036,'Keel',10)
    rod('Grip',(x,-1.34,.39),(x,-1.18,.39),.023,'Oak',8,.027)
    rows=[]
    for y,w,h in [(.84,.034,.035),(1.06,.072,.022),(1.29,.09,.012),(1.4,.065,.01)]:
        rows.append([(x+w*cos(a*pi/4),y,.39+h*sin(a*pi/4)) for a in range(8)])
    rings('Blade',rows,'Hull')
    rod('Oarlock socket',(s*.88,0,.45),(s*.88,0,.55),.021,'Brass')
    for i in range(8):
        def fork(k):return (s*.88,.056*sin((k-4)*.53),.6-.056*cos((k-4)*.53))
        rod('Rowlock',fork(i),fork(i+1),.009,'Brass',5)
# Coiled painter line on the forward bench.
rows=[]
for i in range(133):
    a=2*pi*i/24;r=.033+i*.00068
    rows.append([((r+.008*cos(j*pi/3))*cos(a)-.26,.91+(r+.008*cos(j*pi/3))*sin(a),.36+.008*sin(j*pi/3)) for j in range(6)])
rings('Hemp painter',rows,'Rope')
for z,r,h,mat in [(.425,.079,.036,'Iron'),(.46,.061,.116,'Glow'),(.576,.08,.024,'Iron'),(.60,.043,.028,'Brass')]:
    rod('Storm lantern',(0,1.64,z),(0,1.64,z+h),r,mat,12)
for i in range(6):
    x=.065*cos(i*pi/3);y=1.64+.065*sin(i*pi/3)
    rod('Cage',(x,y,.45),(x,y,.58),.005,'Iron',5)
# Bent carrying handle, turned brass ends and handholds.
for k in range(12):
    def loop(t):return (.085*cos(t*pi/12),1.64+.012*sin(t*pi/12),.59+.122*sin(t*pi/12))
    rod('Wire bail',loop(k),loop(k+1),.004,'Iron',5)
for sign in (-1,1):
    y=sign*1.86
    for x in (-.043,.043):
        rod('Cleat base',(x,y,.423),(x,y,.475),.016,'Brass')
    rod('Cleat',(-.109,y,.475),(.109,y,.475),.016,'Brass')
    for x in (-.11,.11):
        rod('Horn',(x,y,.475),(x*1.25,y,.493),.016,'Brass',7,.009)
group('03 • Skerry')
def rock(x,y,z,r,h,mat):
    rows=[]
    for t,w in [(-.26,.82),(.3,1.),(.84,.61),(1.,.35)]:
        row=[]
        for k in range(8):
            a=k*pi/4
            f=rng.uniform(.78,1.19)*r*w
            row.append((x+cos(a)*f,y+sin(a)*f*.69,z+h*(t+rng.uniform(-.1,.09))))
        rows.append(row)
    rings('Gneiss',rows,mat)
canopy=bpy.data.images.load(str(Path(__file__).with_name('canopy.png')))
canopy.colorspace_settings.name='Non-Color'
canopy.pack()
for key in ['Fir','Pine']:
    mat=mats[key]
    nodes=mat.node_tree.nodes
    tex=nodes.new('ShaderNodeTexImage')
    tex.image=canopy
    cut=nodes.new('ShaderNodeMath')
    cut.operation='GREATER_THAN'
    cut.inputs[1].default_value=.22
    links=mat.node_tree.links
    links.new(tex.outputs[0],cut.inputs[0])
    links.new(cut.outputs[0],nodes.get('Principled BSDF').inputs['Alpha'])
def pine(x,y,z,h):
    # Three crossing crowns, slightly offset and individually lit.
    rod('Trunk',(x,y,z-.6),(x,y,z+h*.89),h*.013,'Bark',5,h*.003)
    tint=rng.choice(['Fir','Pine','Fir'])
    start=rng.random()*pi
    for i in range(3):
        a=start+i*pi/3
        tile=rng.randrange(4)
        dx=cos(a)*h*.37
        dy=sin(a)*h*.37
        ob=mesh('Branches',[(x-dx,y-dy,z),(x+dx,y+dy,z),(x+dx,y+dy,z+h),(x-dx,y-dy,z+h)],[(0,1,2,3)],tint)
        ob['tone']=rng.randint(136,246)
        uv=ob.data.uv_layers.new()
        for j,(u,v) in enumerate([(0,0),(1,0),(1,1),(0,1)]):
            uv.data[j].uv=((tile%2+.008+.984*u)*.5,(tile//2+.008+.984*v)*.5)
for x,y,r in [(-29,30,7),(-34,28,6),(-23,33,4),(-38,23,5),(-19,34,1.7),(31,-18,6),(26,-21,4)]:
    rock(x,y,-.22,r,1.55,'Moss')
    for _ in range(13):
        a=rng.random()*2*pi
        rock(x+cos(a)*r*.9,y+sin(a)*r*.62,-.22,rng.uniform(.42,1.9),rng.uniform(.3,1.65),rng.choice(['Slate','Granite','Lichen']))
    if r>2:
        for _ in range(6):
            pine(x+rng.uniform(-.5,.5)*r,y+rng.uniform(-.25,.25)*r,.65,rng.uniform(2.5,9.7))
group('04 • Bilge')
rings('Bilge',[[(-hull(y,0)[0],y,-.085),(hull(y,0)[0],y,-.085),(hull(y,0)[0],y,-.065),(-hull(y,0)[0],y,-.065)] for y in stations],'Keel')
group('05 • Studio')
def put(name,data,location):
    ob=bpy.data.objects.new(name,data)
    collection.objects.link(ob)
    ob.location=location
    return ob
for name,aim in [('A • Bow',(0,2.1,.32)),('B • Sound',(-22,32,1)),('C • Lake',(0,12,.84))]:
    cam=put(name,bpy.data.cameras.new(name),(0,0,1.56))
    cam.data.lens=18
    cam.data.clip_end=1000
    cam.rotation_euler=(Vector(aim)-cam.location).to_track_quat('-Z','Y').to_euler()
    if name.startswith('A'):scene.camera=cam
sun=put('Evening sun',bpy.data.lights.new('Sun','SUN'),(-4,1,8))
sun.data.energy=2.3
sun.data.angle=.12
sun.data.color=(1,.83,.63)
sun.rotation_euler=(.45,-.68,-.18)
lamp=put('Lantern',bpy.data.lights.new('Amber','POINT'),(0,1.49,.575))
lamp.data.energy=3.5
lamp.data.color=(1,.39,.083)
lamp.data.shadow_soft_size=.1
world=scene.world=bpy.data.worlds.new('Aurora sky')
world.use_nodes=True
bg=world.node_tree.nodes.get('Background')
bg.inputs[0].default_value=(.33,.51,.74,1)
sky=docs/'studio.jpg'
if sky.exists():
    env=world.node_tree.nodes.new('ShaderNodeTexEnvironment')
    env.image=bpy.data.images.load(str(sky))
    env.image.pack()
    world.node_tree.links.new(env.outputs[0],bg.inputs[0])
water=material('Lake','163646',0)
b=mats['Lake'].node_tree.nodes.get('Principled BSDF')
b.inputs['Roughness'].default_value=.085
b.inputs['Metallic'].default_value=.47
mesh('Lake',[(-490,-490,-.22),(490,-490,-.22),(490,490,-.22),(-490,490,-.22)],[(0,1,2,3)],'Lake')
for screen in bpy.data.screens:
    for area in screen.areas:
        if area.type=='VIEW_3D':
            area.spaces.active.region_3d.view_perspective='CAMERA'
            area.spaces.active.shading.color_type='MATERIAL'
            area.spaces.active.overlay.show_overlays=False
bpy.context.preferences.filepaths.save_version=0
bpy.ops.wm.save_as_mainfile(filepath=str(docs/'Aurora.blend'),compress=True)
