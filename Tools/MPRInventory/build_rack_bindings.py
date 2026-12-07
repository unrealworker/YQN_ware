"""Build MPR rack identities from the 1130 drawing and beam ledger and a warehouse 66 snapshot.

The committed map contains identity and geometry only. Inventory is evaluated
from the active snapshot at runtime. All geometry is in UE centimetres.
"""
import argparse
from collections import defaultdict
import hashlib
import json
import math
from pathlib import Path
import re
import sys

import openpyxl


ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / 'SourceAssets/MPR'
DEFAULT_DRAWING = Path('D:/EdgeDownload/平面布局图_MPR规划图V1.1_ALL-IN-ONE_1130.dxf')
OUTPUT = ROOT / 'Content/GHSTwinUI/data/mpr-rack-inventory.json'
sys.path.insert(0, str(ROOT / 'Tools/MPRWarehouse'))
from prepare_cad1120_racks import model_racks, mesh_transform, read


def locations(path):
    """Read the native compact snapshot a bounded piece at a time."""
    decoder = json.JSONDecoder()
    with path.open(encoding='utf-8-sig') as stream:
        chunk = stream.read(1024 * 1024)
        marker = re.search(r'"locations"\s*:\s*\[', chunk)
        if not marker:
            raise ValueError('Expected the native warehouse snapshot format')
        header = json.loads(chunk[:marker.start()].rstrip().removesuffix(',') + '}')
        if str(header['warehouse_id']) != '66':
            raise ValueError('MPR requires warehouse 66')
        pos = marker.end()
        while True:
            if pos + 65536 >= len(chunk):
                chunk = chunk[pos:] + stream.read(1024 * 1024)
                pos = 0
            while pos < len(chunk) and chunk[pos] in ' \n\t\r,':
                pos += 1
            if pos < len(chunk) and chunk[pos] == ']':
                return
            try:
                record, pos = decoder.raw_decode(chunk, pos)
            except json.JSONDecodeError:
                extra = stream.read(1024 * 1024)
                if not extra:
                    raise
                chunk = chunk[pos:] + extra
                pos = 0
                continue
            yield record


def beam_rows(path):
    book = openpyxl.load_workbook(path, read_only=True, data_only=True)
    try:
        rows = book['rack_beams'].values
        headers = next(rows)
        for values in rows:
            yield dict(zip(headers, values))
    finally:
        book.close()


def scene_inputs(drawing):
    placements = read(ASSETS / 'rack_clearance_20261112/placement_plan.json')
    revisions = read(ASSETS / 'cad_revision_1120/rack_patch.json')
    corrected = read(ASSETS / 'cad_revision_1130/inventory_frame_changes.json')
    with drawing.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    if digest != corrected['sourceSha256'].lower():
        raise ValueError('Drawing does not match the 1130 revision used for the scene frame changes')
    frames = {r['source_handle']: dict(r) for r in placements['instances']}
    for replacement in revisions['replacements']:
        handle = replacement['source_handle']
        if frames[handle]['mesh'] != replacement['old_mesh']:
            raise ValueError(f'Unexpected original mesh on {handle}')
        frames[handle]['mesh'] = replacement['new_mesh']
    for handle in corrected['handles']:
        frame = frames[handle]
        if frame['mesh'] != corrected['oldMesh']:
            raise ValueError(f'Unexpected previous mesh on {handle}')
        frame.update(mesh=corrected['newMesh'], family='5')
    source = {'file': corrected['sourceFile'], 'sha256': digest}
    return frames, source


def drawing_beams(attributes):
    """Expand the INSERT's layer ranges, including the full-width CAD colon."""
    levels = {}
    for key, text in attributes.items():
        if not key.startswith('BEAM_CODE_') or not text.strip():
            continue
        match = re.fullmatch(r'L(\d+)(?:~L(\d+))?\s*[:：]\s*(\w+)', text.strip())
        if not match:
            return {}
        first = int(match[1])
        last = int(match[2] or first)
        if first < 1 or last < first:
            return {}
        for level in range(first, last + 1):
            if level in levels:
                return {}
            levels[level] = match[3]
    return levels


