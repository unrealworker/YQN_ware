"""Apply the 1130 five-level frame correction in the existing MPR level."""
from collections import Counter, defaultdict
from pathlib import Path
import shutil
import sys

import unreal as ue

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).parent))
import rebuild_preservation as guard
import mpr_scene_patch_guard as patch
from apply_conveyor_connection_20261113 import signatures
from apply_mpr_conveyor_repair import render_properties, updated_tags

MAP = '/Game/Maps/MPR_CAD_Warehouse_B50B57'
MAP_FILE = ROOT / 'Content/Maps/MPR_CAD_Warehouse_B50B57.umap'
SOURCES = ROOT / 'SourceAssets/MPR'
OUT = ROOT / 'Saved/MPRRackSyncQA/1130'


def pose_key(transform):
    t, r, s = transform.translation, transform.rotation.rotator(), transform.scale3d
    return (tuple(round(v, 2) for v in (t.x, t.y, t.z)),
            tuple(round(v, 3) for v in (r.roll, r.pitch, r.yaw)),
            tuple(round(v, 4) for v in (s.x, s.y, s.z)))


def rack_inventory(actors):
    frames = Counter()
    for actor in actors:
        for c in actor.get_components_by_class(ue.HierarchicalInstancedStaticMeshComponent):
            mesh = c.get_editor_property('static_mesh')
            if mesh and mesh.get_name().startswith('SM_MPR_CADRack_'):
                for i in range(c.get_instance_count()):
                    frames[(mesh.get_path_name(), pose_key(c.get_instance_transform(i, True)))] += 1
    return frames


