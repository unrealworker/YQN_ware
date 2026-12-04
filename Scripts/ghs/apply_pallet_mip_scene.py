"""Apply the approved deck model to the currently loaded GHS map, preserving edits.

Only changes the ground group's mesh reference and the two existing CAD24 blue
capacity/inventory material graphs. Existing inventory registry paths stay valid.
"""
import importlib
import json
from pathlib import Path
import shutil
import unreal as u
import build_pallet_mip_trial as builder

MAP='/Game/Maps/GHS_CAD_NormalWarehouse_ZcoolSmartFactory'


def main():
    importlib.reload(builder)
    editor=u.get_editor_subsystem(u.UnrealEditorSubsystem)
    assert not editor.get_game_world(),'End PIE before saving the scene.'
    world=editor.get_editor_world()
    assert world.get_path_name().split('.')[0]==MAP
    actors=u.get_editor_subsystem(u.EditorActorSubsystem).get_all_level_actors()
    group=[a for a in actors if a.get_actor_label()=='GHS_CAD_PalletCargo']
    assert len(group)==1
    component=group[0].get_component_by_class(u.HierarchicalInstancedStaticMeshComponent)
    assert component.static_mesh.get_path_name().split('.')[0] in (builder.SOURCE,builder.MESH)
    assert component.get_instance_count()==776
    original_materials=[component.get_material(i).get_path_name() for i in range(component.get_num_materials())]
    assert original_materials[0].split('.')[0]=='/Game/GHSZcoolSmartFactory/CAD24/Materials/M_Capacity_Floor_M_Zcool_Cobalt'
    out=builder.ROOT/'Saved/VisualAudit/20261204/pallet-applied'
    out.mkdir(parents=True,exist_ok=True)
    mapfile=builder.ROOT/'Content/Maps/GHS_CAD_NormalWarehouse_ZcoolSmartFactory.umap'
    backup=out/'map-before-application.umap'
    if not backup.exists():shutil.copy2(mapfile,backup)
    texture=u.load_asset(builder.DEST+'/Textures/T_PalletDeckMask')
    assert texture.blueprint_get_memory_size()>0
    for variant in ('Cobalt','Capacity','Inventory'):
        material=u.load_asset(builder.DEST+'/Materials/M_PalletMip_'+variant)
        builder.apply_deck_mask(material,texture)
    for variant in ('Capacity','Inventory'):
        path='/Game/GHSZcoolSmartFactory/CAD24/Materials/M_'+variant+'_Floor_M_Zcool_Cobalt'
        material=u.load_asset(path)
        assert material
        builder.apply_deck_mask(material,texture)
    group[0].modify();component.modify()
    assert component.set_static_mesh(u.load_asset(builder.MESH))
    assert component.get_instance_count()==776
    assert [component.get_material(i).get_path_name() for i in range(component.get_num_materials())]==original_materials
    assert u.get_editor_subsystem(u.LevelEditorSubsystem).save_current_level()
    report={'map':MAP,'mesh':component.static_mesh.get_path_name(),'instances':component.get_instance_count(),
        'materials':original_materials,'mask_mip_bias':builder.MASK_MIP_BIAS,
        'saved':True,'map_backup':str(backup),'scope':'Only mesh reference plus existing floor blue masks; all other current map edits preserved.'}
    (out/'applied.json').write_text(json.dumps(report,indent=2),encoding='utf8')
    u.log('PALLET_MIP_APPLIED_AND_SAVED')


if __name__=='__main__':main()