def bay_key(row, seq, xyz):
    return row, int(seq), tuple(round(v, 3) for v in xyz)


def pallet_ledger(beams):
    bays = defaultdict(dict)
    for beam in beams:
        if beam['warehouse'] != 'MPR' or beam['关联货架编码数'] != 1:
            continue
        xyz = [beam['cd_' + axis] for axis in 'xyz']
        key = bay_key(beam['rack_code'], beam['序号'], xyz)
        level = beam['层']
        if level in bays[key] or beam['beam_code'] != f'{key[0]}_{key[1]}_{level}':
            raise ValueError(f'Non-unique beam or inconsistent key {beam["beam_code"]}')
        bays[key][level] = beam
    return bays


def ledger_supports(levels, spec, mesh):
    """Reconcile the complete logical bay with the actual measured decks."""
    base = spec['ground_cargo']['bottom_m']
    tops = mesh['measured_beam_top_m']
    occupied = [n for n, b in sorted(levels.items()) if b['库位数量']]
    supports = list(tops) if mesh['passage_variant'] else [base, *tops]
    if len(occupied) != len(supports) or not occupied:
        return {}
    if sorted(levels) != list(range(1, max(levels) + 1)):
        return {}
    return dict(zip(occupied, supports))


def pallet_triplet(rows, row_name, bay, level, direction):
    """Require both the numbered WMS positions and the physical row direction."""
    if len(rows) != 3:
        return []
    ordered = sorted(rows, key=lambda r: r['location_row'])
    for column, row in enumerate(ordered, 1):
        position = (bay - 1) * 3 + column
        if row['location_code'] != f'MPR-{row_name}-{position:02}-{level:02}':
            return []
        if row['location_row'] != position or row['location_col'] != int(re.search(r'\d+$', row_name)[0]):
            return []
        if any(not isinstance(row[k], (int, float)) or not math.isfinite(row[k])
               for k in ('x_axis', 'y_axis')):
            return []
    if len({r['warehouse_area_id'] for r in rows}) != 1:
        return []
    for a, b in zip(ordered, ordered[1:]):
        dx, dy = b['x_axis'] - a['x_axis'], b['y_axis'] - a['y_axis']
        length = math.hypot(dx, dy)
        if length == 0 or (dx * direction[0] + dy * direction[1]) / length < .995:
            return []
    return ordered


def numbered_tu_bays(ledger, rows_by_name):
    """TU has no WMS XYZ. Verify the column sequence against the transfer aisle.

    Its 192-inch crossing has four numbered positions above the aisle and
    three unavailable levels below. Both ends of the row independently anchor
    the numbering. Reject rows with the placeholder WMS row/column/layer.
    """
    confirmed = {}
    for name, rows in rows_by_name.items():
        data = {}
        for row in rows:
            _, _, pos, level = row['location_code'].split('-')
            key = int(pos), int(level)
            if (key in data or row['location_row'] != key[0] or row['location_layer'] != key[1]
                    or row['location_col'] != int(name[2:])):
                break
            data[key] = row
        else:
            active_floor = [pos for (pos, level), r in data.items() if level == 1 and r['location_status'] == 1]
            bays = sorted((seq, levels) for (r, seq, _), levels in ledger.items() if r == name)
            if not active_floor or not bays:
                continue
            start = min(active_floor)
            if start != (bays[0][0] - 1) * 3 + 1:
                continue
            indexed = {}
            crossings = 0
            for seq, levels in bays:
                capacity = max(b['库位数量'] for b in levels.values())
                if capacity not in (3, 4) or set(levels) != set(range(1, 6)):
                    break
                if capacity == 4:
                    if [levels[n]['库位数量'] for n in range(1, 6)] != [0, 0, 0, 4, 4]:
                        break
                    crossings += 1
                aligned = True
                for level, beam in levels.items():
                    group = [data.get((p, level)) for p in range(start, start + capacity)]
                    if any(r is None for r in group):
                        aligned = False
                        break
                    if capacity == 4 and any(r['location_status'] != (1 if beam['库位数量'] else 3) for r in group):
                        aligned = False
                        break
                    if beam['库位数量']:
                        indexed[name, seq, level] = group
                if not aligned:
                    break
                start += capacity
            else:
                if crossings == 1 and max(active_floor) == start - 1:
                    confirmed.update(indexed)
    return confirmed


