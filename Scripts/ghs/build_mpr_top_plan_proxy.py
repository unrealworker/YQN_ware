"""Build one MPR-style display tier with highest-visible inventory for GHS 2D.

Run main() explicitly in Unreal Editor with PIE stopped. This never edits the
source racks, MPR assets, scene instances, inventory mapping or older proxies.
The MPR construction reference is build_mpr_cad_racks_20261112.make(): two
65 mm blue beams surrounding one continuous 12 mm porcelain bearing deck.
For 2D readability only, the blue bands are widened inward to 180 mm, keeping
the outer footprint and aisles unchanged. Every original rack inventory slot
keeps its UV index and receives a candidate pallet/load at its column's top
display position. The dedicated 2D material must select only the highest known
occupied slot in each column; fixed-top-tier-only inventory is not sufficient.
Floor stacks retain their upper pallet/load only. Source 3D geometry is unchanged.
"""
from collections import Counter
from copy import deepcopy
import hashlib
import json
from pathlib import Path

import unreal as u

from build_plan_proxy_trial import (
    FLOOR_SOURCE, VARIANTS, file_hash, geometry_envelopes, material_signature,
    preserve_collision_and_bounds,
)
from coplanar_mesh_lod import read_lod


DEST = '/Game/GHSZcoolSmartFactory/PlanProxyTrial/MPRTop/Meshes'
OWNER = 'ghs-mpr-top-plan-v1'
SOURCE = '/Game/GHSZcoolSmartFactory/Inventory/RackJoints'
POST_CM = 7.62
# MPR's structural reference is 6.5 cm; this 2D display band grows inward only.
BEAM_DEPTH_CM = 18.
DECK_THICKNESS_CM = 1.2


class Geometry:
    def __init__(self):
        self.faces = []

    def quad(self, role, slot, points, normal):
        self.faces.append((role, slot, points, normal))

    def box(self, role, slot, low, high, omit=()):
        x0, y0, z0 = low
        x1, y1, z1 = high
        assert x0 < x1 and y0 < y1 and z0 < z1, (low, high)
        faces = (
            ('bottom', [(x0,y1,z0),(x1,y1,z0),(x1,y0,z0),(x0,y0,z0)], (0,0,-1)),
            ('top', [(x0,y0,z1),(x1,y0,z1),(x1,y1,z1),(x0,y1,z1)], (0,0,1)),
            ('front', [(x0,y0,z0),(x1,y0,z0),(x1,y0,z1),(x0,y0,z1)], (0,-1,0)),
            ('back', [(x1,y1,z0),(x0,y1,z0),(x0,y1,z1),(x1,y1,z1)], (0,1,0)),
            ('left', [(x0,y1,z0),(x0,y0,z0),(x0,y0,z1),(x0,y1,z1)], (-1,0,0)),
            ('right', [(x1,y0,z0),(x1,y1,z0),(x1,y1,z1),(x1,y0,z1)], (1,0,0)),
        )
        for name, points, normal in faces:
            if name not in omit:
                self.quad(role, slot, points, normal)

    def mesh(self):
        grouped = {}
        for role, slot, points, normal in self.faces:
            slot_uv = tuple(slot) if isinstance(slot, tuple) else (float(slot),0.)
            # Unreal's render mesh uses clockwise front faces, with outward normals.
            for tri in ((0,2,1), (0,3,2)):
                grouped.setdefault(role, []).extend(
                    (points[i], normal, ((0.,0.),(1.,0.),(1.,1.),(0.,1.))[i], slot_uv)
                    for i in tri)
        dynamic = u.DynamicMesh()
        for role, corners in sorted(grouped.items()):
            buffers = u.GeometryScriptSimpleMeshBuffers(
                vertices=[c[0] for c in corners], normals=[c[1] for c in corners],
                triangles=[(i,i+1,i+2) for i in range(0,len(corners),3)])
            buffers.set_editor_property('uv0', [c[2] for c in corners])
            buffers.set_editor_property('uv1', [c[3] for c in corners])
            buffers.set_editor_property('uv2', [(1.,0.)] * len(corners))
            dynamic.append_buffers_to_mesh(buffers, role, True)
        assert dynamic.get_triangle_count() == 2*len(self.faces)
        return dynamic


