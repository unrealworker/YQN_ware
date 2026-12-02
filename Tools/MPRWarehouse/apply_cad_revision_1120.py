"""Scoped 1120 CAD update in the existing MPR level; audit/apply/reload modes."""
from pathlib import Path
import sys
import json
from copy import deepcopy
import hashlib

ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(Path(__file__).parent))
import rebuild_preservation as guard
import mpr_scene_patch_guard as patch
from apply_conveyor_connection_20261113 import signatures
import apply_mpr_conveyor_repair as helper
import cad1120_plan

MAP='/Game/Maps/MPR_CAD_Warehouse_B50B57'
OUT=ROOT/'Saved/MPR/cad_revision_1120/application'
SRC=ROOT/'SourceAssets/MPR/cad_revision_1120'

def audit(u):
    before=guard.capture(u,ROOT,MAP)
    guard.assert_clean(before)
    patch.write(OUT/'before.json.gz',before)
    patch.write(OUT/'before_signatures.json',signatures(before))
    patch.write(OUT/'audit.json',dict(success=True,map_sha256=before['map_file_sha256'],
        actors=len(before['actors'])))
    print('CAD1120_AUDIT_OK',len(before['actors']))

def import_private(u,rows):
    imported=[]
    template=u.load_asset('/Game/MPRWarehouse/ConveyorRepair20261106/Meshes/SM_MPR_CADFeedBelt')
    roles={str(s.get_editor_property('imported_material_slot_name')).removeprefix('M_Zcool_'):s.material_interface for s in template.static_materials}
    for row in rows:
        path=cad1120_plan.DEST+'/'+row['name']
        assert not u.EditorAssetLibrary.does_asset_exist(path),'Already imported; inspect before retry '+path
        source=(ROOT/row['fbx']).resolve();assert source.is_relative_to(SRC.resolve())
        assert guard.sha(source)==row['sha256']
        task=u.AssetImportTask();task.filename=str(source);task.destination_path=cad1120_plan.DEST
        task.destination_name=row['name'];task.automated=True;task.save=False
        opts=u.FbxImportUI();opts.import_mesh=True;opts.import_as_skeletal=False
        opts.import_materials=False;opts.import_textures=False;opts.import_animations=False
        opts.mesh_type_to_import=u.FBXImportType.FBXIT_STATIC_MESH;opts.automated_import_should_detect_type=False
        data=opts.static_mesh_import_data;data.combine_meshes=True;data.auto_generate_collision=False
        data.generate_lightmap_u_vs=False;data.convert_scene=True;data.convert_scene_unit=True
        data.force_front_x_axis=False;data.normal_import_method=u.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS
        task.options=opts;task.factory=u.FbxFactory()
        u.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
        mesh=u.load_asset(path);assert mesh
        slots=mesh.static_materials
        assert len(slots)==len(row['material_roles'])
        for i,s in enumerate(slots):
            role=str(s.get_editor_property('imported_material_slot_name')).removeprefix('M_Zcool_')
            assert role in row['material_roles'] and role in roles,(role,list(roles))
            s.material_interface=roles[role];slots[i]=s
        mesh.set_editor_property('static_materials',slots)
        b=mesh.get_bounds();actual=[[b.origin.x-b.box_extent.x,b.origin.x+b.box_extent.x],
            [b.origin.y-b.box_extent.y,b.origin.y+b.box_extent.y],[b.origin.z-b.box_extent.z,b.origin.z+b.box_extent.z]]
        xyz=row['bounds_m'];expected=[[v*100 for v in xyz[0]],[-xyz[1][1]*100,-xyz[1][0]*100],[v*100 for v in xyz[2]]]
        assert max(abs(a-b) for aa,bb in zip(actual,expected) for a,b in zip(aa,bb))<.1,(row['name'],actual,expected)
        imported.append(mesh)
    return imported

def check_expected(before,after,plan,created):
    actual={a['guid']:a for a in after['actors']}
    expected={a['guid']:deepcopy(a) for a in before['actors']}
    for change in plan['components']:
        a=expected[change['guid']]
        a['tags']=helper.updated_tags(a['tags'],len(change['after']))
        c=next(c for c in a['components'] if c['name']==change['component'])
        c['instance_transforms']=change['after'];c['instance_count']=len(change['after'])
    assert set(actual)==set(expected)|set(created),'Unexpected actor creation/deletion'
    for guid,a in expected.items():
        diff=patch.differences(patch.normalize(a,commandlet_compat=True),patch.normalize(actual[guid],commandlet_compat=True))
        assert not diff,(a['label'],diff[:6])
    for guid,row in created.items():
        a=actual[guid];assert a['folder']==row['folder'] and a['label']==row['label']
        cs=[c for c in a['components'] if 'instance_transforms' in c];assert len(cs)==1
        c=cs[0];assert c['mesh']==row['mesh'] and c['instance_count']==len(row['transforms'])
        assert not helper.pose_differences(c['instance_transforms'],row['transforms'])
        assert not a['tick_enabled'] and not a['collision_enabled']
    assert before['world_settings']==after['world_settings']

