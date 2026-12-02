"""Prepare the 1120 rack-only delta, preserving the accepted clearance transforms."""
import argparse
from collections import Counter
from copy import deepcopy
import hashlib
import json
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASE = ROOT / 'SourceAssets/MPR'
OUT = BASE / 'cad_revision_1120'
SOURCE = Path(r'D:/Data/仓库数据/MPR/平面布局图_MPR规划图V1.1_ALL-IN-ONE_1120.dxf')
HASH = '34caad0073afbe9de51ce563815f03fe4701f44c7ff0e2c932e71f0694e9aa2b'
INCH = 0.0254
RACK_BLOCKS = {'RACK_42D_144B': 150, 'RACK_42D_192B': 198}


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def model_racks(path):
    """Read only modelspace plan racks and attached ATTRIBs from the mixed-encoding ASCII DXF."""
    from audit_mpr_rack_spec_20261112 import MixedDxfStream, ezdxf
    stream = MixedDxfStream(path)
    try:
        doc = ezdxf.read(stream)
    finally:
        stream.file.close()
    for ent in doc.modelspace().query('INSERT[layer=="W_RACK"]'):
        if ent.dxf.name in RACK_BLOCKS:
            yield dict(handle=ent.dxf.handle, block=ent.dxf.name, position=list(ent.dxf.insert),
                       rotation=ent.dxf.get('rotation', 0), scale=[ent.dxf.get(axis+'scale', 1) for axis in 'xyz'],
                       color=str(ent.dxf.get('color', 256)),
                       attributes={a.dxf.tag: a.dxf.text for a in ent.attribs})


def mesh_transform(r):
    x, y, z = r['position']
    half_span = RACK_BLOCKS[r['block']] / 2
    angle = math.radians(r['rotation'])
    center = [(x - 12800 + 21 * math.cos(angle) - half_span * math.sin(angle)) * INCH,
              (y - 8000 + 21 * math.sin(angle) + half_span * math.cos(angle)) * INCH]
    yaw = -angle - math.pi / 2
    return dict(translation_cm=[round(center[0]*100, 5), round(-center[1]*100, 5), round(z*2.54, 5)],
                rotation_xyzw=[0, 0, round(math.sin(yaw/2), 10), round(math.cos(yaw/2), 10)],
                scale=[1, 1, 1])


def prepare(racks):
    clearance = read(BASE / 'rack_clearance_20261112/placement_plan.json')
    prior = {r['source_handle']: r for r in clearance['instances']}
    specs = {r['source_handle']: r for r in read(BASE / 'interior_cad_20261112/racks/placement_manifest.json')['instances']}
    changes, added, held = [], [], []
    rows = {r['handle']: r for r in racks if 5400 <= r['position'][0] <= 20200 and 4200 <= r['position'][1] <= 11400}
    assert len(rows) == 2896 and prior.keys() <= rows.keys() and prior.keys() == specs.keys()
    for handle, r in sorted(rows.items()):
        attrs = r['attributes']
        pose = mesh_transform(r)
        assert r['scale'] == [1, 1, 1]
        if handle not in prior:
            assert r['block'] == 'RACK_42D_144B' and r['rotation'] == 90
            assert (r['color'], attrs['BEAM_CODE_01']) in {('0',''), ('4','L1~L10:b14b')}
            x, y, z = r['position']
            added.append(dict(source_handle=handle, source_block=r['block'], color_aci=int(r['color']),
                              attributes=attrs, source_insert_inches=r['position'], rotation_cad_deg=r['rotation'],
                              insert_local_m=[round((x-12800)*INCH, 6), round((y-8000)*INCH, 6), z*INCH],
                              new_mesh=None, transform=pose, status='awaiting_family_confirmation'))
            continue
        old = prior[handle]
        origin = old['original_transform']
        # Legacy metre coordinates are rounded. Quaternion sign is equivalent.
        assert math.dist(origin['translation_cm'], pose['translation_cm']) < .15, handle
        dot = sum(a*b for a,b in zip(origin['rotation_xyzw'], pose['rotation_xyzw']))
        assert abs(abs(dot)-1) < 1e-6, handle
        old_aci = specs[handle]['basis'].get('aci')
        if old['family'] == '20' and r['color'] == '6' and old_aci == 4:
            assert attrs['BEAM_CODE_01']=='L1:p61b' and attrs['BEAM_CODE_02']=='L4~L20:b14b'
            replacement = old['mesh'].replace('_F20_', '_F17P1_')
            assert replacement != old['mesh']
            changes.append(dict(source_handle=handle, old_mesh=old['mesh'], new_mesh=replacement,
                                actor_guid=old['actor_guid'], actor_label=old['actor_label'],
                                transform=old['proposed_transform'], clearance_offset_cad_m=old['displacement_cad_m']))
        if old['family']=='9' and r['color']=='2' and attrs['BEAM_CODE_01']=='L1~L19:b14b':
            held.append(handle)
    assert len(changes)==len(held)==12 and Counter(a['color_aci'] for a in added)=={0:23,4:6}
    mesh_names = {r['mesh'] for r in prior.values()}
    assert all(row['new_mesh'] in mesh_names for row in changes)
    return dict(schema_version=1, source_dxf=SOURCE.name, source_sha256=HASH,
                baseline_plan='SourceAssets/MPR/rack_clearance_20261112/placement_plan.json',
                original_count=len(prior), source_count=len(rows),
                retained_shifted_rows=clearance['summary']['moved_rows'],
                retained_shifted_modules=clearance['summary']['moved_instances'],
                plan_block=dict(outer_m=[3.81,1.0668], clear_span_m=3.6576,
                                block_polyline_handles=['1B3A5C','1B3A5D','1B3A5E','1B3A5F']),
                specification_audit=dict(
                    lower_plan_labels=['2D6E80','2D6E81','2D6E82','2D6E83','2D6E84','2D6E85','2D6E86','2D934C'],
                    leader_handles=['2D6E79','2D6E7A','2D6E7B','2D6E7C','2D6E7D','2D6E7E','2D6E7F','2D934B'],
                    elevation_insert='2DA39F',
                    elevation_titles={'16':'26621C','17+1':'26621D','20':'26621E','9':'26621F','5':'266112','7':'267784'},
                    findings=[
                        'Eight leaders below the plan terminate on older storage rows. None terminate on the new 29.',
                        'The 23 top-level BYBLOCK modules carry no beam codes and face multiple storage families.',
                        'Six GZ01-GZ06 modules use ACI4, SMALL and L1~L10:b14b. The matching-color elevation shows F20.',
                        'The six documented families all have 360-inch uprights; the new group has no explicit upright height.',
                        'Mirrored block 3AC6A0 is also inserted ten times in the six-family elevation detail.'
                    ]),
                replacements=changes, additions=[], pending_additions=added, retained_f9_with_l19_attributes=held)