def top_storage(definition):
    stacks, slots = definition['cargo_stacks'], definition['slots']
    assert len(stacks) == len(slots) and stacks
    top = max(float(s['base_z_m']) for s in stacks)
    indices = [i for i,s in enumerate(stacks) if abs(float(s['base_z_m'])-top) < 1.e-6]
    assert len(indices) == 3
    for i in indices:
        assert slots[i]['index'] == i
        assert (slots[i]['level'],slots[i]['column']) == (stacks[i]['level'],stacks[i]['column'])
    assert len({slots[i]['physical_level'] for i in indices}) == 1
    return top*100., indices


def projected_slots(definition,top_indices):
    """Preserve CAD slot identities and verify the shader's column stride of 3."""
    slots,stacks=definition['slots'],definition['cargo_stacks']
    top_by_column={slots[i]['column']:i for i in top_indices}
    assert set(top_by_column)=={1,2,3} and len(slots)%3==0
    result=[]
    for index,(slot,stack) in enumerate(zip(slots,stacks)):
        column=slot['column']
        assert slot['index']==index and column==index%3+1
        assert (slot['level'],column)==(stack['level'],stack['column'])
        if index>=3:
            assert slots[index-3]['column']==column
            assert slots[index-3]['physical_level']<slot['physical_level']
            assert stacks[index-3]['base_z_m']<stack['base_z_m']
        display=top_by_column[column]
        assert display>=index and (display-index)%3==0
        result.append({'source_slot':index,'column':column,
                       'source_physical_level':slot['physical_level'],
                       'display_slot':display})
    assert len(result)==len(slots)==len(stacks)
    return result


def add_shelf(geometry, width, depth, top, height):
    """Closed union of beams and bearing plate; no internal coincident faces."""
    x = (width-2*POST_CM)/2
    outer = depth/2
    inner = outer-BEAM_DEPTH_CM
    bottom, deck_bottom = top-height, top-DECK_THICKNESS_CM
    assert bottom < deck_bottom and x > 0 and inner > 0
    geometry.box(1,-1,(-x,-outer,bottom),(x,-inner,top),omit=('back',))
    geometry.box(1,-1,(-x,inner,bottom),(x,outer,top),omit=('front',))
    geometry.box(0,-1,(-x,-inner,deck_bottom),(x,inner,top),omit=('front','back'))
    geometry.quad(1,-1,[(x,-inner,bottom),(-x,-inner,bottom),(-x,-inner,deck_bottom),(x,-inner,deck_bottom)],(0,1,0))
    geometry.quad(1,-1,[(-x,inner,bottom),(x,inner,bottom),(x,inner,deck_bottom),(-x,inner,deck_bottom)],(0,-1,0))


