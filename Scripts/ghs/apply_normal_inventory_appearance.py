"""Apply the normal warehouse's stock appearance to the active CAD24 and MPR stock assets.

Run via the UE PythonScript commandlet. All edits are restricted to cargo packages.
"""
import hashlib
import json
from pathlib import Path
import sys

import unreal as ue

ROOT = Path(ue.Paths.convert_relative_path_to_full(ue.Paths.project_dir())).resolve()
sys.path.insert(0, str(ROOT / 'Tools/MPRWarehouse'))
from import_inventory_carton import NORMAL_MATERIALS, apply_carton_materials

CAD = '/Game/GHSZcoolSmartFactory/CAD24/Materials/'
PLAN = '/Game/GHSZcoolSmartFactory/PlanProxyTrial/Materials/'
TOP = '/Game/GHSZcoolSmartFactory/PlanProxyTrial/MPRTop/Materials/'
NORMAL = '/Game/GHSNormalWarehouse/Materials/M_GHN_'
ML = ue.MaterialEditingLibrary
LIB = ue.EditorAssetLibrary
BASE = ue.MaterialProperty.MP_BASE_COLOR
DESCRIPTION = 'Normal warehouse carton surface'

# Single-face plan proxies omit the physical carton boundaries. Limit their
# representation to a few filtered seams; let subpixel details fade at overview.
PLAN_CODE = """
float3 surface = Base * (1.0 + (Random * 2.0 - 1.0) * Variation);
if (abs(Marker.x - 1.0) + abs(Marker.y) > 0.0001) return surface;
float2 cell = UV * CellCount;
float2 pixel = max(fwidth(cell), 0.0001);
float2 distanceToLine = abs(frac(cell + 0.5) - 0.5);
float2 coverage = saturate((0.5 * pixel + 0.011 - distanceToLine) / pixel)
            * saturate(0.022 / pixel) * (1.0 - smoothstep(0.08, 0.22, pixel));
return lerp(surface, Seam, max(coverage.x, coverage.y));
"""


def digest(path):
    file = ROOT / 'Content' / (path.removeprefix('/Game/') + '.uasset')
    return hashlib.sha256(file.read_bytes()).hexdigest()


def make_node(material, cls, **properties):
    node = ML.create_material_expression(material, cls)
    for key, value in properties.items():
        node.set_editor_property(key, value)
    return node


def carton_color(material, source, seam, tint, cols):
    old = ML.get_material_property_input_node(material, BASE)
    if isinstance(old, ue.MaterialExpressionCustom) and old.get_editor_property('description') == DESCRIPTION:
        return
    assert old == tint, material.get_path_name()
    inputs = {
        'Base': tint,
        'Random': make_node(material, ue.MaterialExpressionPerInstanceRandom),
        'Variation': make_node(material, ue.MaterialExpressionScalarParameter, parameter_name='Variation',
                               default_value=ML.get_material_default_scalar_parameter_value(source, 'Variation')),
        'Marker': make_node(material, ue.MaterialExpressionTextureCoordinate, coordinate_index=2),
        'UV': make_node(material, ue.MaterialExpressionTextureCoordinate, coordinate_index=0),
        'CellCount': make_node(material, ue.MaterialExpressionConstant, r=float(cols)),
        'Seam': make_node(material, ue.MaterialExpressionConstant3Vector,
                          constant=ML.get_material_default_vector_parameter_value(seam, 'SurfaceTint')),
    }
    pins = []
    for name in inputs:
        pin = ue.CustomInput()
        pin.set_editor_property('input_name', name)
        pins.append(pin)
    custom = make_node(material, ue.MaterialExpressionCustom, code=PLAN_CODE, description=DESCRIPTION,
                       output_type=ue.CustomMaterialOutputType.CMOT_FLOAT3, inputs=pins)
    for pin, node in inputs.items():
        assert ML.connect_material_expressions(node, '', custom, pin)
    assert ML.connect_material_property(custom, '', BASE)


