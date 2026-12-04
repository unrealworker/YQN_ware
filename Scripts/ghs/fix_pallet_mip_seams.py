"""Close subpixel gaps and flatten raised rims in the pallet's distant LODs."""
import json
from pathlib import Path
import unreal as u
from coplanar_mesh_lod import read_lod

MESH='/Game/GHSZcoolSmartFactory/PalletMipTrial/Meshes/SM_GHS_Presentation_CargoMid'
Q=u.GeometryScript_MeshQueries
ED=u.GeometryScript_MeshEdits
MAT=u.GeometryScript_Materials


def close_distant_seams(dynamic):
    """Match the 120 cm footprint; never extend past the adjacent instance."""
    vertices=set()
    for face in range(dynamic.get_triangle_count()):
        role,valid=MAT.get_triangle_material_id(dynamic,face)
        assert valid
        if role!=0:continue
        ids,valid=Q.get_triangle_indices(dynamic,face)
        assert valid
        vertices.update((ids.x,ids.y,ids.z))
    changed=0
    for vertex in vertices:
        p,valid=Q.get_vertex_position(dynamic,vertex)
        assert valid
        x,z=p.x,p.z
        if 59.94<abs(p.x)<59.96:
            x=60 if p.x>0 else -60
        for base in (0.,98.80156):
            # Source cleanup shrank the rim's inner edge to 56.95249 cm.
            # Align it with the existing deck at 57 cm before flattening so
            # the two top surfaces meet without a coplanar overlap strip.
            if 56.94<abs(p.x)<56.97 and base+11.99<=z<=base+17.001:
                x=57 if p.x>0 else -57
            if abs(x)>=56.94 and base+16.4001<z<=base+17.001:
                z=base+16.4
        if x!=p.x or z!=p.z:
            _,valid=ED.set_vertex_position(dynamic,vertex,u.Vector(x,p.y,z),True)
            assert valid
            changed+=1
    # Lowering the inner rim wall collapses it to an edge. Delete those faces;
    # never retain zero-area triangles or add a second coplanar top surface.
    collapsed=[]
    for face in range(dynamic.get_triangle_count()):
        role,valid=MAT.get_triangle_material_id(dynamic,face)
        assert valid
        if role!=0:continue
        valid,a,b,c=Q.get_triangle_positions(dynamic,face)
        assert valid
        cross=(b-a).cross(c-a)
        if cross.length()<.0001:collapsed.append(face)
    for face in collapsed:
        _,removed=ED.delete_triangle_from_mesh(dynamic,face,True)
        assert removed
    return {'moved_vertices':changed,'removed_collapsed_faces':len(collapsed)}


def main():
    assert not u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world(),'End PIE before saving the mesh.'
    mesh=u.load_asset(MESH)
    editor=u.get_editor_subsystem(u.StaticMeshEditorSubsystem)
    screens=list(editor.get_lod_screen_sizes(mesh))
    snapshots=[read_lod(mesh,i) for i in range(mesh.get_num_lods())]
    rows=[]
    for level in (2,3):
        dynamic=snapshots[level]
        changes=close_distant_seams(dynamic)
        if changes['moved_vertices'] or changes['removed_collapsed_faces']:
            opts=u.GeometryScriptCopyMeshToAssetOptions(enable_recompute_tangents=True,
                generate_lightmap_u_vs=u.GeometryScriptGenerateLightmapUVOptions.DO_NOT_GENERATE_LIGHTMAP_U_VS)
            _,outcome=u.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
                dynamic,mesh,opts,u.GeometryScriptMeshWriteLOD(lod_index=level),use_section_materials=False)
            assert outcome==u.GeometryScriptOutcomePins.SUCCESS
        rows.append({'lod':level,**changes,'triangles':dynamic.get_triangle_count()})
    assert list(editor.get_lod_screen_sizes(mesh))==screens
    assert u.EditorAssetLibrary.save_loaded_asset(mesh,only_if_is_dirty=False)
    out=Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))/'Saved/VisualAudit/20261204/pallet-seams'
    out.mkdir(parents=True,exist_ok=True)
    (out/'fix.json').write_text(json.dumps(rows,indent=2),encoding='utf8')
    return rows

if __name__=='__main__':main()
