"""Build MPR's single-layer rack and floor meshes using UnrealEditor's -ExecutePythonScript."""
import json
from pathlib import Path
import sys

import unreal as ue

ROOT = Path(ue.Paths.convert_relative_path_to_full(ue.Paths.project_dir())).resolve()
sys.path.insert(0, str(ROOT / 'Scripts/ghs'))
from build_mpr_top_plan_proxy import Geometry, BEAM_DEPTH_CM, DECK_THICKNESS_CM
from build_plan_proxy_trial import preserve_collision_and_bounds, material_signature
from coplanar_mesh_lod import read_lod

RACKS = '/Game/MPRWarehouse/InteriorCAD20261112/Meshes/'
FLOOR = '/Game/GHSZcoolSmartFactory/DoublePallet/Meshes/SM_GHS_Presentation_CargoLow'
DEST = '/Game/MPRWarehouse/Inventory/Plan/'


def rack_geometry(row, specs):
    w, d, height = [100 * n for n in row['frame_dimensions_m']]
    # All frame variants use the family upright profile, including the unresolved mixed portal.
    family = row['source_family']
    spec = specs['families']['20' if family == 'Unresolved' else family]
    post = spec['upright_section_m'] * 100
    clear = w / 2 - post
    depth = d / 2
    tops = row['measured_beam_top_m']
    geom = Geometry()
    if tops:
        top = max(tops) * 100
        bottom = row['measured_beam_bottom_m'][tops.index(max(tops))] * 100
        blue = row['material_roles'].index('Cobalt')
        for lo, hi in ((-depth, -depth + BEAM_DEPTH_CM), (depth - BEAM_DEPTH_CM, depth)):
            geom.box(blue, -1, (-clear, lo, bottom), (clear, hi, top))
        geom.box(0, -1, (-clear, -depth + BEAM_DEPTH_CM, top-DECK_THICKNESS_CM),
                 (clear, depth-BEAM_DEPTH_CM, top))
    else:
        # The surveyed mixed portal has uprights only; no top deck is documented.
        bottom = height - post
    for x in (-w/2, clear):
        for y in (-depth, depth-post):
            geom.box(0, -1, (x, y, bottom), (x+post, y+post, height))
        mid = x + post/2
        geom.box(0, -1, (mid-1.25, -depth+post, height-9.25),
                 (mid+1.25, depth-post, height-6.75))
    return geom.mesh()


def floor_geometry(source):
    rows = json.loads((ROOT / 'SourceAssets/GHS/DoublePallet/double_pallet_storage.json').read_bytes())['meshes']
    row = next(r for r in rows if r['name'] == source.get_name())
    base = row['pallet_base_z_m'][1] * 100
    # The original occupied mask uses the full mesh bounds to distinguish the top
    # pallet from the always-visible base. Keep the single blue pallet at the base.
    roles = {}
    lod = read_lod(source, 0)
    for face in range(lod.get_triangle_count()):
        role, valid = ue.GeometryScript_Materials.get_triangle_material_id(lod, face)
        assert valid
        if role not in (0, 1):
            continue
        valid, *pts = ue.GeometryScript_MeshQueries.get_triangle_positions(lod, face)
        assert valid
        if (role == 0 and max(p.z for p in pts) >= base-.02) or (role == 1 and min(p.z for p in pts) < base-.02):
            continue
        corners = [(p.x, p.y, p.z) for p in pts]
        low, high = roles.setdefault(role, ([float('inf')]*3, [-float('inf')]*3))
        for axis in range(3):
            low[axis] = min(low[axis], *(p[axis] for p in corners))
            high[axis] = max(high[axis], *(p[axis] for p in corners))
    geom = Geometry()
    low, high = roles[0]
    geom.box(0, (.5, .05), low, high)
    low, high = roles[1]
    # Close the gap above the base pallet with one cargo box.
    low[2] = roles[0][1][2]
    geom.box(1, (.5, .05), low, high, omit=('bottom',))
    return geom.mesh()


def save(source, dynamic):
    lib = ue.EditorAssetLibrary
    package = DEST + source.get_name()
    target = lib.load_asset(package) if lib.does_asset_exist(package) else lib.duplicate_asset(source.get_path_name(), package)
    assert target and target != source
    sm = ue.get_editor_subsystem(ue.StaticMeshEditorSubsystem)
    if target.get_num_lods() > 1:
        assert sm.remove_lods(target)
    target.set_editor_property('static_materials', list(source.static_materials))
    options = ue.GeometryScriptCopyMeshToAssetOptions(enable_recompute_normals=False, enable_recompute_tangents=True,
        replace_materials=False, clean_assigned_materials=False,
        generate_lightmap_u_vs=ue.GeometryScriptGenerateLightmapUVOptions.DO_NOT_GENERATE_LIGHTMAP_U_VS)
    _, result = ue.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(dynamic, target, options,
        ue.GeometryScriptMeshWriteLOD(lod_index=0), use_section_materials=False)
    assert result == ue.GeometryScriptOutcomePins.SUCCESS
    preserve_collision_and_bounds(target, source)
    assert material_signature(target) == material_signature(source)
    assert sm.get_number_verts(target, 0) > 0 and target.get_num_triangles(0) == dynamic.get_triangle_count()
    assert lib.save_loaded_asset(target, only_if_is_dirty=False)
    ue.log(f'MPR_PLAN_MESH {target.get_path_name()} triangles={target.get_num_triangles(0)}')


def main():
    frames = json.loads((ROOT / 'SourceAssets/MPR/inventory_frames/mesh_manifest.json').read_bytes())
    specs = json.loads((ROOT / 'SourceAssets/MPR/interior_cad_20261112/racks/rack_specs.json').read_bytes())
    for row in frames['meshes']:
        source = ue.load_asset(RACKS + row['name'])
        assert source and row['material_roles'][0] == 'Porcelain'
        save(source, rack_geometry(row, specs))
    floor = ue.load_asset(FLOOR)
    save(floor, floor_geometry(floor))
    ue.log(f'MPR_PLAN_COMPLETE assets={1+len(frames["meshes"])}')


if __name__ == '__main__':
    main()