def pallet_slots(levels, spec, mesh, wms, tu_bays, row_name, bay, axis, direction):
    result = []
    for level, support in ledger_supports(levels, spec, mesh).items():
        beam = levels[level]
        count = beam['库位数量']
        if (count not in (3, 4) or beam['是否有立柱'] != '否'
                or beam['立柱数量'] or beam['size_width'] != mesh['width_inches']):
            continue
        key = row_name, bay, level
        rows = tu_bays.get(key)
        if rows is None:
            rows = pallet_triplet(wms.get(key, []), row_name, bay, level, direction)
        if len(rows) != count:
            continue
        cargo = spec['ground_cargo'] if support == 0 else spec['cargo']
        height = cargo['height_m']
        if support:
            index = min(range(len(cargo['bottom_m'])), key=lambda i: abs(cargo['bottom_m'][i] - support))
            if abs(cargo['bottom_m'][index] - support) > .001:
                raise ValueError('Load elevation and rack deck do not coincide')
            height = cargo['height_by_level_m'][index]
        # Respect the latest beam ledger and the next beam underside.
        bottom_above = [z for z in mesh['measured_beam_bottom_m'] if z > support]
        height = min(height, beam['size_height'] * .0254)
        if bottom_above:
            height = min(height, min(bottom_above) - support - .005)
        if height <= 0:
            raise ValueError('No vertical shelf clearance')
        width = cargo['width_m']
        depth = min(cargo['depth_m'], spec['depth_m'], beam['size_deep'] * .0254)
        sign = 1 if sum(a*b for a, b in zip(axis, direction)) > 0 else -1
        for column, row in enumerate(rows, 1):
            x = sign * (column - (1 + count)/2) * cargo['pitch_x_m']
            clear_width = mesh['frame_dimensions_m'][0] - 2*spec['upright_section_m']
            if abs(x) + width/2 >= clear_width/2 or width >= cargo['pitch_x_m']:
                raise ValueError('Load crosses an upright or the adjacent location')
            center = [round(v*100, 4) for v in (x, 0, support + height/2)]
            size = [round(v*100, 4) for v in (width, depth, height)]
            result.append(dict(id=str(row['location_id']), code=row['location_code'],
                               area=str(row['warehouse_area_id']), level=level, column=column,
                               center=center, size=size))
    return result


