"""Clean the active GHS/MPR two-tier pallet LODs and leave a 1 mm CAD row seam."""
import sys
from pathlib import Path
import unreal as u

ROOT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
sys.path.insert(0,str(ROOT/'Scripts/ghs'))
from coplanar_mesh_lod import analysis, read_lod, replace_triangles

ASSETS = '/Game/GHSZcoolSmartFactory/DoublePallet/Meshes/SM_GHS_Presentation_Cargo'
TARGET_WIDTH = 119.9  # cm, originally 120 cm


def face_priority(role, slot):
    # Keep the permanently visible lower blue pallet at contacts with cargo;
    # carton seam strips own the underlying carton surface where they coincide.
    return {0:0,2:1}.get(role,2)


def clean_floor(mesh):
    editor = u.get_editor_subsystem(u.StaticMeshEditorSubsystem)
    source = [read_lod(mesh,level) for level in range(mesh.get_num_lods())]
    thresholds = list(editor.get_lod_screen_sizes(mesh))
    slots = [(str(s.material_slot_name),s.material_interface.get_path_name()) for s in mesh.static_materials]
    report = []
    for level,dynamic in enumerate(source):
        triangles,labels,pairs,replacements = analysis(dynamic,face_priority)
        limit = max(abs(v[0]) for tri in triangles for v in tri)
        assert abs(limit-60)<.001 or abs(limit-TARGET_WIDTH/2)<.001,(mesh,level,limit)
        report.append(dict(level=level,before=len(pairs),faces_before=len(triangles)))
        if abs(limit-TARGET_WIDTH/2)<.001 and not pairs:
            continue
        replace_triangles(dynamic,triangles,labels,replacements)
        u.GeometryScript_MeshTransforms.scale_mesh(dynamic,(TARGET_WIDTH/(limit*2),1.,1.))
        opts = u.GeometryScriptCopyMeshToAssetOptions(
            enable_recompute_tangents=True,
            generate_lightmap_u_vs=u.GeometryScriptGenerateLightmapUVOptions.DO_NOT_GENERATE_LIGHTMAP_U_VS)
        _,outcome = u.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
            dynamic,mesh,opts,u.GeometryScriptMeshWriteLOD(lod_index=level),use_section_materials=False)
        assert outcome==u.GeometryScriptOutcomePins.SUCCESS
        reduction=editor.get_lod_reduction_settings(mesh,level)
        reduction.percent_triangles=reduction.percent_vertices=1.
        reduction.base_lod_model=level
        editor.set_lod_reduction_settings(mesh,level,reduction)
    if list(editor.get_lod_screen_sizes(mesh))!=thresholds:
        assert editor.set_lod_screen_sizes(mesh,thresholds)
    assert slots==[(str(s.material_slot_name),s.material_interface.get_path_name()) for s in mesh.static_materials]
    for level,state in enumerate(report):
        triangles,labels,pairs,_=analysis(read_lod(mesh,level),face_priority)
        state.update(after=len(pairs),faces_after=len(triangles),remaining=pairs[:7])
        assert abs(max(abs(v[0]) for tri in triangles for v in tri)-TARGET_WIDTH/2)<.001
    return report


if __name__=='__main__':
    for suffix in ('Low','Mid'):
        asset=u.load_asset(ASSETS+suffix)
        report=clean_floor(asset)
        assert all(not r['after'] for r in report),report
        assert u.EditorAssetLibrary.save_loaded_asset(asset)
