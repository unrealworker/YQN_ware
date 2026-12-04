"""Build isolated assets for the 2D opaque basemap trial; never save the map."""
import hashlib,json
from pathlib import Path
import unreal as u
import build_plan_proxy_trial as geo
from coplanar_mesh_lod import read_lod

ROOT=Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
DEST='/Game/GHSZcoolSmartFactory/PlanBasemapTrial'
LIB=u.EditorAssetLibrary
ML=u.MaterialEditingLibrary
OWNER='ghs-plan-basemap-v1'

def asset(name,kind,factory):
    path=DEST+'/'+name
    if LIB.does_asset_exist(path):
        result=LIB.load_asset(path)
        assert LIB.get_metadata_tag(result,'GHS.Basemap.Owner')==OWNER,path
    else:
        folder,short=path.rsplit('/',1)
        result=u.AssetToolsHelpers.get_asset_tools().create_asset(short,folder,kind,factory)
        assert result,path
        LIB.set_metadata_tag(result,'GHS.Basemap.Owner',OWNER)
    return result

def node(mat,cls,**props):
    result=ML.create_material_expression(mat,cls)
    for k,v in props.items():result.set_editor_property(k,v)
    return result

def connect(a,out,b,pin):assert ML.connect_material_expressions(a,out,b,pin)

