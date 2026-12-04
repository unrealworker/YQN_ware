"""Remove overlapping area from each installed CAD24 rack render LOD."""
import json
from pathlib import Path
import sys

import unreal as u

ROOT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
sys.path.insert(0, str(ROOT / "Scripts/ghs"))
from coplanar_mesh_lod import clean_mesh, read_lod

VARIANTS = ('A', 'A1', 'A_PASS', 'B', 'B_PASS', 'C', 'C_PASS', 'D1')
ROOT_ASSETS = '/Game/GHSZcoolSmartFactory/StorageCapacity/Meshes/'


def slot_roles(mesh):
    """Check every rendered triangle has a single, integral runtime slot ID."""
    result = []
    for level in range(mesh.get_num_lods()):
        dynamic = read_lod(mesh, level)
        roles = set()
        for i in range(dynamic.get_triangle_count()):
            a, b, c, valid = u.GeometryScript_MeshQueries.get_triangle_u_vs(dynamic, 1, i)
            material, ok = u.GeometryScript_Materials.get_triangle_material_id(dynamic, i)
            assert valid and ok
            slot = round(a.x)
            assert all(abs(corner.x - slot) < 0.0001 for corner in [a, b, c])
            roles.add((material, slot))
        result.append(roles)
    return result


def clean(mesh):
    before = slot_roles(mesh)
    # Fixed steel owns steel/pallet contact, including when the pallet is hidden.
    # Within a slot the pallet and all carton surfaces use the same occupancy rank.
    report = clean_mesh(mesh, lambda material, slot: (round(slot) >= 0, material))
    assert before == slot_roles(mesh), mesh.get_name()
    return report


def run(variants=VARIANTS, save=True):
    if save:
        assert not u.EditorLevelLibrary.get_pie_worlds(False), 'Finish the active preview before editing rack assets'
    outputs = {}
    for variant in variants:
        mesh = u.load_asset(ROOT_ASSETS + 'SM_GHS_V2Rack_CAD24_' + variant + '_Capacity')
        assert mesh and mesh.get_num_lods() in (4, 5), variant
        assert mesh.get_outermost() not in u.EditorLoadingAndSavingUtils.get_dirty_content_packages(), variant
        outputs[variant] = clean(mesh)
        if save and any(lod['before'] for lod in outputs[variant]):
            assert u.EditorAssetLibrary.save_loaded_asset(mesh), variant
        u.log('RACK_FACE_CLEAN ' + variant + ' ' + json.dumps(outputs[variant]))
    return outputs


def main():
    return run()


if __name__ == '__main__':
    main()