def resolve_clearance(plan, operations):
    """Move each new CAD bank as a unit; never move an established storage row."""
    from plan_mpr_rack_clearance_20261112 import load_inputs, corners
    from shapely.affinity import translate
    from shapely.geometry import box, LineString, Polygon
    from shapely.ops import unary_union

    _, baseline, _, _, _, columns, fixed = load_inputs()
    components = {(a['guid'], c['name']): c for a in baseline['baseline']['actors'] for c in a['components']}
    retired = {}
    for item in operations['removals']:
        retired.setdefault(item['mesh'], []).append(item['position_m'])
    obstacles = []
    for obstacle in columns + fixed:
        # Existing 1120 floor marking 2E94B5 is painted ground, without a solid envelope.
        if obstacle['id'] == 'B35C99C84272AB934E69C7ABDDEFAE5A:HierarchicalInstancedStaticMesh:3':
            continue
        if obstacle.get('mesh'):
            name = obstacle['mesh'].rsplit('.', 1)[-1]
            component = components[obstacle['actor_guid'], obstacle['component_name']]
            xyz = component['instance_transforms'][obstacle['instance_index']]['translation_cm']
            position = (xyz[0]/100, -xyz[1]/100, xyz[2]/100)
            if any(math.dist(position, p) < .01 for p in retired.get(name, [])):
                continue
        obstacles.append(Polygon(obstacle.get('polygon_points') or corners(obstacle)))
    obstacles.extend(box(*row['aabb_m']) for row in operations['footprints'])
    obstacles.extend(LineString(row['ends_m']).buffer(row['width_m']/2, cap_style=2)
                     for row in operations['runs'])
    existing = read(BASE/'rack_clearance_20261112/placement_plan.json')['instances']
    stored = []
    for rack in existing:
        (left, right), (bottom, top) = rack['proposed_bounds_cad_m']
        stored.append(box(left, bottom, right, top))
    building = Polygon(baseline['layout']['footprint_outline_m'])
    checks = []
    for color in (0, 4):
        bank = [r for r in plan['pending_additions'] if r['color_aci'] == color]
        rectangles = []
        for row in bank:
            x, y, _ = row['transform']['translation_cm']
            rectangles.append(box(x/100-1.905, -y/100-.5334, x/100+1.905, -y/100+.5334))
        source = unary_union(rectangles)
        # Preserve the project's established up-to-2m aisle to the existing racks.
        near = [p for p in obstacles if p.distance(source) <= 3]
        for rack in stored:
            distance = rack.distance(source)
            if distance <= 5:
                near.append(rack.buffer(max(0, min(2, distance)-.000001), join_style=2))
        raw_contacts = sum(source.intersects(p) for p in near)
        offsets = [0] + [sign * mm / 1000 for mm in range(1,3001) for sign in (-1,1)]
        for offset in offsets:
            moved = translate(source, yoff=offset)
            if building.covers(moved) and all(moved.disjoint(p) for p in near):
                break
        else:
            raise ValueError(f'No clear position for new rack bank ACI {color} within three metres')
        for row in bank:
            row['cad_transform'] = deepcopy(row['transform'])
            row['clearance_offset_cad_m'] = [0, offset]
            row['transform']['translation_cm'][1] = round(row['transform']['translation_cm'][1]-offset*100, 5)
        checks.append(dict(color_aci=color, count=len(bank), raw_obstacle_contacts=raw_contacts,
                           offset_cad_y_m=offset, final_contacts=0))
    plan['clearance'] = dict(grid_m=.001, obstacles='Retained native obstacles, buffered columns and door approaches, existing rack aisles, revised operation footprints and conveyor runs.', banks=checks)


def save(plan):
    resolve_clearance(plan, read(OUT/'operations_patch.json'))
    OUT.mkdir(exist_ok=True)
    (OUT/'rack_patch.json').write_text(json.dumps(plan, indent=2, ensure_ascii=False)+'\n', encoding='utf8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=SOURCE)
    args = parser.parse_args()
    with args.source.open('rb') as stream:
        assert hashlib.file_digest(stream, 'sha256').hexdigest()==HASH
    save(prepare(model_racks(args.source)))
