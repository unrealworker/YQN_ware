"""Generate the optional, top-down overview LOD on the eight CAD24 rack assets.

In Unreal Editor, run this script when the rack assets are clean. Only the rack
packages are saved. The previous four LODs and their screen sizes serve 3D and
closer inspections. LOD4 has a zero automatic threshold and is selected by the
warehouse plan camera.
"""
import json
from collections import Counter
from pathlib import Path

import unreal as u


def surface(mesh, x, z, width, depth, material, slot):
    face = u.DynamicMesh()
    u.GeometryScript_Primitives.append_rectangle_xy(
        face, u.GeometryScriptPrimitiveOptions(), u.Transform(location=(x, 0, z)), width, depth)
    u.GeometryScript_UVs.set_num_uv_sets(face, 2)
    uv = u.Vector2D(slot, 0)
    uv_triangle = u.GeometryScriptUVTriangle(uv0=uv, uv1=uv, uv2=uv)
    for index in range(face.get_triangle_count()):
        u.GeometryScript_Materials.set_triangle_material_id(face, index, material)
        u.GeometryScript_UVs.set_mesh_triangle_u_vs(face, 1, index, uv_triangle)
    u.GeometryScript_MeshEdits.append_mesh(mesh, face, u.Transform())


def verify_mask(asset, slot_count):
    target = u.DynamicMesh()
    _, outcome = u.GeometryScript_AssetUtils.copy_mesh_from_static_mesh_v2(
        asset, target, u.GeometryScriptCopyMeshFromAssetOptions(),
        u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.RENDER_DATA, lod_index=4),
        use_section_materials=False)
    assert outcome == u.GeometryScriptOutcomePins.SUCCESS
    counts = Counter()
    for i in range(target.get_triangle_count()):
        a, b, c, valid = u.GeometryScript_MeshQueries.get_triangle_u_vs(target, 1, i)
        material, has_material = u.GeometryScript_Materials.get_triangle_material_id(target, i)
        assert valid and has_material and a.x == b.x == c.x == int(a.x)
        counts[(material, int(a.x))] += 1
    expected = {(role, slot): 2 for slot in range(slot_count) for role in (3, 4)}
    expected[(1, -1)] = 2
    assert counts == expected, (asset.get_name(), counts)


def install(editor, rack, storage, asset=None):
    name = storage['name']
    if asset is None:
        asset = u.load_asset('/Game/GHSZcoolSmartFactory/StorageCapacity/Meshes/' + name)
        assert asset.get_outermost() not in u.EditorLoadingAndSavingUtils.get_dirty_content_packages(), name
    assert asset and asset.get_num_lods() in (4, 5), name
    original_sizes = list(editor.get_lod_screen_sizes(asset))[:4]
    original_triangles = [asset.get_num_triangles(i) for i in range(4)]
    original_materials = [s.material_interface.get_path_name() for s in asset.static_materials]
    plan = u.DynamicMesh()
    # The footprint sits below the pallet tops, so every occupied column can cover it.
    surface(plan, 0, 1, rack['physical_span_m'] * 100, rack['physical_depth_m'] * 100, 1, -1)
    for stack, slot in zip(storage['cargo_stacks'], storage['slots'], strict=True):
        x = stack['pallet_center_x_m'] * 100
        # Dimensions and top elevations match the existing CAD24 far LOD.
        surface(plan, x, stack['base_z_m'] * 100 + 12.3952,
                storage['cargo_width_m'] * 100, storage['cargo_depth_m'] * 100, 3, slot['index'])
        surface(plan, x, stack['stack_top_z_m'] * 100, 94.4, 113.6, 4, slot['index'])
    options = u.GeometryScriptCopyMeshToAssetOptions(
        generate_lightmap_u_vs=u.GeometryScriptGenerateLightmapUVOptions.DO_NOT_GENERATE_LIGHTMAP_U_VS)
    _, outcome = u.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
        plan, asset, options, u.GeometryScriptMeshWriteLOD(lod_index=4), use_section_materials=False)
    assert outcome == u.GeometryScriptOutcomePins.SUCCESS
    assert editor.set_lod_screen_sizes(asset, original_sizes + [0.0])
    assert list(editor.get_lod_screen_sizes(asset)) == original_sizes + [0.0]
    assert [asset.get_num_triangles(i) for i in range(4)] == original_triangles
    assert [s.material_interface.get_path_name() for s in asset.static_materials] == original_materials
    verify_mask(asset, len(storage['slots']))
    return asset


def main():
    assert not u.EditorLevelLibrary.get_pie_worlds(False), 'End the active play preview before editing rack LODs'
    root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
    racks = json.loads((root / 'SourceAssets/GHS/CAD24/racks.json').read_bytes())['racks']
    storage = json.loads((root / 'Content/GHSTwinUI/data/storage-capacity.json').read_bytes())['meshes']
    variants = {'SM_GHS_V2Rack_CAD24_' + r['variant'] + '_Capacity': r for r in racks}
    editor = u.get_editor_subsystem(u.StaticMeshEditorSubsystem)
    assets = [install(editor, variants[s['name']], s) for s in storage if s['name'] in variants]
    assert len(assets) == len(variants) == 8
    for asset in assets:
        assert u.EditorAssetLibrary.save_loaded_asset(asset)
    return [asset.get_name() for asset in assets]


if __name__ == '__main__':
    main()