def apply(u):
    assert not (OUT/'apply.json').exists(),'Already applied; use verify'
    before=guard.capture(u,ROOT,MAP);guard.assert_clean(before)
    baseline=patch.read(OUT/'before.json.gz')
    assert before['map_file_sha256']==baseline['map_file_sha256'] and signatures(before)==signatures(baseline),'Map changed since audit'
    plan=cad1120_plan.prepare(before)
    assert plan==patch.read(SRC/'application_plan.json'),'Plan changed; regenerate and review'
    sub=u.get_editor_subsystem(u.EditorActorSubsystem)
    actors={u.GuidLibrary.conv_guid_to_string(a.get_editor_property('actor_guid')):a for a in sub.get_all_level_actors()}
    oldrows={a['guid']:a for a in before['actors']}
    # Keep a small recoverable map copy until all reload/runtime checks finish.
    import shutil
    shutil.copy2(ROOT/'Content/Maps/MPR_CAD_Warehouse_B50B57.umap',OUT/'before_map.umap')
    meshes=import_private(u,plan['import_meshes'])
    created={}
    with u.ScopedEditorTransaction('按1120版CAD更新MPR货架和作业设备'):
        for change in plan['components']:
            a=actors[change['guid']];props=helper.render_properties(u,a)
            original=next(c for c in oldrows[change['guid']]['components'] if c['name']==change['component'])
            materials=[u.load_asset(p) for p in original['materials']]
            tags=helper.updated_tags(oldrows[change['guid']]['tags'],len(change['after']))
            helper.fill(u,a,change['mesh'],change['after'],tags,props)
            component=a.get_component_by_class(u.HierarchicalInstancedStaticMeshComponent)
            for i,mat in enumerate(materials):component.set_material(i,mat)
        bp=u.load_asset(helper.BP)
        for group in plan['additions']:
            source=next(a for a in before['actors'] if a['folder']==group['folder'] and any(c.get('instance_transforms') and c.get('num_custom_data_floats',0)==0 for c in a['components']))
            props=helper.render_properties(u,actors[source['guid']])
            key=hashlib.sha256((group['folder']+'|'+group['mesh']).encode()).hexdigest()[:8]
            label='MPR_CAD1120_'+group['mesh'].split('.')[-1]+'_'+key
            a=sub.spawn_actor_from_class(bp.generated_class(),u.Vector())
            a.set_actor_label(label);a.set_folder_path(group['folder']);a.set_actor_tick_enabled(False);a.set_actor_enable_collision(False)
            trs=[r['transform'] for r in group['instances']]
            helper.fill(u,a,group['mesh'],trs,['MPRWarehouse','mpr-cad-scene-v1','CAD1120','InstanceCount='+str(len(trs))],props)
            guid=u.GuidLibrary.conv_guid_to_string(a.get_editor_property('actor_guid'))
            created[guid]=dict(label=label,folder=group['folder'],mesh=group['mesh'],transforms=trs,
                source_handles=[r['source_handles'] for r in group['instances']])
    after=guard.capture(u,ROOT,MAP)
    check_expected(before,after,plan,created)
    assert guard.sha(ROOT/'Content/Maps/MPR_CAD_Warehouse_B50B57.umap')==before['map_file_sha256']
    for mesh in meshes:assert u.EditorAssetLibrary.save_loaded_asset(mesh,only_if_is_dirty=False)
    assert u.get_editor_subsystem(u.LevelEditorSubsystem).save_current_level()
    after=guard.capture(u,ROOT,MAP);guard.assert_clean(after);check_expected(before,after,plan,created)
    patch.write(OUT/'after.json.gz',after)
    patch.write(OUT/'created.json',created)
    patch.write(OUT/'contract.json',dict(map_sha256=after['map_file_sha256'],actors=signatures(after),world_settings=after['world_settings']))
    report=dict(success=True,before_sha256=before['map_file_sha256'],after_sha256=after['map_file_sha256'],
        counts=plan['counts'],unmodified_actors=len(before['actors'])-plan['counts']['modified_actors'],
        imported_meshes=[m.get_path_name() for m in meshes],simulator_and_cameras_preserved=True)
    patch.write(OUT/'apply.json',report);patch.write(SRC/'apply_report.json',report)
    print('CAD1120_APPLY_OK',report)

def verify(u):
    state=guard.capture(u,ROOT,MAP);guard.assert_clean(state)
    contract=patch.read(OUT/'contract.json')
    assert state['map_file_sha256']==contract['map_sha256']
    assert signatures(state)==contract['actors'],'Reload differs from saved scene'
    assert state['world_settings']==contract['world_settings']
    report=dict(success=True,map_sha256=state['map_file_sha256'],actors_checked=len(state['actors']),independent_reload=True)
    patch.write(OUT/'reload.json',report);patch.write(SRC/'reload_report.json',report)
    print('CAD1120_RELOAD_OK',len(state['actors']))

def main():
    import unreal as u
    cmd=u.SystemLibrary.get_command_line().lower()
    assert '-own' in cmd and '-run=pythonscript' in cmd
    assert u.EditorLoadingAndSavingUtils.load_map(MAP)
    if '-cad1120audit' in cmd:audit(u)
    elif '-cad1120apply' in cmd:apply(u)
    elif '-cad1120verify' in cmd:verify(u)
    else:raise RuntimeError('Select -CAD1120Audit/-CAD1120Apply/-CAD1120Verify')

if __name__=='__main__':main()