def materials():
    assert not u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world(), 'End PIE before building assets.'
    default_path=DEST+'/Textures/T_HDRDefault'
    if not LIB.does_asset_exist(default_path):
        w=u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world() or u.get_editor_subsystem(u.UnrealEditorSubsystem).get_editor_world()
        rt=u.RenderingLibrary.create_render_target2d(w,16,16,u.TextureRenderTargetFormat.RTF_RGBA16F,u.LinearColor(1,1,1,1))
        default=u.RenderingLibrary.render_target_create_static_texture2d_editor_only(rt,default_path,u.TextureCompressionSettings.TC_HDR,u.TextureMipGenSettings.TMGS_SIMPLE_AVERAGE)
        default.set_editor_property('srgb',False);LIB.save_loaded_asset(default,False)
    hidden=asset('Materials/M_BakeHidden',u.Material,u.MaterialFactoryNew())
    ML.delete_all_material_expressions(hidden)
    zero=node(hidden,u.MaterialExpressionConstant,r=0.)
    assert ML.connect_material_property(zero,'',u.MaterialProperty.MP_OPACITY_MASK)
    hidden.set_editor_property('blend_mode',u.BlendMode.BLEND_MASKED)
    hidden.set_editor_property('used_with_instanced_static_meshes',True)
    assert not ML.recompile_material(hidden)
    LIB.save_loaded_asset(hidden,False)
    mat=asset('Materials/M_PlanBasemap',u.Material,u.MaterialFactoryNew())
    ML.delete_all_material_expressions(mat)
    mat.set_editor_property('blend_mode',u.BlendMode.BLEND_MASKED)
    mat.set_editor_property('shading_model',u.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property('two_sided',True)
    mat.set_editor_property('use_material_attributes',True)
    attributes=node(mat,u.MaterialExpressionMakeMaterialAttributes)
    assert ML.connect_material_property(attributes,'',u.MaterialProperty.MP_MATERIAL_ATTRIBUTES)
    uv=node(mat,u.MaterialExpressionTextureCoordinate,coordinate_index=0)
    transform=node(mat,u.MaterialExpressionVectorParameter,parameter_name='TileUV',default_value=u.LinearColor(0,0,1,1))
    coords=node(mat,u.MaterialExpressionCustom,code='return UV * float2(Transform.z, ScaleV) + Transform.xy;',output_type=u.CustomMaterialOutputType.CMOT_FLOAT2)
    inputs=[]
    for name in ('UV','Transform','ScaleV'):
        item=u.CustomInput();item.set_editor_property('input_name',name);inputs.append(item)
    coords.set_editor_property('inputs',inputs)
    connect(uv,'',coords,'UV');connect(transform,'',coords,'Transform');connect(transform,'A',coords,'ScaleV')
    samples=[]
    for name in ('GroundTexture','StaticTexture'):
        sample=node(mat,u.MaterialExpressionTextureSampleParameter2D,parameter_name=name,
                    texture=LIB.load_asset(default_path),
                    sampler_type=u.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
        connect(coords,'',sample,'UVs');samples.append(sample)
    weight=node(mat,u.MaterialExpressionScalarParameter,parameter_name='PlanProxyBlend',default_value=0.)
    dither=node(mat,u.MaterialExpressionMaterialFunctionCall,material_function=LIB.load_asset('/Engine/Functions/Engine_MaterialFunctions02/Utility/DitherTemporalAA'))
    inputs=list(ML.get_material_expression_input_names(dither))
    connect(weight,'',dither,next(p for p in inputs if 'Alpha' in str(p)))
    zero=node(mat,u.MaterialExpressionConstant,r=0.)
    connect(zero,'',dither,next(p for p in inputs if 'Random' in str(p)))
    blend=node(mat,u.MaterialExpressionLinearInterpolate)
    connect(samples[0],'RGB',blend,'A');connect(samples[1],'RGB',blend,'B');connect(dither,'',blend,'Alpha')
    # Preserve the captured height so live lower shelves cannot cover top beams.
    depth=node(mat,u.MaterialExpressionTextureSampleParameter2D,parameter_name='DepthTexture',
               texture=LIB.load_asset(default_path),sampler_type=u.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR,
               mip_value_mode=u.TextureMipValueMode.TMVM_MIP_LEVEL)
    connect(coords,'',depth,'UVs');connect(zero,'',depth,'Level')
    plane_z=node(mat,u.MaterialExpressionScalarParameter,parameter_name='CaptureZ',default_value=3002.1)
    pdo=node(mat,u.MaterialExpressionCustom,code='return max(0.0, PlaneZ - max(Height, 2.1));',output_type=u.CustomMaterialOutputType.CMOT_FLOAT1)
    inputs=[]
    for name in ('Height','PlaneZ'):
        item=u.CustomInput();item.set_editor_property('input_name',name);inputs.append(item)
    pdo.set_editor_property('inputs',inputs)
    height=node(mat,u.MaterialExpressionLinearInterpolate)
    floor=node(mat,u.MaterialExpressionConstant,r=2.1)
    connect(floor,'',height,'A');connect(depth,'R',height,'B');connect(dither,'',height,'Alpha')
    connect(height,'',pdo,'Height');connect(plane_z,'',pdo,'PlaneZ')
    connect(pdo,'',attributes,'PixelDepthOffset')
    valid=node(mat,u.MaterialExpressionCustom,code='return step(-1000.0, Height) * step(0.00001, dot(Color, Color));',output_type=u.CustomMaterialOutputType.CMOT_FLOAT1)
    inputs=[]
    for name in ('Color','Height'):
        item=u.CustomInput();item.set_editor_property('input_name',name);inputs.append(item)
    valid.set_editor_property('inputs',inputs)
    connect(blend,'',valid,'Color');connect(depth,'R',valid,'Height');connect(valid,'',attributes,'OpacityMask')
    decal=node(mat,u.MaterialExpressionDBufferTexture,DBufferTextureId=u.DBufferTextureId.DBT_A)
    compose=node(mat,u.MaterialExpressionCustom,code='return Baked * DBuffer.a + DBuffer.rgb;',output_type=u.CustomMaterialOutputType.CMOT_FLOAT3)
    inputs=[]
    for name in ('Baked','DBuffer'):
        item=u.CustomInput();item.set_editor_property('input_name',name);inputs.append(item)
    compose.set_editor_property('inputs',inputs)
    connect(blend,'',compose,'Baked');connect(decal,'',compose,'DBuffer')
    connect(compose,'',attributes,'EmissiveColor')
    # The parent uses a neutral default; per-tile MICs bind linear HDR textures.
    errors=ML.recompile_material(mat)
    assert not errors,list(errors)
    assert LIB.save_loaded_asset(mat,False)
    height_mat=asset('Materials/M_BakeDepthHeight',u.Material,u.MaterialFactoryNew())
    ML.delete_all_material_expressions(height_mat)
    height_mat.set_editor_property('shading_model',u.MaterialShadingModel.MSM_UNLIT)
    height_mat.set_editor_property('allow_negative_emissive_color',True)
    src=node(height_mat,u.MaterialExpressionTextureSampleParameter2D,parameter_name='SceneDepthTexture',
             texture=LIB.load_asset(default_path),sampler_type=u.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    z=node(height_mat,u.MaterialExpressionScalarParameter,parameter_name='CaptureZ',default_value=3002.1)
    sub=node(height_mat,u.MaterialExpressionSubtract)
    connect(z,'',sub,'A');connect(src,'R',sub,'B')
    assert ML.connect_material_property(sub,'',u.MaterialProperty.MP_EMISSIVE_COLOR)
    assert not ML.recompile_material(height_mat)
    assert LIB.save_loaded_asset(height_mat,False)
    return hidden,mat

def write_mesh(target,dynamic,source=None):
    editor=u.get_editor_subsystem(u.StaticMeshEditorSubsystem)
    if target.get_num_lods()>1:assert editor.remove_lods(target)
    options=u.GeometryScriptCopyMeshToAssetOptions(enable_recompute_normals=False,enable_recompute_tangents=True,
        replace_materials=False,clean_assigned_materials=False,
        generate_lightmap_u_vs=u.GeometryScriptGenerateLightmapUVOptions.DO_NOT_GENERATE_LIGHTMAP_U_VS)
    _,outcome=u.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(dynamic,target,options,u.GeometryScriptMeshWriteLOD(lod_index=0),use_section_materials=False)
    assert outcome==u.GeometryScriptOutcomePins.SUCCESS
    build=editor.get_lod_build_settings(target,0);build.recompute_normals=False;build.use_full_precision_u_vs=True;build.generate_lightmap_u_vs=False
    editor.set_lod_build_settings(target,0,build)
    assert editor.set_lod_screen_sizes(target,[1.])
    if source:geo.preserve_collision_and_bounds(target,source)
    assert LIB.save_loaded_asset(target,False)

def geometry():
    manifest=json.loads((ROOT/'Content/GHSTwinUI/data/plan-proxy.json').read_text())
    rows=[]
    for row in manifest['meshes']:
        if 'Presentation_CargoMid' in row['source']:continue
        source=LIB.load_asset(row['source']);digest=geo.file_hash(ROOT,row['source'])
        targets={}
        for mode in ('Blend','Simple'):
            path=DEST+'/'+mode+'/Meshes/'+source.get_name()
            if LIB.does_asset_exist(path):
                target=LIB.load_asset(path);assert LIB.get_metadata_tag(target,'GHS.Basemap.Owner')==OWNER
            else:target=LIB.duplicate_asset(row['source'],path);LIB.set_metadata_tag(target,'GHS.Basemap.Owner',OWNER)
            dynamic=read_lod(source,3);geo.mark_original(dynamic)
            if mode=='Simple':
                for face in range(dynamic.get_triangle_count()-1,-1,-1):
                    role,valid=u.GeometryScript_Materials.get_triangle_material_id(dynamic,face);assert valid
                    if role<3:u.GeometryScript_MeshEdits.delete_triangle_from_mesh(dynamic,face,True)
                if dynamic.get_triangle_count()==0:
                    # A masked-out triangle keeps joint mesh/collision contracts valid.
                    geo.append_proxy(dynamic,[(0,(-1.,0.),(-.01,-.01,.01,.01),0.)])
                    zero=u.GeometryScriptUVTriangle((0,0),(0,0),(0,0))
                    for face in range(dynamic.get_triangle_count()):u.GeometryScript_UVs.set_mesh_triangle_u_vs(dynamic,2,face,zero,True)
            target.set_editor_property('static_materials',list(source.static_materials))
            write_mesh(target,dynamic,source)
            assert geo.file_hash(ROOT,row['source'])==digest
            targets[mode.lower()]=path
        rows.append({'source':row['source'],**targets,'requiresInventory':row['requiresInventory'],
                     'keepOriginalSlots':[3,4,5,6] if row['requiresInventory'] else []})
    plane_path=DEST+'/Meshes/SM_PlanTile'
    if LIB.does_asset_exist(plane_path):
        plane=LIB.load_asset(plane_path);assert LIB.get_metadata_tag(plane,'GHS.Basemap.Owner')==OWNER
    else:
        plane=LIB.duplicate_asset('/Engine/BasicShapes/Plane',plane_path)
        LIB.set_metadata_tag(plane,'GHS.Basemap.Owner',OWNER)
    plane.static_materials=[u.StaticMaterial(material_interface=LIB.load_asset(DEST+'/Materials/M_PlanBasemap'))]
    d=u.DynamicMesh();geo.append_proxy(d,[(0,(-1,0),(-50,-50,50,50),0.)]);write_mesh(plane,d)
    result={'schemaVersion':1,'meshes':rows,'materials':manifest['materials'],'tileMesh':plane.get_path_name().split('.')[0]}
    out=ROOT/'Saved/GHSPlanBasemap';out.mkdir(parents=True,exist_ok=True)
    (out/'geometry.json').write_text(json.dumps(result,indent=2),encoding='utf8')
    return result

def finish(tiles_path=None):
    assert not u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world(), 'End PIE before binding assets.'
    result=json.loads((ROOT/'Saved/GHSPlanBasemap/geometry.json').read_text())
    baked=json.loads(Path(tiles_path or ROOT/'Saved/GHSPlanBasemap/tiles.json').read_text())
    assert baked.get('success'),baked.get('error')
    parent=LIB.load_asset(DEST+'/Materials/M_PlanBasemap');tiles=[]
    for index,row in enumerate(baked['tiles']):
        mi=asset('Materials/MI_PlanTile_'+str(index).zfill(3),u.MaterialInstanceConstant,u.MaterialInstanceConstantFactoryNew())
        ML.set_material_instance_parent(mi,parent)
        for key,param in (('ground','GroundTexture'),('static','StaticTexture'),('depth','DepthTexture')):
            texture=LIB.load_asset(row[key]);assert texture
            # UE 5.8's setter currently returns false even after applying the
            # value. Validate the actual parameter instead of that return flag.
            ML.set_material_instance_texture_parameter_value(mi,param,texture)
            assert ML.get_material_instance_texture_parameter_value(mi,param)==texture
        a,b,c,d=row['uv']
        uv=u.LinearColor(a,b,c-a,d-b)
        ML.set_material_instance_vector_parameter_value(mi,'TileUV',uv)
        assert ML.get_material_instance_vector_parameter_value(mi,'TileUV')==uv
        ML.update_material_instance(mi);assert LIB.save_loaded_asset(mi,False)
        ML.set_material_instance_scalar_parameter_value(mi,'CaptureZ',row['capture_z'])
        ML.update_material_instance(mi);assert LIB.save_loaded_asset(mi,False)
        tiles.append({'material':mi.get_path_name().split('.')[0],'center':[row['center'][0],row['center'][1],row['capture_z']],'size':row['size']})
    result['tiles']=tiles
    (ROOT/'Content/GHSTwinUI/data/plan-basemap.json').write_text(json.dumps(result,indent=2),encoding='utf8')
    return result

def main():
    materials();return geometry()