def stock_graph(material):
    """Snapshot the live inventory and capacity outputs before touching surface parameters."""
    props = (ue.MaterialProperty.MP_OPACITY_MASK, ue.MaterialProperty.MP_WORLD_POSITION_OFFSET)
    links = [ML.get_material_property_input_node(material, prop) for prop in props]
    codes = {node.get_name(): node.get_editor_property('code') for node in ML.get_material_expressions(material)
             if isinstance(node, ue.MaterialExpressionCustom) and node.get_editor_property('description') != DESCRIPTION}
    return links, codes, material.get_editor_property('blend_mode')


def apply_material(path, role, references, parent_hash=None):
    material = ue.load_asset(path)
    reference = references[role]
    previous = stock_graph(material)
    source_values = {str(name): ML.get_material_default_scalar_parameter_value(reference, name)
                     for name in ('Roughness', 'Metallic', 'Specular')}
    tint = None
    changed = False
    for node in ML.get_material_expressions(material):
        if isinstance(node, ue.MaterialExpressionVectorParameter) and str(node.get_editor_property('parameter_name')) == 'SurfaceTint':
            tint = node
            value = ML.get_material_default_vector_parameter_value(reference, 'SurfaceTint')
        elif isinstance(node, ue.MaterialExpressionScalarParameter) and str(node.get_editor_property('parameter_name')) in source_values:
            value = source_values[str(node.get_editor_property('parameter_name'))]
        else:
            continue
        if node.get_editor_property('default_value') != value:
            node.set_editor_property('default_value', value)
            changed = True
    assert tint, path
    if role == 'Cargo' and ML.get_material_property_input_node(material, BASE) == tint:
        carton_color(material, reference, references['CargoSeam'], tint, 3 if '_Floor_' in path else 2)
        changed = True
    if changed:
        errors = ML.recompile_material(material)
        assert not errors, (path, list(errors))
    if parent_hash:
        tag, value = parent_hash
        if LIB.get_metadata_tag(material, tag) != value:
            LIB.set_metadata_tag(material, tag, value)
            changed = True
    assert stock_graph(material) == previous, path
    if changed:
        assert LIB.save_loaded_asset(material, only_if_is_dirty=False)
    assert ML.get_material_default_vector_parameter_value(material, 'SurfaceTint') == ML.get_material_default_vector_parameter_value(reference, 'SurfaceTint')
    return changed


def main():
    references = {role: ue.load_asset(NORMAL + name) for role, name in NORMAL_MATERIALS.items()}
    changed = 0
    for kind in ('Floor', 'Rack'):
        roles = ('Cargo', 'CargoSeam') if kind == 'Floor' else tuple(references)
        for mode in ('Capacity', 'Inventory'):
            for role in roles:
                name = f'M_{mode}_{kind}_M_Zcool_{role}'
                changed += apply_material(CAD + name, role, references)
                changed += apply_material(PLAN + name, role, references, ('GHS.PlanProxy.SourceHash', digest(CAD + name)))
                if kind == 'Rack' and mode == 'Inventory':
                    changed += apply_material(TOP + name, role, references, ('GHS.MPRTopInventory.SourceHash', digest(PLAN + name)))

    loads = json.loads((ROOT / 'SourceAssets/MPR/inventory_carton/loads.json').read_bytes())
    for load in loads:
        mesh = ue.load_asset('/Game/MPRWarehouse/Inventory/' + load['name'])
        before = [slot.material_interface for slot in mesh.static_materials]
        apply_carton_materials(mesh)
        after = [slot.material_interface for slot in mesh.static_materials]
        if after != before:
            assert LIB.save_loaded_asset(mesh, only_if_is_dirty=False)
            changed += 1
        for slot, old in zip(mesh.static_materials, before):
            role = str(slot.get_editor_property('imported_material_slot_name')).removeprefix('M_Zcool_').split('.')[0]
            assert slot.material_interface == references.get(role, old), (load['name'], role)
    ue.log(f'NORMAL_STOCK_APPEARANCE_COMPLETE checked=23 materials,{len(loads)} cargo meshes changed={changed}')


if __name__ == '__main__':
    main()
