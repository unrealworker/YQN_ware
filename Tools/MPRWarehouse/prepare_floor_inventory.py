"""Prepare MPR floor pallets for live stock. Run in the Unreal Python commandlet."""
import hashlib
from pathlib import Path

import unreal as ue


MAP = '/Game/Maps/MPR_CAD_Warehouse_B50B57'
FLOOR_MESH = '/Game/GHSZcoolSmartFactory/DoublePallet/Meshes/SM_GHS_Presentation_CargoLow'
MATERIALS = '/Game/GHSZcoolSmartFactory/CAD24/Materials/M_Inventory_Floor_M_Zcool_'
FLOOR_TAG = 'MPRInventoryFloor'
# Base index, occupied low/high, known low/high, as consumed by the floor material.
# This mask suppresses the preview boxes. The lower blue pallet is always visible.
EMPTY_MASK = [0., 0., 0., 1., 0.]


def prepare():
    levels = ue.get_editor_subsystem(ue.LevelEditorSubsystem)
    package = Path(ue.Paths.convert_relative_path_to_full(ue.Paths.project_content_dir())) / 'Maps/MPR_CAD_Warehouse_B50B57.umap'
    original = hashlib.sha256(package.read_bytes()).digest()
    world = ue.get_editor_subsystem(ue.UnrealEditorSubsystem).get_editor_world()
    if world.get_path_name().split('.')[0] != MAP:
        assert levels.load_level(MAP)
    materials = [ue.load_asset(MATERIALS + role) for role in ('Cobalt', 'Cargo', 'CargoSeam')]
    assert all(materials)
    mesh = ue.load_asset(FLOOR_MESH)
    assert mesh
    actors = ue.get_editor_subsystem(ue.EditorActorSubsystem)
    targets = []
    for actor in actors.get_all_level_actors():
        if str(actor.get_folder_path()) != 'MPR/Storage/Floor':
            continue
        for component in actor.get_components_by_class(ue.InstancedStaticMeshComponent):
            if component.static_mesh != mesh:
                raise RuntimeError('Unrecognized floor mesh ' + component.get_path_name())
            targets.append((actor, component))
    assert targets, 'Expected MPR floor pallet groups'
    changed = False
    for actor, component in targets:
        count = component.get_instance_count()
        tags = list(component.component_tags)
        stride = component.get_editor_property('num_custom_data_floats')
        if (FLOOR_TAG in map(str, tags) and stride == len(EMPTY_MASK)
                and list(component.get_editor_property('per_instance_sm_custom_data')) == EMPTY_MASK * count
                and all(component.get_material(i) == mat for i, mat in enumerate(materials))):
            continue
        assert stride in (0, len(EMPTY_MASK))
        actor.modify()
        component.modify()
        if FLOOR_TAG not in map(str, tags):
            component.component_tags = tags + [ue.Name(FLOOR_TAG)]
            component = actor.get_component_by_class(ue.InstancedStaticMeshComponent)
        component.set_num_custom_data_floats(len(EMPTY_MASK))
        for slot, material in enumerate(materials):
            component.set_material(slot, material)
        for i in range(count):
            for word, value in enumerate(EMPTY_MASK):
                assert component.set_custom_data_value(i, word, value, i == count-1 and word == len(EMPTY_MASK)-1)
        assert component.get_instance_count() == count
        assert list(component.get_editor_property('per_instance_sm_custom_data')) == EMPTY_MASK * count
        changed = True
    if changed:
        assert hashlib.sha256(package.read_bytes()).digest() == original, 'Map changed on disk during preparation'
        assert levels.save_current_level()
    ue.log(f'MPR_EMPTY_FLOOR groups={len(targets)} changed={changed}')


if __name__ == '__main__':
    prepare()
