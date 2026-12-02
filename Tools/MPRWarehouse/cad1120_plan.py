"""Resolve a reviewed CAD delta against current HISM transforms, never stale indices."""
from collections import defaultdict
from copy import deepcopy
from pathlib import Path
import math
import apply_mpr_conveyor_repair as old
import mpr_scene_patch_guard as io

ROOT=Path(__file__).resolve().parents[2]
SRC=ROOT/'SourceAssets/MPR/cad_revision_1120'
DEST='/Game/MPRWarehouse/CAD1120/Meshes'

def same(a,b):
    return (max(abs(x-y) for x,y in zip(a['translation_cm'],b['translation_cm']))<.02 and
        max(abs(x-y) for x,y in zip(a['scale'],b['scale']))<.00001 and
        abs(abs(sum(x*y for x,y in zip(a['rotation_xyzw'],b['rotation_xyzw'])))-1)<.00001)

def prepare(before):
    entries=[];names=defaultdict(set);actors={a['guid']:a for a in before['actors']}
    for a in before['actors']:
        for c in a['components']:
            if c.get('mesh'):
                names[c['mesh'].split('.')[-1]].add(c['mesh'])
            if 'instance_transforms' in c:
                for i,tr in enumerate(c['instance_transforms']):
                    entries.append(dict(guid=a['guid'],component=c['name'],index=i,mesh=c.get('mesh'),transform=tr))
    junctions=io.read(SRC/'sf_junction_meshes.json')['meshes']
    for r in junctions:names[r['name']]={DEST+'/'+r['name']+'.'+r['name']}
    def resolve(name):
        if name.startswith('/Game/'):return name if '.' in name else name+'.'+name.rsplit('/',1)[-1]
        assert len(names[name])==1,('Mesh resolution',name,names[name])
        return next(iter(names[name]))
    changes={};additions=[];selected=set();events=[]
    def match(mesh,tr,guid=None):
        ms=[e for e in entries if e['mesh']==mesh and (guid is None or e['guid']==guid) and same(e['transform'],tr)]
        assert len(ms)==1,('Expected exactly one current instance',mesh,tr,len(ms))
        return ms[0]
    def change(e,reason,new=None):
        key=(e['guid'],e['component']);tag=(*key,e['index'])
        assert tag not in selected,('Duplicate target',tag)
        selected.add(tag)
        if key not in changes:
            c=next(c for c in actors[e['guid']]['components'] if c['name']==e['component'])
            assert c.get('num_custom_data_floats',0)==0
            changes[key]=dict(guid=e['guid'],component=e['component'],mesh=e['mesh'],
                before=deepcopy(c['instance_transforms']),updates={},removals=[])
        if new is None:changes[key]['removals'].append(e['index'])
        else:changes[key]['updates'][str(e['index'])]=new
        events.append(dict(reason=reason,guid=e['guid'],component=e['component'],index=e['index'],old=e['transform'],new=new))
    def add(mesh,tr,folder,handles):additions.append(dict(mesh=resolve(mesh),transform=tr,folder=folder,source_handles=handles))
    operations=io.read(SRC/'operations_patch.json')
    assert len(operations['removals'])==286 and len(operations['additions'])==449
    for row in operations['removals']:change(match(resolve(row['mesh']),old.pose(row)), 'operations:'+','.join(row['source_handles']))
    for row in operations['additions']:add(row['mesh'],old.pose(row),'MPR/Operations',row['source_handles'])
    racks=io.read(SRC/'rack_patch.json')
    assert len(racks['replacements'])==12
    for row in racks['replacements']:
        e=match(row['old_mesh'],row['transform'],row['actor_guid'])
        change(e,'rack-family:'+row['source_handle'])
        add(row['new_mesh'],e['transform'],'MPR/Storage/Racks',[row['source_handle']])
    for row in racks.get('additions',[]):add(row['new_mesh'],row['transform'],'MPR/Storage/Racks',[row['source_handle']])
    moves=io.read(SRC/'moves_patch.json')
    intake=[e for e in entries if e['mesh'] and e['mesh'].split('.')[-1]==moves['connected_intake']['mesh_name']]
    assert len(intake)==1
    tr=deepcopy(intake[0]['transform']);tr['translation_cm'][0]-=396.24
    change(intake[0],'intake:2D457E',tr)
    pallet_template=None
    for row in moves['pallets']:
        x,y=row['before_center_m']
        es=[e for e in entries if e['mesh'] and e['mesh'].endswith('.SM_GHS_Presentation_CargoLow') and
            abs(e['transform']['translation_cm'][0]-x*100)<.02 and abs(e['transform']['translation_cm'][1]+y*100)<.02]
        assert len(es)==1,(row,es)
        e=es[0];pallet_template=e
        tr=deepcopy(e['transform']);tr['translation_cm'][0]-=396.24
        change(e,'pallet:'+row['source_handle'],tr)
    for row in moves['new_pallets']:
        tr=deepcopy(pallet_template['transform']);x,y=row['geometry']['center_m'];tr['translation_cm']=[x*100,-y*100,0.]
        add(pallet_template['mesh'],tr,'MPR/Storage/Floor',[row['source_handle']])
    feed=moves['supply_belt'];feed_name=feed['old_pose']['mesh']
    feed_path='/Game/MPRWarehouse/ConveyorAudit20261107/Meshes/'+feed_name+'.'+feed_name
    assert (ROOT/('Content/'+feed_path.split('.')[0].removeprefix('/Game/')+'.uasset')).exists()
    existing_feeds=[e for e in entries if e['mesh']==feed_path]
    assert len(existing_feeds)<=1
    tr=deepcopy(existing_feeds[0]['transform'] if existing_feeds else old.pose(feed['old_pose']))
    x,y=feed['new_geometry']['center_m'];tr['translation_cm']=[x*100,-y*100,0.]
    th=math.radians(-feed['new_native_mesh_yaw_cad_deg'])/2;tr['rotation_xyzw']=[0.,0.,math.sin(th),math.cos(th)]
    if existing_feeds:change(existing_feeds[0],'supply:2E7F10',tr)
    else:add(feed_path,tr,'MPR/Operations',['2E7F10'])
    for c in changes.values():
        c['after']=[c['updates'].get(str(i),tr) for i,tr in enumerate(c['before']) if i not in c['removals']]
    groups=defaultdict(list)
    for row in additions:groups[(row['folder'],row['mesh'])].append(row)
    result=dict(baseline_sha256=before['map_file_sha256'],components=list(changes.values()),events=events,
        additions=[dict(folder=k[0],mesh=k[1],instances=v) for k,v in groups.items()],
        import_meshes=junctions,
        counts=dict(operation_removed=286,operation_added=449,rack_type_changed=12,new_racks=len(racks.get('additions',[])),
            pending_racks=len(racks.get('pending_additions',[])),moved_instances=6+len(existing_feeds),new_pallets=4,
            restored_supply_belt=int(not existing_feeds),
            modified_actors=len({e['guid'] for e in events}),new_groups=len(groups)))
    assert not any(actors[c['guid']]['label']=='MPR_SorterSimulation' for c in changes.values())
    return result

if __name__=='__main__':
    out=ROOT/'Saved/MPR/cad_revision_1120/application'
    result=prepare(io.read(out/'before.json.gz'))
    io.write(SRC/'application_plan.json',result)
    print('CAD1120_PLAN_VALIDATED',result['counts'])