def rack_geometry(source, variant, specification, placement, definition):
    top, indices = top_storage(definition)
    height = float(specification['beam_height_m'])*100.
    assert any(abs(top-z*100.) < .001 for z in specification['support_z_m'])
    # B/B_PASS have an unused rail above their highest storage tier. Placing a
    # deck on that rail would hide the inventory display, so use the highest
    # storage tier and remove that empty rail in this 2D representation.
    width = float(placement['physical_span_m'])*100.
    depth = float(placement['physical_depth_m'])*100.
    geometry = Geometry()
    add_shelf(geometry,width,depth,top,height)
    envelopes = geometry_envelopes(read_lod(source,3))
    missing = [(role,index) for index in indices for role in (3,4)
               if (role,index) not in envelopes['groups']]
    if missing:
        near = geometry_envelopes(read_lod(source,0))
        for key in missing:
            assert key in near['groups'], (source.get_name(),key)
            envelopes['groups'][key] = near['groups'][key]
    projections=projected_slots(definition,indices)
    for projection in projections:
        index=projection['source_slot']
        display=projection['display_slot']
        projection['display_bounds_by_role']={}
        for role in (3,4):
            low,high = envelopes['groups'][role,display]
            assert low[2] >= top-.01 and high[2] > low[2]
            # All levels in this column project to the same display envelope.
            # The exclusive highest-occupied material mask is mandatory: it
            # clips every other candidate completely before depth is written.
            # UV1 retains the source inventory slot, not the display-tier slot.
            geometry.box(role,index,low,high,omit=('bottom',))
            projection['display_bounds_by_role'][str(role)]=[list(low),list(high)]
    info = {'kind':'rack','variant':variant,'top_cm':top,'minimum_z_cm':top-height,
            'top_slots':indices,'top_physical_level':definition['slots'][indices[0]]['physical_level'],
            'display_slots':[p['source_slot'] for p in projections],
            'projected_source_slots':projections,'inventory_column_stride':3,
            'requires_exclusive_highest_occupied_mask':True,
            'width_cm':width,'depth_cm':depth,'beam_depth_cm':BEAM_DEPTH_CM,
            'deck_thickness_cm':DECK_THICKNESS_CM,'beam_height_cm':height,
            'cargo_lod0_fallback':missing,'triangles':2*len(geometry.faces)}
    return geometry.mesh(),info


def joint_variants(name):
    result=[]
    for section in name.removeprefix('SM_GHS_RackJoint_').split('__'):
        matches=[v for v in VARIANTS if section.startswith(v+'_L') or section.startswith(v+'_R')]
        assert len(matches)==1,(name,matches)
        result.append(matches[0])
    return result


def joint_geometry(source, specs, top_by_variant):
    variants=joint_variants(source.get_name())
    low=min(top_by_variant[v]-float(specs[v]['beam_height_m'])*100. for v in variants)
    bounds=source.get_bounding_box()
    x0,x1=float(bounds.min.x),float(bounds.max.x)
    y0,y1=float(bounds.min.y),float(bounds.max.y)
    top=float(bounds.max.z)
    assert abs((x1-x0)-POST_CM)<.02 and top>low and y1-y0>2*POST_CM
    geometry=Geometry()
    # Shared posts keep their unique existing instances; do not add posts to
    # individual bays, which would reintroduce overlaps at every seam.
    geometry.box(0,-1,(x0,y0,low),(x1,y0+POST_CM,top))
    geometry.box(0,-1,(x0,y1-POST_CM,low),(x1,y1,top))
    # A continuous top cross-tie, with no hole marks or diagonal interference.
    # Inset the tie ends by 0.02 cm so no coincident post/tie faces are authored.
    xc=(x0+x1)/2
    geometry.box(0,-1,(xc-1.25,y0+POST_CM+.02,top-9.25),
                 (xc+1.25,y1-POST_CM-.02,top-6.75))
    info={'kind':'joint','variants':variants,'minimum_z_cm':low,'top_slots':[],
          'triangles':2*len(geometry.faces),'post_top_cm':top}
    return geometry.mesh(),info


