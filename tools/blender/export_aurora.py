"""Export the current saved Blender scene in a separate background process."""
from pathlib import Path
import bpy,math,struct
from mathutils import Vector
if not bpy.app.background: raise RuntimeError("Run in background")
out=Path(__file__).resolve().parents[2]/'quest-app/app/src/main/assets/panos'
scene=bpy.context.scene
bpy.context.view_layer.update()
# Export a single batch with baked illumination and an optional reflected tail.
# Bake short-range contact occlusion once. Exclude the studio lake, reference
# geometry and alpha-cut canopy cards, which would cast rectangular shadows.
from mathutils.bvhtree import BVHTree
from functools import lru_cache
points,faces=[],[]
graph=bpy.context.evaluated_depsgraph_get()
for item in scene.objects:
    if item.type!='MESH' or item.hide_render or item.get('studio_only'):continue
    ev=item.evaluated_get(graph)
    offset=len(points)
    points.extend(ev.matrix_world@v.co for v in ev.data.vertices)
    faces.extend(tuple(offset+i for i in poly.vertices) for poly in ev.data.polygons
                 if ev.data.materials[poly.material_index]['kind'] not in (9,11))
tree=BVHTree.FromPolygons(points,faces)
@lru_cache(None)
def contact(pos,normal):
    n=Vector(normal)
    p=Vector(pos)+.005*n
    t=n.orthogonal().normalized()
    b=n.cross(t)
    occ=0.
    for i in range(16):
        a=i*2.39996323
        r=math.sqrt((i+.5)/16)
        ray=n*math.sqrt(1-r*r)+r*(math.cos(a)*t+math.sin(a)*b)
        hit=tree.ray_cast(p,ray,.48)[3]
        if hit is not None:occ+=1-hit/.48
    return 1-.39*occ/16
main=bytearray()
mirror=bytearray()
for obj in sorted(scene.objects,key=lambda o:o.name):
    if obj.type!='MESH' or obj.hide_render or obj.get('studio_only'):continue
    evaluated=obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    data=evaluated.data
    matrix=evaluated.matrix_world
    normal_matrix=matrix.to_3x3().inverted_safe().transposed()
    island=obj.get('reflect',False)
    data.calc_loop_triangles()
    for tri in data.loop_triangles:
        if tri.area<1e-8:continue
        mat=data.materials[tri.material_index]
        kind=mat['kind']
        vertices=[matrix @ data.vertices[i].co for i in tri.vertices]
        if not all(math.isfinite(t) and abs(t)<200 for v in vertices for t in v):
            raise ValueError('Invalid extent: '+obj.name)
        n=(normal_matrix@tri.normal).normalized()
        if n.z<0:n=-n
        intensity=.66+.36*max(0,n.dot(Vector((-.64,.24,.73))))
        if kind==9:intensity=1.
        rgb=[min(255,int(v*intensity)) for v in mat['pigment']]
        for corner,(x,y,z) in enumerate(vertices):
            if kind not in (9,11):
                ao=contact((x,y,z),tuple(n))
                rgb=[min(255,round(v*intensity*ao)) for v in mat['pigment']]
            if kind==11:
                uv=data.uv_layers.active.data[tri.loops[corner]].uv
                rgb=[round(uv.x*255),round(uv.y*255),obj['tone']]
            z=max(-.22,z)
            main.extend(struct.pack('<3f4B',x,z,y,*rgb,kind))
            if island:mirror.extend(struct.pack('<3f4B',x,-.44-z,y,*rgb,15 if kind==11 else 14))
total=(len(main)+len(mirror))//16
print('Aurora foreground',len(main)//48,'triangles +',len(mirror)//48,'reflection')
if not main or total>100000: raise ValueError("Invalid vertex budget: "+str(total))
target=out/'aurora_boat.mesh'
temp=target.with_suffix('.mesh.tmp')
temp.write_bytes(struct.pack('<II',len(main)//16,total)+main+mirror)
temp.replace(target)
