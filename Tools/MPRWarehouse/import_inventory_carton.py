"""Import MPR cargo and verify its CAD envelope and original sections at each LOD in the editor."""
import json
from pathlib import Path
import sys

import unreal as ue

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).parent))
from mpr_private_mesh_import import import_mesh


NORMAL_MATERIALS = {'Cargo': 'Cardboard', 'CargoSeam': 'CardboardSeam', 'Charcoal': 'Charcoal'}


def apply_carton_materials(mesh):
    """Keep the measured cargo's original LOD sections and its cobalt pallet."""
    for i, slot in enumerate(mesh.static_materials):
        role = str(slot.get_editor_property('imported_material_slot_name')).removeprefix('M_Zcool_').split('.')[0]
        if role == 'Cobalt':
            continue
        material = ue.load_asset('/Game/GHSNormalWarehouse/Materials/M_GHN_' + NORMAL_MATERIALS[role])
        assert material and ue.MaterialEditingLibrary.has_material_usage(material, ue.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES)
        if slot.material_interface != material:
            mesh.set_material(i, material)


def main():
    folder = '/Game/MPRWarehouse/Inventory'
    directory = 'SourceAssets/MPR/inventory_carton/'
    loads = json.loads((ROOT / directory / 'loads.json').read_text('utf-8'))
    sm = ue.get_editor_subsystem(ue.StaticMeshEditorSubsystem)
    for load in loads:
        name = load['name']
        source = directory + name
        row = dict(name=name, fbx=source + '.fbx', material_roles=load['section_roles'][0],
                   lod_files=[source + '_LOD1.fbx', source + '_LOD2.fbx'], bounds_m=load['bounds_m'])
        mesh = import_mesh(ue, row, folder, replace=ue.EditorAssetLibrary.does_asset_exist(folder + '/' + name))
        apply_carton_materials(mesh)
        assert sm.set_lod_screen_sizes(mesh, [1.0, .045, .009])
        material_names = [slot.material_interface.get_name() for slot in mesh.static_materials]
        for lod, expected in enumerate(load['section_roles']):
            materials = {material_names[sm.get_lod_material_slot(mesh, lod, i)]
                         for i in range(mesh.get_num_sections(lod))}
            assert materials == {('M_GHN_' + NORMAL_MATERIALS[role]) if role in NORMAL_MATERIALS
                                 else ('M_Zcool_' + role) for role in expected}, (name, lod, materials)
        assert [mesh.get_num_triangles(lod) for lod in range(3)] == load['triangles']
        assert ue.EditorAssetLibrary.save_loaded_asset(mesh, only_if_is_dirty=False)
        ue.log('MPR_INVENTORY_MESH_VERIFIED ' + mesh.get_path_name())


if __name__ == '__main__':
    main()