def build_pallets(cad_racks, ledger, frames, meshes, specs, wms, tu_bays):
    cad_bays = defaultdict(list)
    for rack in cad_racks:
        attr = rack['attributes']
        if attr['SEQ'].isdigit():
            cad_bays[bay_key(attr['BLOCK_CODE'], attr['SEQ'], rack['position'])].append(rack)
    row_centers = defaultdict(dict)
    for row, seq, xyz in ledger:
        if seq in row_centers[row]:
            raise ValueError(f'Ambiguous physical row {row} bay {seq}')
        row_centers[row][seq] = xyz

    result = []
    for key, levels in sorted(ledger.items()):
        row, seq, xyz = key
        if len(cad_bays[key]) != 1:
            continue
        rack = cad_bays[key][0]
        if drawing_beams(rack['attributes']) != {n: b['beam_key_code'] for n, b in levels.items()}:
            continue
        frame = frames.get(rack['handle'])
        if not frame or frame['family'] not in ('5', '7'):
            continue
        name = frame['mesh'].rsplit('.', 1)[-1]
        mesh = meshes[name]
        if mesh['source_family'] != frame['family']:
            continue
        pose = frame['proposed_transform']
        original = frame['original_transform']
        reference = mesh_transform(rack)
        if math.dist(original['translation_cm'], reference['translation_cm']) > .15:
            raise ValueError(f'CAD insertion mismatch on {rack["handle"]}')
        rotation = math.radians(rack['rotation'])
        axis = -math.sin(rotation), math.cos(rotation)
        adjacent = sorted(row_centers[row], key=lambda i: abs(seq - i))
        if len(adjacent) < 2:
            continue
        neighbor = adjacent[1]
        delta = [(v - x) / (neighbor - seq) for x, v in zip(xyz[:2], row_centers[row][neighbor][:2])]
        length = math.hypot(*delta)
        if length == 0:
            continue
        direction = tuple(v/length for v in delta)
        if abs(sum(a*b for a, b in zip(axis, direction))) < .995:
            continue
        slots = pallet_slots(levels, specs[mesh['source_family']], mesh, wms, tu_bays, row, seq, axis, direction)
        if slots:
            qx, qy, qz, qw = pose['rotation_xyzw']
            if abs(qx) + abs(qy) > 1e-6 or any(abs(s - 1) > 1e-5 for s in pose['scale']):
                raise ValueError('Unsupported rack tilt or scale')
            result.append(dict(cadId='CAD_' + rack['handle'], mesh=name,
                               position=[round(v, 4) for v in pose['translation_cm']],
                               yaw=round(math.degrees(2*math.atan2(qz, qw)), 6), slots=slots))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dxf', type=Path, default=DEFAULT_DRAWING)
    parser.add_argument('--workbook', type=Path, required=True)
    parser.add_argument('--snapshot', type=Path, required=True)
    parser.add_argument('--output', type=Path, default=OUTPUT)
    args = parser.parse_args()
    frames, source = scene_inputs(args.dxf)
    meshes = {m['name']: m for m in read(ASSETS / 'inventory_frames/mesh_manifest.json')['meshes']}
    specs = read(ASSETS / 'interior_cad_20261112/racks/rack_specs.json')['families']
    ledger = pallet_ledger(beam_rows(args.workbook))
    wanted = {row for row, _, _ in ledger}
    wms = defaultdict(list)
    tu_rows = defaultdict(list)
    for loc in locations(args.snapshot):
        match = re.fullmatch(r'MPR-([A-Z]+\d+)-\d+-\d+', loc['location_code'])
        if not match or match[1] not in wanted:
            continue
        if match[1].startswith('TU'):
            tu_rows[match[1]].append(loc)
        if loc['horizontal_num'] is not None:
            wms[match[1], loc['horizontal_num'], loc['location_layer']].append(loc)
    tu_bays = numbered_tu_bays(ledger, tu_rows)
    racks = build_pallets(model_racks(args.dxf), ledger, frames, meshes, specs, wms, tu_bays)
    slots = [s for r in racks for s in r['slots']]
    if (not slots or len({s['code'] for s in slots}) != len(slots)
            or len({s['id'] for s in slots}) != len(slots)):
        raise ValueError('Empty or duplicate physical slot mapping')
    result = dict(schemaVersion=1, warehouseId='66', sourceDrawing=source, racks=racks)
    args.output.write_text(json.dumps(result, separators=(',', ':')) + '\n', encoding='utf8')
    occupied = {str(r['location_id']) for groups in (wms, tu_bays) for group in groups.values() for r in group
                if ((r.get('inventory') or {}).get('quantity') or 0) > 0}
    print(f'{len(racks)} rack instances, {len(slots)} bound locations, '
          f'{sum(s["id"] in occupied for s in slots)} occupied in input snapshot')


if __name__ == '__main__':
    main()
