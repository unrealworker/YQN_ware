"""Bake GHS rack bodies and unique shared steel ends from the actual render LODs.

Run in Unreal Editor Python after regenerating the CAD24 capacity meshes. Project
instances retain their original transforms and use the emitted manifest to place
one steel end at each CAD joint, including mixed-height and reversed bays.
"""
from collections import defaultdict
from math import cos, dist, radians, sin, sqrt
from pathlib import Path
import json
import struct
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from coplanar_faces import face_info, trim_overlaps

ASSETS = '/Game/GHSZcoolSmartFactory/Inventory/RackJoints/'
SOURCE = '/Game/GHSZcoolSmartFactory/StorageCapacity/Meshes/'
PREFIX = 'SM_GHS_V2Rack_CAD24_'
POST_CM = 7.62
TOL = 0.00005


def recipe():
    racks = json.loads((ROOT/'SourceAssets/GHS/CAD24/racks.json').read_bytes())['racks']
    ends = defaultdict(list)
    widths = {}
    for rack in racks:
        variant = rack['variant']
        width = rack['physical_span_m']*100
        if variant in widths:
            assert widths[variant] == width
        widths[variant] = width
        angle = radians(rack['rotation_deg'])
        x, y = rack['position_m']
        for side in (-1, 1):
            shift = (width - POST_CM)*side/200
            key = (round((x + shift*cos(angle))*10000),
                   round((y + shift*sin(angle))*10000), round(rack['physical_depth_m']*10000))
            ends[key].append((variant, side, rack['rotation_deg'], rack['id']))
    groups, types = {}, {}
    for match in ends.values():
        assert len(match) in (1, 2)
        owner, *second = sorted(match)
        variant, side, yaw, cad_id = owner
        members = [(variant,side,1)]
        name = 'SM_GHS_RackJoint_' + variant + ('_L' if side < 0 else '_R')
        if second:
            other, side2, yaw2, _ = second[0]
            delta = round((yaw2-yaw)%360)
            assert delta in (0,180)
            members.append((other,side2,1 if delta == 0 else -1))
            name += '__' + other + ('_L' if side2 < 0 else '_R') + '_' + str(delta)
        types[name] = members
        group = groups.setdefault(name, dict(mesh=name, x_cm=round((widths[variant]-POST_CM)*side/2,5), instances=[]))
        group['instances'].append(cad_id)
    for group in groups.values():
        group['instances'].sort()
    return widths, types, dict(version=1,root=ASSETS,bodies=[PREFIX+v+'_Capacity' for v in sorted(widths)],
                               joints=[g for k,g in sorted(groups.items())])


def interpolate(values, weights):
    return tuple(sum(a*b for a,b in zip(axis,weights)) for axis in zip(*values))


def cut(poly, side, inner, keep_end):
    """Clip barycentric corners along X; faces directly on the cut belong to the end."""
    def distance(vertex):
        dx = side*vertex[0]-inner
        return 0. if abs(dx)<TOL else dx
    distances = [distance(v) for v in poly]
    if max(distances)==min(distances)==0.:
        return poly if keep_end else []
    out = []
    a, da = poly[-1], distances[-1]
    for b, db in zip(poly,distances):
        if da*db < 0:
            t = da/(da-db)
            out.append(tuple(x+(y-x)*t for x,y in zip(a,b)))
        if (db >= 0 if keep_end else db <= 0):
            out.append(b)
        a, da = b, db
    return out


def triangles(poly):
    for i in range(1,len(poly)-1):
        t = [poly[0], poly[i], poly[i+1]]
        if face_info([v[:3] for v in t]):
            yield t