def floor_geometry(source,reference):
    """Read the real upper stack's render bounds, then close its small holes."""
    assert source.get_name()==reference['name']=='SM_GHS_Presentation_CargoMid'
    bases=[float(z)*100. for z in reference['pallet_base_z_m']]
    assert len(bases)==2 and abs(bases[0])<.001 and abs(bases[1]-98.80156)<.001
    base=bases[1]
    dynamic=read_lod(source,3)
    query=u.GeometryScript_MeshQueries
    groups={}
    for face in range(dynamic.get_triangle_count()):
        valid,*points=query.get_triangle_positions(dynamic,face)
        role,valid_role=u.GeometryScript_Materials.get_triangle_material_id(dynamic,face)
        assert valid and valid_role and role in (0,1,2)
        # The source seam LOD can span both loads; it is deliberately omitted
        # from the single-layer representation and is not a layer boundary.
        if role==2:
            continue
        if max(p.z for p in points)<base-.02:
            continue
        assert min(p.z for p in points)>=base-.02,('Face spans floor-stack layers',role,face)
        xyz=[(float(p.x),float(p.y),float(p.z)) for p in points]
        if role not in groups:
            groups[role]=[[min(p[i] for p in xyz) for i in range(3)],
                          [max(p[i] for p in xyz) for i in range(3)]]
        else:
            for axis in range(3):
                groups[role][0][axis]=min(groups[role][0][axis],*(p[axis] for p in xyz))
                groups[role][1][axis]=max(groups[role][1][axis],*(p[axis] for p in xyz))
    assert 0 in groups and 1 in groups
    # These are sanity checks on the existing rendered geometry, not invented
    # placement dimensions. The actual bounds below are used for construction.
    assert abs(groups[0][0][2]-base)<.1
    assert abs(groups[0][1][2]-(base+16.4))<.1
    assert groups[1][0][2]>=groups[0][1][2]-.05
    assert abs(groups[1][1][2]-(base+bases[1]-.3))<.2
    geometry=Geometry()
    solid=(.5,.05)  # Opaque sample of the existing floor inventory/pallet mask.
    geometry.box(0,solid,*groups[0])
    geometry.box(1,solid,*groups[1],omit=('bottom',))
    # Keep material slot 2 but omit its tiny package seams in this 2D proxy.
    info={'kind':'floor','minimum_z_cm':base,'top_slots':[],
          'floor_mask_uv':list(solid),'upper_base_cm':base,
          'source_upper_bounds_by_role':groups,'triangles':2*len(geometry.faces)}
    return geometry.mesh(),info


def validate(dynamic,info):
    query=u.GeometryScript_MeshQueries
    assert query.get_num_uv_sets(dynamic)==3
    assert dynamic.get_triangle_count()==info['triangles']
    assert 20 <= dynamic.get_triangle_count() < 800
    roles,slots=Counter(),{}
    rendered_bounds={}
    display_slots=info.get('display_slots',info['top_slots'])
    minimum=float('inf')
    for face in range(dynamic.get_triangle_count()):
        valid,*points=query.get_triangle_positions(dynamic,face)
        role,valid_role=u.GeometryScript_Materials.get_triangle_material_id(dynamic,face)
        assert valid and valid_role and role in (0,1,3,4)
        roles[role]+=1
        a,b,c,valid_uv=query.get_triangle_u_vs(dynamic,1,face)
        assert valid_uv and a.x==b.x==c.x and a.y==b.y==c.y
        if info['kind']=='floor':
            assert role in (0,1)
            assert abs(a.x-.5)<1.e-5 and abs(a.y-.05)<1.e-4
        else:
            assert a.y==0.
            index=int(round(a.x))
            assert abs(a.x-index)<1.e-5 and ((index==-1)==(role<3))
            if index>=0:
                assert index in display_slots
                slots.setdefault(index,set()).add(role)
                key=(index,role)
                xyz=[(float(p.x),float(p.y),float(p.z)) for p in points]
                if key not in rendered_bounds:
                    rendered_bounds[key]=[[min(p[i] for p in xyz) for i in range(3)],
                                          [max(p[i] for p in xyz) for i in range(3)]]
                else:
                    for axis in range(3):
                        rendered_bounds[key][0][axis]=min(rendered_bounds[key][0][axis],*(p[axis] for p in xyz))
                        rendered_bounds[key][1][axis]=max(rendered_bounds[key][1][axis],*(p[axis] for p in xyz))
        a,b,c,valid_uv=query.get_triangle_u_vs(dynamic,2,face)
        assert valid_uv and all(abs(v.x-1.)<1.e-5 and abs(v.y)<1.e-5 for v in (a,b,c))
        minimum=min(minimum,*(float(p.z) for p in points))
        assert all(p.z>=info['minimum_z_cm']-.02 for p in points)
        *normals,valid_normal=query.get_triangle_normals(dynamic,face)
        assert valid_normal
        # Winding must agree with Unreal's clockwise convention, including
        # side faces; this catches silently inverted gray deck surfaces.
        a,b,c=points
        normal=normals[-3]
        cross=(b-a).cross(c-a)
        assert cross.dot(normal)<-1.e-5
    assert set(slots)==set(display_slots)
    assert all(value=={3,4} for value in slots.values())
    for projection in info.get('projected_source_slots',[]):
        for role in (3,4):
            actual=rendered_bounds[projection['source_slot'],role]
            expected=projection['display_bounds_by_role'][str(role)]
            assert max(abs(a-b) for aa,bb in zip(actual,expected) for a,b in zip(aa,bb))<.02
    assert set(roles)=={'rack':{0,1,3,4},'joint':{0},'floor':{0,1}}[info['kind']]
    return {'triangles':dynamic.get_triangle_count(),'roles':dict(roles),
            'slots':sorted(slots),'minimum_vertex_z_cm':minimum}


