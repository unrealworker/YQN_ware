"""Build and reimport the private SF junction sections using Blender in background mode."""
from pathlib import Path
from tempfile import TemporaryDirectory
import hashlib
import json
import math
import shutil
import sys

import bpy
from mathutils.bvhtree import BVHTree

sys.path.insert(0,str(Path(__file__).resolve().parent))
from mpr_blender_common import Geometry, ROOT
from mpr_cad_feed_geometry import _legs

OUT = ROOT/'SourceAssets/MPR/cad_revision_1120'


def section(g,name,spec):
    # Dimensions match the canonical CADFeedBelt before its instance scale.
    low,high = -.5,.5
    side = spec['side']
    if spec['role']=='branch':
        if side==1:
            high = spec['trim_y']
        else:
            low = spec['trim_y']

    def strip(role,x,width,y0,y1,top,thickness):
        if y1>y0:
            g.box(name,role,(x,(y0+y1)/2,top-thickness/2),(width,y1-y0,thickness))

    strip('Metal',0,.88,low,high,1.475,.055)
    strip('Rubber',0,.8,low,high,1.5,.025)
    for edge in (-1,1):
        rail = [(low,high)]
        if spec['role']=='trunk' and edge==side:
            start,end = spec['opening']
            rail = [(low,start),(end,high)]
            strip('Metal',side*.42,.04,*spec['transfer'],1.5,.025)
        for a,b in rail:
            strip('Cobalt',edge*.42,.04,a,b,1.55,.07)
    _legs(g,name,.88,1,(1.5,1.5))


def roundtrip(path,row):
    bpy.ops.object.select_all(action='SELECT')
    bpy.ops.object.delete(use_global=False)
    bpy.ops.import_scene.fbx(filepath=str(path))
    obj, = [o for o in bpy.context.selected_objects if o.type=='MESH']
    angle = math.radians(row['rotation_deg'])
    verts = []
    for v in obj.data.vertices:
        x,y,z = [p*s for p,s in zip(obj.matrix_world@v.co,row['scale'])]
        verts.append((row['position_m'][0]+x*math.cos(angle)-y*math.sin(angle),
                      row['position_m'][1]+x*math.sin(angle)+y*math.cos(angle),z))
    return BVHTree.FromPolygons(verts,[tuple(p.vertices) for p in obj.data.polygons])


def inspect_contact(trees, name, spec):
    # Sample the imported frame, plate and belt across the opening. A raised
    # rail or a hole at the seam changes the height of the first ray hit.
    port = spec['contact_world_x']
    middle = spec['branch_world_y']
    half = spec['half_width_m']
    sample_count = 0
    max_error = 0
    for i in range(33):
        y = middle+(2*i/32-1)*(half-.001)
        for j in range(65):
            x = port+(j-32)*.0031
            hits = [tree.ray_cast((x,y,1.4),(0,0,-1),.8)[0] for tree in trees.values()]
            height = max((v.z for v in hits if v is not None),default=0)
            error = abs(height-1.035)
            assert error<.0001,(name,x,y,height)
            max_error=max(error,max_error)
            sample_count+=1
    return dict(mesh=name,opening_carrying_width_m=round(half*2,6),samples=sample_count,
                maximum_error_m=round(max_error,8),surface_z_m=1.035)


def main():
    assert bpy.app.background
    patch=json.loads((OUT/'operations_patch.json').read_text(encoding='utf8'))
    specs=patch['junction_profiles']
    rows={r['mesh']:r for r in patch['additions'] if r['mesh'] in specs}
    assert set(rows)==set(specs) and len(specs)==6
    g=Geometry()
    for name,spec in specs.items():
        section(g,name,spec)
    scratch=ROOT/'Saved/MPR/cad_revision_1120'
    scratch.mkdir(parents=True,exist_ok=True)
    with TemporaryDirectory(dir=scratch) as folder:
        tmp=Path(folder)
        manifest=g.export(tmp,'sf_junction_meshes')
        trees={name:roundtrip(tmp/(name+'.fbx'),row) for name,row in rows.items()}
        manifest['fbx_roundtrip_contacts']=[inspect_contact(trees,name,spec)
            for name,spec in specs.items() if spec['role']=='branch']
        for mesh in manifest['meshes']:
            name=mesh['name']
            target=OUT/(name+'.fbx')
            shutil.copyfile(tmp/target.name,target)
            mesh['fbx']=target.relative_to(ROOT).as_posix()
            mesh['sha256']=hashlib.sha256(target.read_bytes()).hexdigest()
        (OUT/'sf_junction_meshes.json').write_text(json.dumps(manifest,indent=2),encoding='utf8')
        print('MPR_SF_VERIFIED',manifest['fbx_roundtrip_contacts'])


if __name__=='__main__':
    main()
