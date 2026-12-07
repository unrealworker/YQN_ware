"""Apply/verify parking-only line coverage; never modifies a level or component.

Run parking_marking_sources.py in Blender, then this editor script with
-ParkingPrepare (audit), -ParkingApply (install), or -ParkingVerify (fresh reload).
The two original mesh packages are backed up beneath Saved/GHSParkingCoverage.
"""
from collections import Counter
import json
from pathlib import Path
import shutil
import sys
import unreal

ROOT = Path(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())).resolve()
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / 'Scripts/ghs'))
from parking_marking_geometry import select_faces
import apply_road_marking_coverage as roads
import road_marking_material

OUT = ROOT / 'Saved/GHSParkingCoverage'
OWNER = 'GHS.ParkingCoverage'
VERSION = '1'
SLOT = 'GHSParkingRibbon'
PARK = '/Game/GHSZcoolSmartFactory/Park/'
TARGETS = [PARK + 'Meshes/SM_GHSPark_Markings', '/Game/GHSOrderReplay/Parking/SM_ReplayNoCars_Markings']
MATERIAL = '/Game/GHSZcoolSmartFactory/VisualPolish/M_ParkingCoverage_White'
LIB = unreal.EditorAssetLibrary
SM = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)


def material_slots(mesh):
    return [dict(slot=str(m.material_slot_name), material=m.material_interface.get_path_name() if m.material_interface else None)
            for m in mesh.get_editor_property('static_materials')]


def mesh_sections(mesh):
    slots = material_slots(mesh)
    sections = Counter()
    geometry = []
    for index in range(mesh.get_num_sections(0)):
        vertices, indices, *_ = unreal.ProceduralMeshLibrary.get_section_from_static_mesh(mesh, 0, index)
        slot = SM.get_lod_material_slot(mesh, 0, index)
        sections[slots[slot]['slot']] += len(indices) // 3
        geometry.append(([list(v.to_tuple()) for v in vertices], list(indices)))
    return dict(sections), geometry


def validate_existing_roads(mesh):
    """The strict installed path verifies exact original road faces and every UV1."""
    manifest = roads.OUT / (mesh.get_name() + '.json')
    assert manifest.exists(), 'Regenerate the existing road receipt before parking installation: ' + str(manifest)
    receipt = json.loads(manifest.read_bytes())
    slots = material_slots(mesh)
    road = [s for s in slots if s['slot'] == 'GHSRoadRibbon']
    assert len(road) == 1
    assert unreal.GHSRoadMarkingEditorLibrary.apply_road_ribbon_uv(
        mesh, str(manifest), LIB.load_asset(road[0]['material']), receipt['uv_channel'])


def map_disk_hashes():
    # Building a referenced mesh may dirty a loaded level without changing its data.
    # Check every project map on disk; this tool never saves a map package.
    return {str(p.relative_to(ROOT)): roads.sha(p) for p in sorted((ROOT / 'Content').rglob('*.umap'))}