def write_asset(root,source,dynamic,info):
    library=u.EditorAssetLibrary
    editor=u.get_editor_subsystem(u.StaticMeshEditorSubsystem)
    source_path=source.get_path_name().split('.')[0]
    digest=file_hash(root,source_path)
    target_path=DEST+'/'+source.get_name()
    if library.does_asset_exist(target_path):
        target=library.load_asset(target_path)
        assert library.get_metadata_tag(target,'GHS.MPRTop.Owner')==OWNER,target_path
        assert library.get_metadata_tag(target,'GHS.MPRTop.Source')==source_path,target_path
        assert library.get_metadata_tag(target,'GHS.MPRTop.SourceHash')==digest,target_path
    else:
        target=library.duplicate_asset(source_path,target_path)
        assert target
        # Mark the private duplicate immediately so an interrupted geometry
        # build can be retried without treating it as an unrelated asset.
        for key,value in {'Owner':OWNER,'Source':source_path,'SourceHash':digest}.items():
            library.set_metadata_tag(target,'GHS.MPRTop.'+key,value)
    signature=material_signature(source)
    assert len(signature)==(3 if info['kind']=='floor' else 7)
    target.set_editor_property('static_materials',list(source.static_materials))
    if target.get_num_lods()>1:
        assert editor.remove_lods(target)
    assert target.get_num_lods()==1
    options=u.GeometryScriptCopyMeshToAssetOptions(
        enable_recompute_normals=False,enable_recompute_tangents=True,
        replace_materials=False,clean_assigned_materials=False,
        generate_lightmap_u_vs=u.GeometryScriptGenerateLightmapUVOptions.DO_NOT_GENERATE_LIGHTMAP_U_VS)
    _,outcome=u.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
        dynamic,target,options,u.GeometryScriptMeshWriteLOD(lod_index=0),use_section_materials=False)
    assert outcome==u.GeometryScriptOutcomePins.SUCCESS
    reduction=editor.get_lod_reduction_settings(target,0)
    reduction.percent_triangles=reduction.percent_vertices=1.
    reduction.base_lod_model=0
    editor.set_lod_reduction_settings(target,0,reduction)
    build=editor.get_lod_build_settings(target,0)
    build.recompute_normals=False
    build.use_full_precision_u_vs=True
    build.generate_lightmap_u_vs=False
    editor.set_lod_build_settings(target,0,build)
    assert editor.set_lod_screen_sizes(target,[1.])
    target.set_editor_property('allow_cpu_access',True)
    bounds=preserve_collision_and_bounds(target,source)
    assert target.get_name()==source.get_name() and material_signature(target)==signature
    check=validate(read_lod(target,0),info)
    for key,value in {'Owner':OWNER,'Source':source_path,'SourceHash':digest,
                      'TopSlots':json.dumps(info['top_slots']),
                      'DisplaySlots':json.dumps(info.get('display_slots',info['top_slots']))}.items():
        library.set_metadata_tag(target,'GHS.MPRTop.'+key,value)
    assert library.save_loaded_asset(target,only_if_is_dirty=False)
    assert file_hash(root,source_path)==digest
    return {'source':source_path,'simple':target_path,'source_sha256':digest,
            'geometry':info,'validation':check,'bounds':bounds,'material_slots':signature}


