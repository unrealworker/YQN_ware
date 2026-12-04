"""Build an isolated flat-deck/mip-mask experiment. Never save or edit a map.

Run in UE Python with this directory on sys.path. Source assets remain intact;
preview_pallet_mip_trial applies the experiment only to the current PIE world.
"""
import hashlib
import json
from pathlib import Path

import unreal as u

from coplanar_mesh_lod import read_lod
from pallet_mip_texture import write_mask

ROOT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
SOURCE = '/Game/GHSZcoolSmartFactory/DoublePallet/Meshes/SM_GHS_Presentation_CargoMid'
DEST = '/Game/GHSZcoolSmartFactory/PalletMipTrial'
MESH = DEST + '/Meshes/SM_GHS_Presentation_CargoMid'
OWNER = 'ghs-pallet-mip-trial-v1'
BASES = (0., 98.80156)
MASK_MIP_BIAS = 1.0
Q = u.GeometryScript_MeshQueries
ED = u.GeometryScript_MeshEdits
UV = u.GeometryScript_UVs
MAT = u.GeometryScript_Materials
LIB = u.EditorAssetLibrary
ML = u.MaterialEditingLibrary


def file_hash(package):
    path = ROOT / 'Content' / (package.split('.')[0].removeprefix('/Game/') + '.uasset')
    return hashlib.sha256(path.read_bytes()).hexdigest()


def duplicate(source, target):
    if LIB.does_asset_exist(target):
        asset = LIB.load_asset(target)
        assert LIB.get_metadata_tag(asset, 'GHS.PalletMip.Owner') == OWNER, target
        assert LIB.get_metadata_tag(asset, 'GHS.PalletMip.SourceHash') == file_hash(source), target
        return asset
    asset = LIB.duplicate_asset(source, target)
    assert asset, target
    LIB.set_metadata_tag(asset, 'GHS.PalletMip.Owner', OWNER)
    LIB.set_metadata_tag(asset, 'GHS.PalletMip.SourceHash', file_hash(source))
    return asset


def make_texture():
    filename = ROOT / 'SourceAssets/GHS/PalletMipTrial/T_PalletDeckMask.png'
    write_mask(filename)
    task = u.AssetImportTask()
    task.filename = str(filename)
    task.destination_path = DEST + '/Textures'
    # Explicit native factory avoids an Interchange path that left this UE5.8
    # mask with valid source pixels but zero platform mips (white at runtime).
    task.factory = u.TextureFactory()
    task.automated = True
    task.replace_existing = True
    task.save = False
    u.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    texture = LIB.load_asset(DEST + '/Textures/T_PalletDeckMask')
    values = dict(srgb=False, compression_settings=u.TextureCompressionSettings.TC_MASKS,
                  compression_no_alpha=False, mip_gen_settings=u.TextureMipGenSettings.TMGS_SIMPLE_AVERAGE,
                  filter=u.TextureFilter.TF_TRILINEAR, address_x=u.TextureAddress.TA_CLAMP,
                  address_y=u.TextureAddress.TA_CLAMP, do_scale_mips_for_alpha_coverage=False,
                  alpha_coverage_thresholds=u.Vector4(0,0,0,.5), lod_bias=0, never_stream=True)
    for key, value in values.items():
        texture.set_editor_property(key, value)
    u.SystemLibrary.execute_console_command(
        u.get_editor_subsystem(u.UnrealEditorSubsystem).get_editor_world(),
        'Editor.AsyncTextureCompilationFinishAll')
    assert LIB.save_loaded_asset(texture, only_if_is_dirty=False)
    assert texture.blueprint_get_memory_size() > 0, 'Mask texture has no built render data.'
    return texture


def configure_mask_filter(material):
    """Average subpixel slots earlier without changing the palette or AA settings."""
    samples=[e for e in ML.get_material_expressions(material)
             if isinstance(e,u.MaterialExpressionTextureSample)]
    assert len(samples)==1
    bias=[e for e in ML.get_material_expressions(material)
          if isinstance(e,u.MaterialExpressionScalarParameter)
          and str(e.get_editor_property('parameter_name'))=='PalletMaskMipBias']
    assert len(bias)<=1
    parameter=bias[0] if bias else ML.create_material_expression(material,u.MaterialExpressionScalarParameter,-550,1100)
    parameter.set_editor_property('parameter_name','PalletMaskMipBias')
    parameter.set_editor_property('default_value',MASK_MIP_BIAS)
    samples[0].set_editor_property('mip_value_mode',u.TextureMipValueMode.TMVM_MIP_BIAS)
    inputs=list(ML.get_material_expression_input_names(samples[0]))
    pin=next(name for name in ('Bias','MipBias') if name in inputs)
    assert ML.connect_material_expressions(parameter,'',samples[0],pin)