def main():
    arguments = unreal.SystemLibrary.get_command_line().lower().split()
    apply = '-parkingapply' in arguments
    verify = '-parkingverify' in arguments
    assert apply or verify or '-parkingprepare' in arguments
    OUT.mkdir(parents=True, exist_ok=True)
    backup = OUT / 'Before'
    backup.mkdir(exist_ok=True)
    quads = json.loads((OUT / 'parking-source-quads.json').read_bytes())
    assert len(quads) == 330
    results = {}
    channels = set()
    prepared = []
    dirty_before = sorted(p.get_path_name() for p in unreal.EditorLoadingAndSavingUtils.get_dirty_map_packages())
    map_hashes_before = map_disk_hashes()
    for path in TARGETS:
        print('PARKING_PREFLIGHT_LOAD', path, flush=True)
        mesh = LIB.load_asset(path)
        assert mesh and SM.get_lod_count(mesh) == 1
        assert path not in {p.get_path_name() for p in unreal.EditorLoadingAndSavingUtils.get_dirty_content_packages()}, 'Unsaved asset: ' + path
        installed = LIB.get_metadata_tag(mesh, OWNER)
        assert not installed or installed == VERSION
        print('PARKING_PREFLIGHT_GEOMETRY', mesh.get_name(), flush=True)
        state = roads.geometry(mesh)
        print('PARKING_PREFLIGHT_SECTIONS', mesh.get_name(), flush=True)
        sections, geometry = mesh_sections(mesh)
        print('PARKING_PREFLIGHT_MATCH', mesh.get_name(), flush=True)
        faces, audit = select_faces(geometry, quads)
        assert audit['matched_triangles'] == 660
        print('PARKING_PREFLIGHT_UVS', mesh.get_name(), flush=True)
        channel = SM.get_num_uv_channels(mesh, 0) - (1 if installed else 0)
        channels.add(channel)
        assert len(channels) == 1, 'Parking materials require the same UV channel in both meshes'
        before_path = backup / (mesh.get_name() + '.json')
        if not before_path.exists():
            assert not installed and not verify
            before = dict(geometry=state, sections=sections, materials=material_slots(mesh), uv_channels=channel,
                          sha256=roads.sha(roads.package(path)))
            before_path.write_text(json.dumps(before, indent=2), encoding='utf-8')
            shutil.copy2(roads.package(path), backup / roads.package(path).name)
        before = json.loads(before_path.read_bytes())
        assert state == before['geometry'], 'Geometry, normal, UV0 or collision changed: ' + path
        assert channel == before['uv_channels']
        assert material_slots(mesh)[:len(before['materials'])] == before['materials'], 'Original material slots changed'
        assert sections['GHSRoadRibbon'] == before['sections']['GHSRoadRibbon'], 'Existing roads were modified'
        print('PARKING_PREFLIGHT_ROAD_VERIFY', mesh.get_name(), flush=True)
        validate_existing_roads(mesh)
        receipt = dict(mesh=mesh.get_name(), triangles=faces, uv_channel=channel, **audit)
        manifest = OUT / (mesh.get_name() + '.json')
        manifest.write_text(json.dumps(receipt, separators=(',', ':')), encoding='utf-8')
        prepared.append((path, mesh, installed, state, sections, audit, channel, before, manifest))

    # No material/mesh mutation until every target has passed the same preflight.
    print('PARKING_PREFLIGHT_COMPLETE', len(prepared), flush=True)
    mat = None
    if apply:
        print('PARKING_MATERIAL_BUILD', MATERIAL, flush=True)
        mat = road_marking_material.build(PARK + 'Materials/M_GHSPark_Markings', MATERIAL,
            next(iter(channels)), VERSION, OWNER, road_source=PARK + 'Materials/M_GHSPark_Roads')
    for path, mesh, installed, state, sections, audit, channel, before, manifest in prepared:
        if apply:
            print('PARKING_MESH_APPLY', mesh.get_name(), flush=True)
            assert unreal.GHSRoadMarkingEditorLibrary.apply_parking_ribbon_uv(mesh, str(manifest), mat, channel)
            assert roads.geometry(mesh) == before['geometry'], 'Parking install changed geometry'
            if not installed:
                LIB.set_metadata_tag(mesh, OWNER, VERSION)
                assert LIB.save_loaded_asset(mesh, only_if_is_dirty=False)
        if apply or verify:
            assert LIB.get_metadata_tag(mesh, OWNER) == VERSION
            slots = material_slots(mesh)
            assert slots[:-1] == before['materials'] and slots[-1]['slot'] == SLOT
            assert slots[-1]['material'] == MATERIAL + '.' + MATERIAL.rsplit('/', 1)[1]
            mat = LIB.load_asset(MATERIAL)
            # Reapplying in verify mode must be a no-op after checking all UVs and source polygons.
            assert unreal.GHSRoadMarkingEditorLibrary.apply_parking_ribbon_uv(mesh, str(manifest), mat, channel)
            sections, _ = mesh_sections(mesh)
            assert sections[SLOT] == 660
            assert sum(sections.values()) == state['triangles']
            assert sections['GHSRoadRibbon'] == before['sections']['GHSRoadRibbon']
            assert roads.geometry(mesh) == before['geometry']
            validate_existing_roads(mesh)
        results[mesh.get_name()] = dict(asset=path, material=MATERIAL, audit=audit, uv_channel=channel,
            sections=sections, geometry=roads.geometry(mesh), before_sha256=before['sha256'],
            asset_sha256=roads.sha(roads.package(path)), installed=bool(apply or installed))
    map_hashes_after = map_disk_hashes()
    assert map_hashes_after == map_hashes_before, 'A map package on disk was modified'
    results['_maps'] = dict(disk_unchanged=True, sha256=map_hashes_after, dirty_before=dirty_before,
        dirty_after=sorted(p.get_path_name() for p in unreal.EditorLoadingAndSavingUtils.get_dirty_map_packages()))
    output = 'verified.json' if verify else 'installed.json' if apply else 'prepared.json'
    (OUT / output).write_text(json.dumps(results, indent=2), encoding='utf-8')
    print('PARKING_COVERAGE_' + output.split('.')[0].upper() + ' ' + json.dumps(results), flush=True)


if __name__ == '__main__':
    main()
