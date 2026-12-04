"""Build the orthographic pallet LOD for the floor meshes used by GHS and MPR.

Run with UnrealEditor-Cmd Test.uproject -ExecutePythonScript=<this file>.
"""
import json
from pathlib import Path
import sys

import unreal


def append_tier_part(target, base, dimensions, material_slot):
    part = unreal.DynamicMesh()
    unreal.GeometryScript_Primitives.append_box(
        part, unreal.GeometryScriptPrimitiveOptions(),
        unreal.Transform(location=[0, 0, base]), *dimensions)
    for triangle in range(part.get_triangle_count()):
        unreal.GeometryScript_Materials.set_triangle_material_id(part, triangle, material_slot)
    unreal.GeometryScript_MeshEdits.append_mesh(target, part, unreal.Transform())


def install(spec, editor):
    mesh = unreal.load_asset('/Game/GHSZcoolSmartFactory/DoublePallet/Meshes/' + spec['name'])
    plan_index = 4
    assert mesh and mesh.get_num_lods() in (plan_index, plan_index + 1), spec['name']
    assert mesh.get_outermost() not in unreal.EditorLoadingAndSavingUtils.get_dirty_content_packages(), mesh
    sections = [(mesh.get_num_triangles(i), tuple(editor.get_lod_material_slot(mesh, i, j)
                 for j in range(mesh.get_num_sections(i)))) for i in range(plan_index)]
    screen = list(editor.get_lod_screen_sizes(mesh))[:plan_index]
    materials = [s.material_interface.get_path_name() for s in mesh.static_materials]
    bounds = spec['bounds_m']
    width, depth, height = [(end - start) * 100 for start, end in bounds]
    pallet_height = spec['pallet_height_m'] * 100
    top = unreal.DynamicMesh()
    for base_m in spec['pallet_base_z_m']:
        base = base_m * 100
        # Original mask uses local height to retain the bottom pallet on an empty slot.
        append_tier_part(top, base, (width, depth, pallet_height), 0)
        append_tier_part(top, base + pallet_height, (116, 96, height / 2 - pallet_height), 1)

    _, result = unreal.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
        top, mesh, unreal.GeometryScriptCopyMeshToAssetOptions(),
        unreal.GeometryScriptMeshWriteLOD(lod_index=plan_index), use_section_materials=False)
    assert result == unreal.GeometryScriptOutcomePins.SUCCESS, (spec['name'], result)
    assert editor.set_lod_screen_sizes(mesh, screen + [0.0])
    assert list(editor.get_lod_screen_sizes(mesh)) == screen + [0.0]
    assert mesh.get_num_triangles(plan_index) == 48
    assert {editor.get_lod_material_slot(mesh, plan_index, i)
            for i in range(mesh.get_num_sections(plan_index))} == {0, 1}
    assert materials == [s.material_interface.get_path_name() for s in mesh.static_materials]
    for i, (triangles, slots) in enumerate(sections):
        assert mesh.get_num_triangles(i) == triangles
        assert slots == tuple(editor.get_lod_material_slot(mesh, i, j)
                              for j in range(mesh.get_num_sections(i)))
    return mesh


if __name__ == '__main__':
    root = Path(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()))
    sys.path.insert(0, str(root / 'Scripts/ghs'))
    from clean_floor_storage_faces import clean_floor
    specs = json.loads((root / 'SourceAssets/GHS/DoublePallet/double_pallet_storage.json').read_bytes())
    editor = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)
    meshes = [install(spec, editor) for spec in specs['meshes']
              if spec['name'] in ('SM_GHS_Presentation_CargoLow', 'SM_GHS_Presentation_CargoMid')]
    assert len(meshes) == 2
    for asset in meshes:
        assert all(row['after'] == 0 for row in clean_floor(asset))
        assert unreal.EditorAssetLibrary.save_loaded_asset(asset)
        unreal.log('Saved orthographic floor LOD on ' + asset.get_path_name())