def make_material(source, name, texture):
    target=DEST + '/Materials/' + name
    # Applying the experiment decorates the production capacity parents.
    # Reuse the owned material on rebuild instead of multiplying its mask twice.
    if LIB.does_asset_exist(target) and LIB.get_metadata_tag(LIB.load_asset(source),'GHS.PalletMip.Mask')=='1':
        material=LIB.load_asset(target)
        assert LIB.get_metadata_tag(material,'GHS.PalletMip.Owner')==OWNER
        assert LIB.get_metadata_tag(material,'GHS.PalletMip.Mask')=='1'
    else:
        material = duplicate(source, target)
    return apply_deck_mask(material,texture)


def apply_deck_mask(material,texture):
    # The complete authored mask is multiplied at the output, including inventory
    # early returns and the rule that keeps the empty lower pallet visible.
    if LIB.get_metadata_tag(material, 'GHS.PalletMip.Mask') != '1':
        old = ML.get_material_property_input_node(material, u.MaterialProperty.MP_OPACITY_MASK)
        old_output = ML.get_material_property_input_node_output_name(material, u.MaterialProperty.MP_OPACITY_MASK)
        sample = ML.create_material_expression(material, u.MaterialExpressionTextureSample, -300, 900)
        sample.set_editor_property('texture', texture)
        sample.set_editor_property('sampler_type', u.MaterialSamplerType.SAMPLERTYPE_MASKS)
        sample.set_editor_property('automatic_view_mip_bias', False)
        sample.set_editor_property('const_coordinate', 1)
        sample.set_editor_property('desc', 'Pallet deck: derivative-selected mips; UV1 solid point on retained geometry')
        if old:
            multiply = ML.create_material_expression(material, u.MaterialExpressionMultiply, 0, 900)
            assert ML.connect_material_expressions(old, old_output, multiply, 'A')
            assert ML.connect_material_expressions(sample, 'A', multiply, 'B')
            assert ML.connect_material_property(multiply, '', u.MaterialProperty.MP_OPACITY_MASK)
        else:
            assert ML.connect_material_property(sample, 'A', u.MaterialProperty.MP_OPACITY_MASK)
        LIB.set_metadata_tag(material, 'GHS.PalletMip.Mask', '1')
    material.set_editor_property('blend_mode', u.BlendMode.BLEND_MASKED)
    material.set_editor_property('opacity_mask_clip_value', .5)
    material.set_editor_property('two_sided', True)
    material.set_editor_property('used_with_instanced_static_meshes', True)
    ML.delete_unused_expressions(material)
    configure_mask_filter(material)
    errors = ML.recompile_material(material)
    assert not errors, (material.get_path_name(), list(errors))
    assert LIB.save_loaded_asset(material, only_if_is_dirty=False)
    return material


def is_deck_face(points, base):
    xs, ys, zs = zip(*points)
    eps = .025
    if min(zs) < base + 12.2 - eps or max(zs) > base + 16.4 + eps:
        return False
    # Keep both side rims and the front/back outside thickness and bevels.
    if min(xs) >= 56.95 or max(xs) <= -56.95 or min(ys) >= 49.39 or max(ys) <= -49.39:
        return False
    if not any(min(ys) >= -45 + i*90/7 - 5 - eps and
               max(ys) <= -45 + i*90/7 + 5 + eps for i in range(8)):
        return False
    a,b,c = points
    cross_z = (b[0]-a[0])*(c[1]-a[1]) - (b[1]-a[1])*(c[0]-a[0])
    # This imported mesh has clockwise top triangles. Do not remove spacer tops
    # which meet the slat undersides at the same height.
    if max(abs(z-base-12.2) for z in zs) < eps and cross_z < 0:
        return False
    return True