def main():
    cmd = ue.SystemLibrary.get_command_line().lower()
    assert '-run=pythonscript' in cmd
    assert ue.EditorLoadingAndSavingUtils.load_map(MAP)
    state = guard.capture(ue, ROOT, MAP)
    guard.assert_clean(state)
    OUT.mkdir(parents=True, exist_ok=True)
    if '-mpr1130apply' not in cmd:
        expected = patch.read(OUT / 'contract.json')
        assert state['map_file_sha256'] == expected['sha256']
        assert signatures(state) == expected['actors']
        assert state['world_settings'] == expected['worldSettings']
        patch.write(OUT / 'reload.json', dict(success=True, actorCount=len(state['actors']), frames=expected['count']))
        print('MPR_1130_FRAMES_RELOAD_OK', expected['count'])
        return

    delta = patch.read(SOURCES / 'cad_revision_1130/inventory_frame_changes.json')
    rows = patch.read(SOURCES / 'rack_clearance_20261112/placement_plan.json')['instances']
    wanted = set(delta['handles'])
    old, new = delta['oldMesh'], delta['newMesh']
    old_asset, new_asset = ue.load_asset(old), ue.load_asset(new)
    assert old_asset and new_asset
    def roles(m):
        return [str(slot.get_editor_property('imported_material_slot_name')) for slot in m.static_materials]
    assert roles(old_asset) == roles(new_asset)
    targets = defaultdict(dict)
    for row in rows:
        if row['source_handle'] in wanted:
            assert row['mesh'] == old
            group = targets[row['actor_guid']]
            pose = row['proposed_transform']
            xyz = tuple(round(v, 1) for v in pose['translation_cm'])
            assert xyz not in group
            group[xyz] = (row['source_handle'], pose)
    assert sum(map(len, targets.values())) == len(wanted) == 622

    subsystem = ue.get_editor_subsystem(ue.EditorActorSubsystem)
    actor_list = subsystem.get_all_level_actors()
    actors = {ue.GuidLibrary.conv_guid_to_string(a.get_editor_property('actor_guid')): a for a in actor_list}
    expected_geometry = rack_inventory(actor_list)
    expected_actors = signatures(state)
    source_hash = state['map_file_sha256']
    jobs = []
    for guid, points in targets.items():
        actor = actors[guid]
        c = actor.get_component_by_class(ue.HierarchicalInstancedStaticMeshComponent)
        assert c.get_editor_property('static_mesh') == old_asset
        assert c.get_editor_property('num_custom_data_floats') == 0
        keep, replaced, matched = [], [], set()
        for i in range(c.get_instance_count()):
            t = c.get_instance_transform(i, True)
            xyz, _, _ = pose_key(t)
            raw = t.translation
            key = tuple(round(v, 1) for v in (raw.x,raw.y,raw.z))
            if key not in points:
                keep.append(t)
                continue
            handle, pose = points[key]
            q = t.rotation
            dot = sum(a*b for a,b in zip((q.x,q.y,q.z,q.w),pose['rotation_xyzw']))
            assert abs(abs(dot)-1)<1e-5 and pose_key(t)[2] == (1, 1, 1)
            assert all(abs(a-b)<.1 for a,b in zip(xyz,pose['translation_cm']))
            assert handle not in matched
            matched.add(handle)
            replaced.append(t)
            expected_geometry[old,pose_key(t)] -= 1
            expected_geometry[new,pose_key(t)] += 1
        assert matched == {p[0] for p in points.values()}, (guid, len(matched), len(points))
        jobs.append((actor, keep, replaced, list(c.get_editor_property('override_materials')), list(actor.tags)))
    assert not (OUT / 'contract.json').exists(), 'Map already corrected. Use reload verification.'
    shutil.copy2(MAP_FILE, OUT / 'before.umap')
    children = []
    for actor, keep, replaced, materials, tags in jobs:
        destination = actor
        if keep:
            destination = subsystem.spawn_actor_from_class(
                actor.get_class(), actor.get_actor_location(), actor.get_actor_rotation())
            assert destination
            destination.set_actor_scale3d(actor.get_actor_scale3d())
            destination.set_folder_path(actor.get_folder_path())
            destination.set_actor_label(actor.get_actor_label() + '_F5_1130')
            destination.set_actor_tick_enabled(actor.is_actor_tick_enabled())
            destination.set_actor_enable_collision(actor.get_actor_enable_collision())
            children.append(ue.GuidLibrary.conv_guid_to_string(destination.get_editor_property('actor_guid')))
        for a, mesh, transforms in ((actor, old_asset, keep), (destination, new_asset, replaced)):
            if not transforms:
                continue
            a.modify()
            a.tags = updated_tags(tags, len(transforms))
            c = a.get_component_by_class(ue.HierarchicalInstancedStaticMeshComponent)
            if a is not actor:
                for name, value in render_properties(ue, actor).items():
                    c.set_editor_property(name, value)
                    c = a.get_component_by_class(ue.HierarchicalInstancedStaticMeshComponent)
            c.modify()
            c.set_static_mesh(mesh)
            c.set_editor_property('override_materials', materials)
            c = a.get_component_by_class(ue.HierarchicalInstancedStaticMeshComponent)
            c.clear_instances()
            c.add_instances(transforms, True, True, False)
            assert c.get_instance_count() == len(transforms)
    current = guard.capture(ue, ROOT, MAP)
    actual = signatures(current)
    assert current['world_settings'] == state['world_settings']
    assert set(actual) == set(expected_actors) | set(children)
    assert all(actual[g] == v for g, v in expected_actors.items() if g not in targets)
    assert rack_inventory(subsystem.get_all_level_actors()) == expected_geometry
    assert guard.sha(MAP_FILE) == source_hash, 'Map changed during conversion'
    assert ue.get_editor_subsystem(ue.LevelEditorSubsystem).save_current_level()
    patch.write(OUT / 'contract.json', dict(sha256=guard.sha(MAP_FILE), actors=actual,
                                            worldSettings=current['world_settings'], count=len(wanted)))
    print('MPR_1130_FRAMES_APPLIED', len(wanted), 'splitGroups', len(children))


if __name__ == '__main__':
    main()
