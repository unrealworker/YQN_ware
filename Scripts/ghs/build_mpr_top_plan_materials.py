"""Build private 2D highest-occupied-column materials; explicitly call main().

Only the four Inventory_Rack entries in plan-proxy.json change. Their old
PlanProxyTrial materials, source palette, floor, capacity and steel materials
remain intact. Mesh builders can run before or after this script.
"""
from copy import deepcopy
import hashlib
import json
from pathlib import Path

import unreal as u

from mpr_top_inventory_mask import MASK_CODE


SOURCE = '/Game/GHSZcoolSmartFactory/PlanProxyTrial/Materials'
DEST = '/Game/GHSZcoolSmartFactory/PlanProxyTrial/MPRTop/Materials'
OWNER = 'ghs-mpr-top-inventory-v1'
TAG = 'GHS.MPRTopInventory.'
ROLES = ('Cobalt', 'Cargo', 'CargoSeam', 'Charcoal')
DESCRIPTION = '2D highest known occupied slot per column; integer-restored 18-bit words'


def asset_hash(root, package):
    assert package.startswith('/Game/') and '.' not in package
    return hashlib.sha256((root/'Content'/(package.removeprefix('/Game/')+'.uasset')).read_bytes()).hexdigest()


def inventory_node(material):
    nodes = [node for node in u.MaterialEditingLibrary.get_material_expressions(material)
             if isinstance(node, u.MaterialExpressionCustom)
             and 'KnownLow' in node.get_editor_property('code')]
    assert len(nodes) == 1, (material.get_path_name(), 'Inventory mask must be unique', len(nodes))
    names = {str(pin.get_editor_property('input_name')) for pin in nodes[0].get_editor_property('inputs')}
    assert names == {'PreviousMask', 'LocalSlot', 'OccupiedLow', 'OccupiedHigh', 'KnownLow', 'KnownHigh'}
    return nodes[0]


def preserved_signature(material):
    """Check graph nodes, custom code outside the mask, output links and values."""
    ml = u.MaterialEditingLibrary
    expressions = list(ml.get_material_expressions(material))
    nodes = sorted((node.get_name(), node.get_class().get_name()) for node in expressions)
    other_custom = sorted((node.get_name(), node.get_editor_property('code')) for node in expressions
                          if isinstance(node, u.MaterialExpressionCustom)
                          and 'KnownLow' not in node.get_editor_property('code'))
    names = sorted(str(name) for name in ml.get_scalar_parameter_names(material))
    assert 'InventoryMaskVersion' in names and 'PlanProxyBlend' in names
    scalar_values = {name: ml.get_material_default_scalar_parameter_value(material, name) for name in names}
    assert scalar_values['InventoryMaskVersion'] == 1.
    links = {}
    for name in ('MP_BASE_COLOR', 'MP_METALLIC', 'MP_SPECULAR', 'MP_ROUGHNESS', 'MP_NORMAL',
                 'MP_EMISSIVE_COLOR', 'MP_OPACITY_MASK', 'MP_WORLD_POSITION_OFFSET', 'MP_AMBIENT_OCCLUSION'):
        prop = getattr(u.MaterialProperty, name)
        node = ml.get_material_property_input_node(material, prop)
        links[name] = (node.get_name() if node else None,
                       str(ml.get_material_property_input_node_output_name(material, prop)))
    return {'nodes': nodes, 'other_custom': other_custom, 'scalars': scalar_values, 'links': links,
            'blend_mode': str(material.get_editor_property('blend_mode')),
            'two_sided': material.get_editor_property('two_sided')}


def build_material(root, source, target):
    library, ml = u.EditorAssetLibrary, u.MaterialEditingLibrary
    source_material = library.load_asset(source)
    assert isinstance(source_material, u.Material), source
    source_hash = asset_hash(root, source)
    original_code = inventory_node(source_material).get_editor_property('code')
    signature = preserved_signature(source_material)
    if library.does_asset_exist(target):
        material = library.load_asset(target)
        for key, value in {'Owner': OWNER, 'Source': source, 'SourceHash': source_hash}.items():
            assert library.get_metadata_tag(material, TAG+key) == value, (target, key)
    else:
        material = library.duplicate_asset(source, target)
        assert isinstance(material, u.Material), target
        # Mark ownership immediately, allowing a failed compile to be retried.
        for key, value in {'Owner': OWNER, 'Source': source, 'SourceHash': source_hash}.items():
            library.set_metadata_tag(material, TAG+key, value)
    assert preserved_signature(material) == signature, 'Unexpected private material graph changes: '+target
    mask = inventory_node(material)
    mask.set_editor_property('code', MASK_CODE)
    mask.set_editor_property('description', DESCRIPTION)
    errors = ml.recompile_material(material)
    assert not errors, (target, list(errors))
    assert inventory_node(material).get_editor_property('code') == MASK_CODE
    assert preserved_signature(material) == signature, 'Non-mask graph properties changed: '+target
    library.set_metadata_tag(material, TAG+'MaskHash', hashlib.sha256(MASK_CODE.encode()).hexdigest())
    assert library.save_loaded_asset(material, only_if_is_dirty=False)
    assert inventory_node(source_material).get_editor_property('code') == original_code
    assert asset_hash(root, source) == source_hash, 'Source material changed: '+source
    return {'source': source, 'target': target, 'source_sha256': source_hash,
            'target_sha256': asset_hash(root, target), 'mask_sha256': hashlib.sha256(MASK_CODE.encode()).hexdigest(),
            'expression_count': len(signature['nodes']), 'preserved_parameters': signature['scalars'],
            'preserved_output_links': signature['links']}


def main():
    assert not u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world(), 'Stop PIE before building materials.'
    root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
    manifest_path = root/'Content/GHSTwinUI/data/plan-proxy.json'
    before_bytes = manifest_path.read_bytes()
    manifest = json.loads(before_bytes)
    original = deepcopy(manifest)
    keys = [key for key in manifest['materials'] if '_Inventory_Rack_' in key]
    expected = {'M_Inventory_Rack_M_Zcool_'+role for role in ROLES}
    assert len(keys) == 4 and {key.rsplit('/', 1)[-1] for key in keys} == expected
    dirty = {package.get_path_name() for package in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()}
    jobs = []
    for key in sorted(keys):
        name = key.rsplit('/', 1)[-1]
        source, target = SOURCE+'/'+name, DEST+'/'+name
        assert manifest['materials'][key] in (source, target), ('Unexpected mapping', key)
        assert source not in dirty and target not in dirty, 'Save/review dirty material before rebuilding.'
        jobs.append((key, source, target))
    rows = []
    for key, source, target in jobs:
        rows.append(build_material(root, source, target))
        manifest['materials'][key] = target
    assert manifest['meshes'] == original['meshes'], 'Mesh rows changed.'
    assert {k:v for k,v in manifest['materials'].items() if k not in keys} == {
        k:v for k,v in original['materials'].items() if k not in keys}
    assert manifest_path.read_bytes() == before_bytes, 'Manifest changed concurrently.'
    manifest_path.write_text(json.dumps(manifest, indent=2)+'\n', encoding='utf8')
    result = {'owner': OWNER, 'success': True, 'rule': 'highest-known-occupied-per-column',
              'unknown_visible': False, 'slot_stride': 3, 'word_bits': 18, 'rows': rows}
    output = root/'Saved/GHSPlanProxy/mpr-top/materials.json'
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(result, ensure_ascii=False, indent=2)+'\n', encoding='utf8')
    u.log('MPR_TOP_PLAN_MATERIALS_COMPLETE '+str(output))
    return result
