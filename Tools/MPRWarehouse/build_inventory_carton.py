"""Export original MPR carton and pallet loads separately for instanced inventory rendering."""
import json
from pathlib import Path
import shutil
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).parent))
from mpr_blender_common import Geometry, PALETTE
from mpr_ghs_cargo_geometry_20261112 import add_carton, add_pallet_load, PREVIEW_PALETTE

NAME = 'SM_MPR_F20_Carton'
SOURCE = ROOT / 'SourceAssets/MPR/inventory_carton'
STAGE = ROOT / 'Saved/MPRCartonBuild'


def main():
    binding = json.loads((ROOT / 'Content/GHSTwinUI/data/mpr-bin-inventory.json').read_text('utf-8'))
    size = tuple(cm / 100 for cm in binding['binSize'])
    geometry = Geometry()
    PALETTE.update(PREVIEW_PALETTE)
    for lod, suffix in enumerate(('', '_LOD1', '_LOD2')):
        # FBX import mirrors CAD Y. The resulting mesh has its label on local -Y.
        add_carton(geometry, NAME + suffix, (0, 0, 0), size, lod, facing=1)
    racks = json.loads((ROOT / 'Content/GHSTwinUI/data/mpr-rack-inventory.json').read_text('utf-8'))
    sizes = sorted({tuple(slot['size']) for rack in racks['racks'] for slot in rack['slots']})
    assert len({height for _, _, height in sizes}) == len(sizes)
    names = [NAME]
    for width, depth, height in sizes:
        name = f'SM_MPR_RackLoad_H{round(height * 10000)}'
        names.append(name)
        metres = (width / 100, depth / 100, height / 100)
        for lod, suffix in enumerate(('', '_LOD1', '_LOD2')):
            add_pallet_load(geometry, name + suffix, (0, 0, 0), metres, lod,
                            pallet_height=min(.14, metres[2] * .2))
    result = geometry.export(STAGE, 'inventory_carton')
    SOURCE.mkdir(parents=True, exist_ok=True)
    for row in result['meshes']:
        fbx = ROOT / row['fbx']
        shutil.copyfile(fbx, SOURCE / fbx.name)
    rows = {row['name']: row for row in result['meshes']}
    manifest = []
    for name in names:
        levels = [rows[name + suffix] for suffix in ('', '_LOD1', '_LOD2')]
        manifest.append(dict(name=name, bounds_m=levels[0]['bounds_m'],
                             section_roles=[row['material_roles'] for row in levels],
                             triangles=[row['triangles'] for row in levels]))
    (SOURCE / 'loads.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    main()