def read_source(source, level, width):
    import unreal as u
    dynamic = u.DynamicMesh()
    _, result = u.GeometryScript_AssetUtils.copy_mesh_from_static_mesh_v2(
        source, dynamic, u.GeometryScriptCopyMeshFromAssetOptions(),
        u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.RENDER_DATA, lod_index=level),
        use_section_materials=False)
    assert result == u.GeometryScriptOutcomePins.SUCCESS
    assert not dynamic.get_has_vertex_colors()
    channels = dynamic.get_num_uv_sets()
    assert 2 <= channels <= 8
    body, ends = [], {-1:[], 1:[]}
    inner = width/2 - POST_CM
    for i in range(dynamic.get_triangle_count()):
        ok, *points = dynamic.get_triangle_positions(i)
        role, has_role = dynamic.get_triangle_material_id(i)
        *normals, valid_n = dynamic.get_triangle_normals(i)
        assert ok and has_role and valid_n
        tex = [dynamic.get_triangle_u_vs(layer,i) for layer in range(channels)]
        assert all(t[-1] for t in tex)
        vertices = [(p.x,p.y,p.z,n.x,n.y,n.z,*[value for layer in tex
                     for value in (layer[j].x,layer[j].y)]) for j,(p,n) in enumerate(zip(points,normals[-3:]))]
        middle = vertices
        for side in (-1,1):
            if max(side*v[0] for v in vertices) < inner-TOL:
                continue
            strip = cut(vertices,side,inner,True)
            for tri in triangles(strip):
                assert max(v[8] for v in tri)<-.5, ('cargo intersects rack joint', source.get_name(),level,role)
                shift = side*(width-POST_CM)/2
                ends[side].append((role, [(x-shift,*other) for x,*other in tri]))
            middle = cut(middle,side,inner,False) if middle else []
        if middle is vertices:
            body.append((role,vertices))
        else:
            body.extend((role,tri) for tri in triangles(middle))
    return body, ends


def merge_end(members, geom, level):
    rows = []
    # The body and joint use different local origins. A 2-micron clearance at
    # their shared cuts survives the independent conversion to GPU float32.
    cut_signs = {-side*rotation for _,side,rotation in members}
    for variant,side,rotation in members:
        for role,corners in geom[variant,side,level]:
            vertices = []
            for x,y,z,nx,ny,nz,*tex in corners:
                x,y = rotation*x,rotation*y
                # Mirrored CAD frames contain submicron differences in otherwise
                # identical bevel/brace planes. Use a common 1-micron mesh grid.
                x,y,z = (round(axis,4) for axis in (x,y,z))
                face_sign = 1 if x>0 else -1
                if face_sign in cut_signs and abs(abs(x)-POST_CM/2)<TOL:
                    x -= face_sign*.0002
                vertices.append((x,y,z,rotation*nx,rotation*ny,nz,*tex))
            rows.append((role,vertices))
    polygons = [ [v[:3] for v in corners] for _,corners in rows ]
    _, replacements = trim_overlaps(polygons, [role for role,_ in rows])
    result = []
    for i,(role,corners) in enumerate(rows):
        if i in replacements:
            result.extend((role,[interpolate(corners,w) for w in tri]) for tri in replacements[i])
        else:
            result.append((role,corners))
    # Cropping reflected diagonal braces can create submicron overlaps again
    # when vertices are quantized for the GPU. Check the final float positions.
    # Inset only the losing triangles in those residual pairs by two microns.
    gpu_triangles = [[struct.unpack('3f',struct.pack('3f',*v[:3])) for v in tri] for _,tri in result]
    residual, _ = trim_overlaps(gpu_triangles,[role for role,_ in result])
    for index in sorted({other for _,other,_ in residual}, reverse=True):
        role,corners = result[index]
        a,b,c = gpu_triangles[index]
        sides = (dist(b,c),dist(c,a),dist(a,b))
        perimeter = sum(sides)
        centre = interpolate(corners,tuple(s/perimeter for s in sides))
        half = perimeter/2
        radius = sqrt(max(0.,(half-sides[0])*(half-sides[1])*(half-sides[2])/half))
        if radius <= .0002:
            result.pop(index)
        else:
            result[index] = (role,[interpolate([v,centre],(1-.0002/radius,.0002/radius)) for v in corners])
    return result