def replace_decks(dynamic):
    assert Q.get_num_uv_sets(dynamic) == 1, 'Review UV1 usage before adapting another asset.'
    before = dynamic.get_triangle_count()
    selected = []
    top_count = [0,0]
    for face in range(before):
        role, ok = MAT.get_triangle_material_id(dynamic, face)
        assert ok
        if role != 0:
            continue
        valid, *vectors = Q.get_triangle_positions(dynamic, face)
        assert valid
        points = [(v.x,v.y,v.z) for v in vectors]
        for index, base in enumerate(BASES):
            if is_deck_face(points, base):
                selected.append(face)
                if all(abs(v[2]-base-16.4)<.025 for v in points):
                    top_count[index] += 1
                break
    assert top_count == [16,16], top_count
    UV.set_num_uv_sets(dynamic,2)
    solid = u.GeometryScriptUVTriangle((.5,.05),(.5,.05),(.5,.05))
    for face in range(before):
        _,valid = UV.set_mesh_triangle_u_vs(dynamic,1,face,solid,True)
        assert valid
    for face in selected:
        _,removed = ED.delete_triangle_from_mesh(dynamic,face,True)
        assert removed
    for base in BASES:
        points = [(-57.,-50.,base+16.4),(57.,-50.,base+16.4),
                  (57.,50.,base+16.4),(-57.,50.,base+16.4)]
        vertices = [ED.add_vertex_to_mesh(dynamic,p,True)[1] for p in points]
        for corners in ((0,2,1),(0,3,2)):
            _,face = ED.add_triangle_to_mesh(dynamic,[vertices[i] for i in corners],0,True)
            assert face >= 0
            MAT.set_triangle_material_id(dynamic,face,0,True)
            u.GeometryScript_Normals.set_mesh_triangle_normals(
                dynamic,face,u.GeometryScriptTriangle((0,0,1),(0,0,1),(0,0,1)),True)
            mapped = u.GeometryScriptUVTriangle(*[((points[i][0]+57)/114,(points[i][1]+50)/100) for i in corners])
            for channel in (0,1):
                _,valid = UV.set_mesh_triangle_u_vs(dynamic,channel,face,mapped,True)
                assert valid
    assert dynamic.get_triangle_count() == before-len(selected)+4
    return dict(before=before, removed=len(selected), after=dynamic.get_triangle_count(),
                old_top_faces=top_count, new_top_faces=4)


def main():
    source_hash = file_hash(SOURCE)
    source = LIB.load_asset(SOURCE)
    mesh = duplicate(SOURCE,MESH)
    static_editor = u.get_editor_subsystem(u.StaticMeshEditorSubsystem)
    thresholds = list(static_editor.get_lod_screen_sizes(source))
    # Snapshot every rendered LOD first: writing LOD0 rebuilds dependent LODs.
    snapshots = [read_lod(source,i) for i in range(source.get_num_lods())]
    texture = make_texture()
    palette = make_material('/Game/GHSZcoolSmartFactory/Materials/M_Zcool_Cobalt', 'M_PalletMip_Cobalt', texture)
    for variant in ('Capacity','Inventory'):
        make_material('/Game/GHSZcoolSmartFactory/CAD24/Materials/M_'+variant+'_Floor_M_Zcool_Cobalt',
                      'M_PalletMip_'+variant, texture)
    rows=[]
    for level,dynamic in enumerate(snapshots):
        row=replace_decks(dynamic)
        row['lod']=level
        opts=u.GeometryScriptCopyMeshToAssetOptions(enable_recompute_tangents=True,
            generate_lightmap_u_vs=u.GeometryScriptGenerateLightmapUVOptions.DO_NOT_GENERATE_LIGHTMAP_U_VS)
        _,outcome=u.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
            dynamic,mesh,opts,u.GeometryScriptMeshWriteLOD(lod_index=level),use_section_materials=False)
        assert outcome==u.GeometryScriptOutcomePins.SUCCESS
        reduction=static_editor.get_lod_reduction_settings(mesh,level)
        reduction.percent_triangles=reduction.percent_vertices=1.
        reduction.base_lod_model=level
        static_editor.set_lod_reduction_settings(mesh,level,reduction)
        rows.append(row)
    mesh.set_material(0,palette)
    if list(static_editor.get_lod_screen_sizes(mesh)) != thresholds:
        assert static_editor.set_lod_screen_sizes(mesh,thresholds)
    assert LIB.save_loaded_asset(mesh,only_if_is_dirty=False)
    for row in rows:
        actual=read_lod(mesh,row['lod'])
        assert actual.get_triangle_count()==row['after'],row
        assert Q.get_num_uv_sets(actual)==2
    from fix_pallet_mip_seams import main as fix_seams
    seams=fix_seams()
    for row in rows:
        row['after_seam_fix']=read_lod(mesh,row['lod']).get_triangle_count()
    assert file_hash(SOURCE)==source_hash
    out=ROOT/'Saved/VisualAudit/20261204/pallet-mip/build.json'
    out.parent.mkdir(parents=True,exist_ok=True)
    out.write_text(json.dumps(dict(source=SOURCE,source_hash=source_hash,mesh=MESH,lods=rows,
                                  screens=thresholds,seams=seams),indent=2),encoding='utf8')
    u.log('PALLET_MIP_TRIAL_BUILD_OK '+str(rows))


if __name__=='__main__':
    main()
