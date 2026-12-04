"""Reimport the three empty-frame LODs on the existing MPR rack assets."""
import json
from pathlib import Path

import unreal as ue


ROOT = Path(__file__).resolve().parents[2]
FRAMES = ROOT / 'SourceAssets/MPR/inventory_frames'
DEST = '/Game/MPRWarehouse/InteriorCAD20261112/Meshes'


def apply():
    assets = ue.EditorAssetLibrary
    editor = ue.get_editor_subsystem(ue.StaticMeshEditorSubsystem)
    manifest = json.loads((FRAMES/'mesh_manifest.json').read_text(encoding='utf-8'))
    updated = []
    for row in manifest['meshes']:
        if row['source_family'] == 'Unresolved':
            continue
        mesh = assets.load_asset(f"{DEST}/{row['name']}")
        assert isinstance(mesh, ue.StaticMesh) and mesh.get_num_lods() == 3
        original_slots = list(mesh.static_materials)
        slot_names = [str(s.get_editor_property('imported_material_slot_name')) for s in original_slots]
        screens = list(editor.get_lod_screen_sizes(mesh))
        collision = mesh.get_editor_property('body_setup')
        initial_file = str((ROOT/row['fbx']).resolve())
        for lod, filename in enumerate([row['fbx'], *row['lod_files']]):
            source = (ROOT/filename).resolve()
            assert source.parent == FRAMES and source.is_file()
            assert editor.import_lod(mesh, lod, str(source)) == lod, (mesh.get_name(), lod)
        # The same slot indices are used by level component material overrides.
        import_roles = [str(s.get_editor_property('imported_material_slot_name')) for s in mesh.static_materials]
        sections = [[import_roles[editor.get_lod_material_slot(mesh, lod, i)]
                     for i in range(mesh.get_num_sections(lod))] for lod in range(3)]
        mesh.set_editor_property('static_materials', original_slots)
        for lod, roles in enumerate(sections):
            assert set(roles) == set(row['material_roles']), (row['name'], lod, roles)
            for i, role in enumerate(roles):
                editor.set_lod_material_slot(mesh, slot_names.index(role), lod, i)
        if list(editor.get_lod_screen_sizes(mesh)) != screens:
            assert editor.set_lod_screen_sizes(mesh, screens)
        mesh.get_editor_property('asset_import_data').scripted_add_filename(initial_file, 0, '')
        assert mesh.get_editor_property('body_setup') == collision
        actual = [mesh.get_num_triangles(lod) for lod in range(3)]
        assert actual == row['lod_triangles'], (row['name'], actual, row['lod_triangles'])
        updated.append(mesh)
    for mesh in updated:
        assert assets.save_loaded_asset(mesh, only_if_is_dirty=False), mesh.get_path_name()
    ue.log(f'MPR_INVENTORY_FRAMES_SAVED {len(updated)}')


if __name__ == '__main__':
    apply()
