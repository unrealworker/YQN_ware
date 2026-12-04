"""Private two-dimensional proxy materials. Never modify authored parents."""
import hashlib
import json
from pathlib import Path
import unreal as u

ROOT=Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
DEST='/Game/GHSZcoolSmartFactory/PlanProxyTrial/Materials'
LIB=u.EditorAssetLibrary
ML=u.MaterialEditingLibrary
OWNER='ghs-plan-proxy-v1'


def asset_hash(package):
    return hashlib.sha256((ROOT/'Content'/(package.removeprefix('/Game/')+'.uasset')).read_bytes()).hexdigest()


def build_material(source):
    digest=asset_hash(source)
    target=DEST+'/'+source.rsplit('/',1)[1]
    if LIB.does_asset_exist(target):
        mat=LIB.load_asset(target)
        assert LIB.get_metadata_tag(mat,'GHS.PlanProxy.Owner')==OWNER
        assert LIB.get_metadata_tag(mat,'GHS.PlanProxy.SourceHash')==digest
        return target
    mat=LIB.duplicate_asset(source,target)
    assert isinstance(mat,u.Material)
    old=ML.get_material_property_input_node(mat,u.MaterialProperty.MP_OPACITY_MASK)
    old_pin=ML.get_material_property_input_node_output_name(mat,u.MaterialProperty.MP_OPACITY_MASK)
    weight=ML.create_material_expression(mat,u.MaterialExpressionScalarParameter,-1000,1400)
    weight.set_editor_property('parameter_name','PlanProxyBlend')
    weight.set_editor_property('default_value',0.)
    dither=ML.create_material_expression(mat,u.MaterialExpressionMaterialFunctionCall,-800,1400)
    dither.set_editor_property('material_function',LIB.load_asset('/Engine/Functions/Engine_MaterialFunctions02/Utility/DitherTemporalAA'))
    inputs=list(ML.get_material_expression_input_names(dither))
    alpha=next(pin for pin in inputs if 'Alpha' in str(pin))
    assert ML.connect_material_expressions(weight,'',dither,alpha)
    zero=ML.create_material_expression(mat,u.MaterialExpressionConstant,-1000,1550)
    zero.set_editor_property('r',0.)
    random=next((pin for pin in inputs if 'Random' in str(pin)),None)
    if random:assert ML.connect_material_expressions(zero,'',dither,random)
    uv=ML.create_material_expression(mat,u.MaterialExpressionTextureCoordinate,-800,1700)
    uv.set_editor_property('coordinate_index',2)
    custom=ML.create_material_expression(mat,u.MaterialExpressionCustom,-500,1400)
    pins=[]
    for name in ('Pattern','Marker'):
        item=u.CustomInput();item.set_editor_property('input_name',name);pins.append(item)
    custom.set_editor_property('inputs',pins)
    custom.set_editor_property('output_type',u.CustomMaterialOutputType.CMOT_FLOAT1)
    custom.set_editor_property('code','return Marker.x > 0.5 ? Pattern : 1.0 - Pattern;')
    custom.set_editor_property('description','Complementary screen-space coverage: UV2=0 original; UV2=1 plan proxy')
    assert ML.connect_material_expressions(dither,'',custom,'Pattern')
    assert ML.connect_material_expressions(uv,'',custom,'Marker')
    result=custom
    if old:
        result=ML.create_material_expression(mat,u.MaterialExpressionMultiply,-150,1400)
        assert ML.connect_material_expressions(old,old_pin,result,'A')
        assert ML.connect_material_expressions(custom,'',result,'B')
    assert ML.connect_material_property(result,'',u.MaterialProperty.MP_OPACITY_MASK)
    mat.set_editor_property('blend_mode',u.BlendMode.BLEND_MASKED)
    mat.set_editor_property('used_with_instanced_static_meshes',True)
    # Original normal/base-colour/roughness remain untouched. Proxy planes face up.
    errors=ML.recompile_material(mat)
    assert not errors,(target,list(errors))
    LIB.set_metadata_tag(mat,'GHS.PlanProxy.Owner',OWNER)
    LIB.set_metadata_tag(mat,'GHS.PlanProxy.SourceHash',digest)
    assert LIB.save_loaded_asset(mat,only_if_is_dirty=False)
    assert asset_hash(source)==digest
    return target


def main():
    assert not u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world()
    sources=['/Game/GHSZcoolSmartFactory/Materials/M_Zcool_'+name for name in ('Porcelain','Cobalt')]
    for mode in ('Inventory','Capacity'):
        for group,colours in (('Floor',('Cobalt','Cargo','CargoSeam')),('Rack',('Cobalt','Cargo','CargoSeam','Charcoal'))):
            for colour in colours:
                source='/Game/GHSZcoolSmartFactory/CAD24/Materials/M_'+mode+'_'+group+'_M_Zcool_'+colour
                if LIB.does_asset_exist(source):sources.append(source)
    mapping={source:build_material(source) for source in sources}
    out=ROOT/'Saved/GHSPlanProxy';out.mkdir(parents=True,exist_ok=True)
    (out/'materials.json').write_text(json.dumps(mapping,indent=2),encoding='utf8')
    meshes=json.loads((out/'meshes.json').read_text(encoding='utf8'))['rows']
    manifest={'schemaVersion':1,'meshes':[
        {key:row[key] for key in ('source','blend','simple','requiresInventory')} for row in meshes],
        'materials':mapping}
    for row in manifest['meshes']:
        assert all(LIB.does_asset_exist(row[key]) for key in ('source','blend','simple'))
    (ROOT/'Content/GHSTwinUI/data/plan-proxy.json').write_text(json.dumps(manifest,indent=2),encoding='utf8')
    return mapping

if __name__=='__main__':main()