def main():
    assert not u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world(),'Stop PIE before building.'
    root=Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
    manifest_path=root/'Content/GHSTwinUI/data/plan-proxy.json'
    manifest_bytes=manifest_path.read_bytes()
    manifest=json.loads(manifest_bytes)
    original=deepcopy(manifest)
    definitions={m['name']:m for m in json.loads((root/'Content/GHSTwinUI/data/storage-capacity.json').read_bytes())['meshes']}
    cad=json.loads((root/'SourceAssets/GHS/CAD24/racks.json').read_bytes())
    joints=json.loads((root/'Content/GHSTwinUI/data/ghs-rack-joints.json').read_bytes())
    specs=cad['catalog']
    top_by_variant={v:top_storage(definitions['SM_GHS_V2Rack_CAD24_'+v+'_Capacity'])[0] for v in VARIANTS}
    jobs=[(SOURCE+'/SM_GHS_V2Rack_CAD24_'+v+'_Capacity',v) for v in VARIANTS]
    jobs.extend((joints['root'].rstrip('/')+'/'+j['mesh'],None) for j in joints['joints'])
    jobs.append((FLOOR_SOURCE,None))
    assert len(jobs)==35 and len({p for p,_ in jobs})==35
    hashes={p:file_hash(root,p) for p,_ in jobs}
    dirty={p.get_path_name() for p in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()}
    assert not set(hashes).intersection(dirty),'Source meshes have unsaved changes.'
    rows=[]
    for path,variant in jobs:
        source=u.load_asset(path)
        assert isinstance(source,u.StaticMesh) and source.get_num_lods()==4
        if path==FLOOR_SOURCE:
            dynamic,info=floor_geometry(source,definitions[source.get_name()])
        elif variant:
            placement=next(r for r in cad['racks'] if r['variant']==variant)
            assert all((r['physical_span_m'],r['physical_depth_m'])==
                       (placement['physical_span_m'],placement['physical_depth_m'])
                       for r in cad['racks'] if r['variant']==variant)
            dynamic,info=rack_geometry(source,variant,specs[variant],placement,definitions[source.get_name()])
        else:
            dynamic,info=joint_geometry(source,specs,top_by_variant)
        validate(dynamic,info)
        rows.append(write_asset(root,source,dynamic,info))
        u.log('MPR_TOP_PLAN_BUILT '+source.get_name())
    changes={row['source']:row['simple'] for row in rows}
    for row in manifest['meshes']:
        if row['source'] in changes:
            row['simple']=changes[row['source']]
            row['alwaysSimple']=True
    assert len([r for r in manifest['meshes'] if r.get('alwaysSimple')])==35
    assert all(file_hash(root,p)==digest for p,digest in hashes.items())
    for before,after in zip(original['meshes'],manifest['meshes']):
        if before['source'] not in changes:
            assert before==after,'Unrelated proxy changed.'
        else:
            assert {k:v for k,v in before.items() if k not in ('simple','alwaysSimple')}=={
                k:v for k,v in after.items() if k not in ('simple','alwaysSimple')}
    assert manifest['materials']==original['materials']
    assert manifest_path.read_bytes()==manifest_bytes,'Manifest changed concurrently.'
    manifest_path.write_text(json.dumps(manifest,indent=2)+'\n',encoding='utf8')
    output=root/'Saved/GHSPlanProxy/mpr-top/build.json'
    output.parent.mkdir(parents=True,exist_ok=True)
    result={'owner':OWNER,'success':True,'source_mpr_recipe':'Tools/MPRWarehouse/build_mpr_cad_racks_20261112.py',
            'source_mpr_recipe_sha256':hashlib.sha256((root/'Tools/MPRWarehouse/build_mpr_cad_racks_20261112.py').read_bytes()).hexdigest(),
            'rack_variants':8,'joint_variants':26,'floor_variants':1,'rows':rows}
    output.write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf8')
    u.log('MPR_TOP_PLAN_COMPLETE '+str(output))
    return result