def write_lod(mesh, level, rows):
    import unreal as u
    dynamic = u.DynamicMesh()
    grouped = defaultdict(list)
    for role, tri in rows:
        grouped[role].append(tri)
    for role, faces in sorted(grouped.items()):
        corners = [v for face in faces for v in face]
        normals = []
        for v in corners:
            length = sqrt(sum(a*a for a in v[3:6])) or 1.
            normals.append(tuple(a/length for a in v[3:6]))
        buffers = u.GeometryScriptSimpleMeshBuffers(vertices=[v[:3] for v in corners], normals=normals,
             triangles=[(i,i+1,i+2) for i in range(0,len(corners),3)])
        for layer in range((len(corners[0])-6)//2):
            offset = 6+2*layer
            buffers.set_editor_property('uv'+str(layer), [v[offset:offset+2] for v in corners])
        dynamic.append_buffers_to_mesh(buffers,role,True)
    opts = u.GeometryScriptCopyMeshToAssetOptions(enable_recompute_tangents=True,
        generate_lightmap_u_vs=u.GeometryScriptGenerateLightmapUVOptions.DO_NOT_GENERATE_LIGHTMAP_U_VS)
    assert dynamic.get_triangle_count() == len(rows)
    editor=u.get_editor_subsystem(u.StaticMeshEditorSubsystem)
    reduction=editor.get_lod_reduction_settings(mesh,level)
    reduction.percent_triangles=reduction.percent_vertices=1.
    reduction.base_lod_model=level
    _,status = u.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
        dynamic,mesh,opts,u.GeometryScriptMeshWriteLOD(lod_index=level),use_section_materials=False)
    assert status == u.GeometryScriptOutcomePins.SUCCESS
    editor.set_lod_reduction_settings(mesh,level,reduction)


def preserve_collision(body, source):
    # Keep the original full-envelope collision even at free row ends. Some
    # topmost vertices occur only in the end steel, so match all three axes.
    body.set_editor_property('complex_collision_mesh',source.get_editor_property('complex_collision_mesh') or source)
    body.set_editor_property('positive_bounds_extension',(0.,0.,0.))
    body.set_editor_property('negative_bounds_extension',(0.,0.,0.))
    expected = source.get_bounding_box()
    actual = body.get_bounding_box()
    for name,delta in [('positive_bounds_extension',expected.max-actual.max),
                       ('negative_bounds_extension',actual.min-expected.min)]:
        body.set_editor_property(name,tuple(max(0.,getattr(delta,axis)) for axis in 'xyz'))


def build():
    import unreal as u
    widths,types,manifest = recipe()
    geom, sources = {}, {}
    def destination(name, source):
        path = ASSETS+name
        asset = u.load_asset(path) if u.EditorAssetLibrary.does_asset_exist(path) else None
        if not asset:
            asset = u.AssetToolsHelpers.get_asset_tools().duplicate_asset(name,ASSETS.rstrip('/'),source)
        assert asset
        return asset

    for variant,width in widths.items():
        name = PREFIX+variant+'_Capacity'
        source = sources[variant] = u.load_asset(SOURCE+name)
        body = destination(name,source)
        assert source and source.get_num_lods()==4
        assert body.get_num_lods()==source.get_num_lods()
        for level in range(4):
            body_rows, ends = read_source(source,level,width)
            write_lod(body,level,body_rows)
            for side in ends:
                geom[variant,side,level] = ends[side]
        preserve_collision(body,source)
        assert u.EditorAssetLibrary.save_loaded_asset(body)
        u.log('RACK_JOINTS body '+name)
    for name,members in sorted(types.items()):
        joint = destination(name,sources[members[0][0]])
        assert joint.get_num_lods()==4
        for level in range(4):
            rows = merge_end(members,geom,level)
            write_lod(joint,level,rows)
        assert u.EditorAssetLibrary.save_loaded_asset(joint)
        u.log('RACK_JOINTS end '+name)
    path=ROOT/'Content/GHSTwinUI/data/ghs-rack-joints.json'
    path.write_text(json.dumps(manifest,separators=(',',':'))+'\n',encoding='utf-8')


if __name__ == '__main__':
    build()
