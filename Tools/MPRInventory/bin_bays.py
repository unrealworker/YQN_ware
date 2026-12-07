"""Reconcile nine-bin, two-sided F20 racks with the November ledger and warehouse 66."""
import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
import re

from build_rack_bindings import (ASSETS, DEFAULT_DRAWING, OUTPUT, beam_rows, drawing_beams,
                                 locations, mesh_transform, model_racks, read, scene_inputs)


ROW = re.compile(r'M\d{2}')
SLOT = re.compile(r'MPR-(M\d{2})-(\d+)-(\d{2})')
MESH = 'SM_MPR_CADRack_F20_W144_Standard'
COLUMNS = 9
LEVELS = 20


def evidence(beams):
    ledger = defaultdict(dict)
    for b in beams:
        row, seq, level = b['rack_code'], b['序号'], b['层']
        if b['warehouse'] != 'MPR' or not ROW.fullmatch(row):
            continue
        if level in ledger[row, seq]:
            raise ValueError(f'Duplicate beam: {row}/{seq}/{level}')
        ledger[row, seq][level] = b
    return ledger


def side_matches(ledger, row, seq, corner):
    levels = ledger.get((row, seq), {})
    if set(levels) != set(range(1, LEVELS + 1)):
        return False
    for level, b in levels.items():
        if (b['beam_code'] != f'{row}_{seq}_{level}' or b['关联货架编码数'] != 2
                or b['beam_key_code'] != 'b14b' or b['库位数量'] != COLUMNS
                or b['立柱数量'] != 0 or b['是否有立柱'] != '否'
                or (b['size_width'], b['size_deep'], b['size_height']) != (72, 42, 14)
                or math.dist([b['cd_' + a] for a in 'xyz'], corner) > .001):
            return False
    # The next numbered bay is one full 147-inch bay pitch south in the plan.
    for step in (-1, 1):
        neighbor = ledger.get((row, seq + step), {}).get(1)
        if neighbor and abs(neighbor['cd_x'] - corner[0]) < .001 and abs(neighbor['cd_y'] - corner[1] + step*147) < .001:
            return True
    return False


def candidates(cad, ledger, frames):
    result = []
    for insertion in cad:
        attrs = insertion['attributes']
        frame = frames.get(insertion['handle'])
        rows = attrs['BLOCK_CODE'].split('~')
        if (not frame or frame['mesh'].rsplit('.', 1)[-1] != MESH or frame['family'] != '20'
                or insertion['rotation'] != 0 or insertion['block'] != 'RACK_42D_144B'
                or len(rows) != 2 or not all(ROW.fullmatch(r) for r in rows) or not attrs['SEQ'].isdigit()):
            continue
        if drawing_beams(attrs) != {n: 'b14b' for n in range(1, LEVELS + 1)}:
            continue
        seq = int(attrs['SEQ'])
        x, y, z = insertion['position']
        if not all(side_matches(ledger, row, seq, [x + side*21, y, z]) for side, row in enumerate(rows)):
            continue
        expected = mesh_transform(insertion)
        original = frame['original_transform']
        pose = frame['proposed_transform']
        if (math.dist(original['translation_cm'], expected['translation_cm']) > .15
                or math.dist(pose['scale'], [1, 1, 1]) > .0001
                or math.dist(pose['rotation_xyzw'], expected['rotation_xyzw']) > .0001):
            raise ValueError(f'Unexpected pose: {insertion["handle"]}')
        result.append(dict(cadId='CAD_'+insertion['handle'], mesh=MESH, rows=rows, first=(seq-1)*COLUMNS+1,
                           area='182', yaw=-90, position=[round(v, 4) for v in pose['translation_cm']],
                           cadNorthM=y*.0254))
    return sorted(result, key=lambda r: r['cadId'])


def bin_dimensions(spec, mesh):
    cargo = spec['cargo']
    width, depth, height = [cargo[k+'_m'] for k in ('width', 'depth', 'height')]
    pitch = cargo['pitch_x_m']
    tops = mesh['measured_beam_top_m']
    bottoms = mesh['measured_beam_bottom_m']
    if (cargo['columns'] != COLUMNS or cargo['depth_rows'] != 2 or len(tops) != LEVELS
            or tops != cargo['bottom_m'] or any(abs(h-height) > .0001 for h in cargo['height_by_level_m'])
            or 8*pitch+width >= spec['clear_width_m'] or width >= pitch or 2*depth > spec['depth_m']+.0001
            or any(top + height >= nxt for top, nxt in zip(tops, bottoms[1:]))):
        raise ValueError('Measured F20 rack and bin volumes do not agree')
    return dict(binSize=[round(v*100, 5) for v in (width, depth, height)], pitch=round(pitch*100, 5),
                levels=[round((z + height/2)*100, 5) for z in tops])


def numbered_rows(cad, ledger):
    """Identify rows with consecutive nine-place bays and a numbered transfer aisle."""
    result = defaultdict(dict)
    invalid = set()
    passage = {n: ('underpass' if n <= 9 else 'b14b') for n in range(1, LEVELS + 1)}
    standard = {n: 'b14b' for n in passage}
    for insertion in cad:
        attrs = insertion['attributes']
        rows = attrs['BLOCK_CODE'].split('~')
        if len(rows) != 2 or not all(ROW.fullmatch(r) for r in rows):
            continue
        beams = drawing_beams(attrs)
        if (insertion['block'] != 'RACK_42D_144B' or insertion['rotation'] != 0
                or not attrs['SEQ'].isdigit() or beams not in (standard, passage)):
            invalid.update(rows)
            continue
        seq = int(attrs['SEQ'])
        x, y, z = insertion['position']
        for side, row in enumerate(rows):
            layers = ledger.get((row, seq), {})
            if seq in result[row] or {n:b['beam_key_code'] for n,b in layers.items()} != beams:
                invalid.add(row)
                continue
            for n, b in layers.items():
                count = 0 if beams[n] == 'underpass' else COLUMNS
                if (b['库位数量'] != count or b['关联货架编码数'] != 2
                        or math.dist([b['cd_' + a] for a in 'xyz'], [x + 21*side, y, z]) > .001):
                    invalid.add(row)
            result[row][seq] = (x, y, beams == passage)
    profiles = {}
    for row, bays in result.items():
        if row in invalid or set(bays) != set(range(1, len(bays) + 1)):
            continue
        first_x, first_y, _ = bays[1]
        if not all(abs(x-first_x) < .001 and abs(y-first_y+147*(seq-1)) < .001
                   for seq, (x,y,_) in bays.items()):
            continue
        passages = {seq for seq, (_, _, under) in bays.items() if under}
        if passages and passages != {len(bays)+1-seq for seq in passages}:
            profiles[row] = (len(bays)*COLUMNS, passages)
    return profiles


def verified(candidates, records, dimensions, profiles):
    # Two 180-bit masks per rack prove that all identities were seen once. Store
    # one XY origin per side, since depths and ordinal steps must agree at all levels.
    lookup = {}
    state = []
    for i, rack in enumerate(candidates):
        state.append(dict(mask=0, invalid=False, spatial=True, origins=[None, None], occupied=0, area_overrides={}))
        for side, row in enumerate(rack['rows']):
            k = (row, rack['first'])
            if k in lookup:
                raise ValueError(f'Ambiguous physical bin assignment: {k}')
            lookup[k] = (i, side)
    id_owners = {}
    first_z = dimensions['levels'][0]
    bay_pitch = 147*.0254
    invalid_rows = set()
    row_digits = defaultdict(set)
    row_masks = {row:0 for row in profiles}
    for loc in records:
        match = SLOT.fullmatch(loc['location_code'])
        if not match:
            continue
        row, pos, lev = match.groups()
        position_digits = len(pos)
        pos, lev = int(pos), int(lev)
        if pos < 100:
            row_digits[row].add(position_digits)
        identity_matches = (pos > 0 and position_digits in (2,3)
                            and loc['location_code'] == f'MPR-{row}-{pos:0{position_digits}d}-{lev:02}'
                            and loc['location_col'] == int(row[1:]) and loc['location_layer'] == lev
                            and loc['location_row'] == pos)
        if row in profiles:
            end, passages = profiles[row]
            if not identity_matches or not 1 <= lev <= LEVELS:
                invalid_rows.add(row)
            elif pos > end:
                if loc['location_status'] != 3:
                    invalid_rows.add(row)
            else:
                ordinal = (pos-1)*LEVELS + lev-1
                bit = 1 << ordinal
                if row_masks[row] & bit:
                    invalid_rows.add(row)
                row_masks[row] |= bit
                # The aisle's nine positions change status at the same level. Match
                # both ends as well, so reversing a row cannot silently pass.
                in_aisle = (pos-1)//COLUMNS+1 in passages
                if in_aisle or (pos in (1, end) and lev == 1):
                    below_aisle = in_aisle and lev <= 9
                    if loc['location_status'] != (3 if below_aisle else 1):
                        invalid_rows.add(row)
        index = (pos - 1) % COLUMNS
        target = lookup.get((row, pos - index))
        if target is None:
            continue
        i, side = target
        rack, st = candidates[i], state[i]
        if not (1 <= lev <= LEVELS):
            st['invalid'] = True
            continue
        key = (COLUMNS * side + index) * LEVELS + lev - 1
        bit = 1 << key
        lid = loc['location_id']
        data = [loc.get(k) for k in ('x_axis', 'y_axis', 'z_axis')]
        if lid in id_owners:
            state[id_owners[lid]]['invalid'] = True
            st['invalid'] = True
            continue
        area = loc['warehouse_area_id']
        if not lid or st['mask'] & bit or not identity_matches or not str(area).isdecimal():
            st['invalid'] = True
            continue
        id_owners[lid] = i
        if str(area) != rack['area']:
            st['area_overrides'][key] = str(area)
        st['mask'] |= bit
        st['occupied'] += ((loc.get('inventory') or {}).get('quantity') or 0) > 0
        if loc['horizontal_num'] != pos or not all(isinstance(v, (int,float)) and math.isfinite(v) for v in data):
            st['spatial'] = False
            continue
        x, y, z = data
        # Native WMS stores Y at rounded bin-centre pitch and Z in rounded metres.
        projected = (x, y + index*bay_pitch/COLUMNS)
        origin = st['origins'][side]
        if origin is None:
            st['origins'][side] = projected
        elif math.dist(origin, projected) > .01:
            st['spatial'] = False
        if abs(z - (dimensions['levels'][lev-1] - first_z)/100) > .01:
            st['spatial'] = False
    row_origins = defaultdict(list)
    full = (1 << (2*COLUMNS*LEVELS)) - 1
    for rack, st in zip(candidates, state):
        if st['invalid'] or st['mask'] != full or not st['spatial']:
            continue
        (x0, y0), (x1, y1) = st['origins']
        if abs(y0-y1) > .01 or not .48 <= x1-x0 <= .65:
            st['spatial'] = False
            continue
        # A consistent real-world origin across independent bays also checks the
        # absolute numbered range prior to any project-specific clearance edits.
        for row, origin in zip(rack['rows'], st['origins']):
            row_origins[row].append(origin[1] - rack['cadNorthM'])
    coherent = {r for r, origins in row_origins.items() if len(origins) >= 2 and max(origins)-min(origins) < .05}
    numbered = {r for r, (end, _) in profiles.items() if r not in invalid_rows and row_masks[r].bit_count() == end*LEVELS}
    selected = []
    occupied = 0
    for rack, st in zip(candidates, state):
        if st['invalid'] or st['mask'] != full:
            continue
        digits = set.union(*(row_digits[r] for r in rack['rows']))
        if len(digits) != 1:
            continue
        if (st['spatial'] and all(r in coherent for r in rack['rows'])) or all(r in numbered for r in rack['rows']):
            definition = {k:v for k,v in rack.items() if k != 'cadNorthM'}
            if 3 in digits:
                definition['positionDigits'] = 3
            if st['area_overrides']:
                definition['areaOverrides'] = [{'slot': k, 'area': v} for k,v in sorted(st['area_overrides'].items())]
            selected.append(definition)
            occupied += st['occupied']
    return selected, occupied


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dxf', type=Path, default=DEFAULT_DRAWING)
    for opt in ('workbook', 'snapshot'):
        parser.add_argument('--'+opt, required=True, type=Path)
    parser.add_argument('--output', type=Path, default=OUTPUT.with_name('mpr-bin-inventory.json'))
    args = parser.parse_args()
    frames, source = scene_inputs(args.dxf)
    specs = read(ASSETS/'interior_cad_20261112/racks/rack_specs.json')['families']
    meshes = read(ASSETS/'inventory_frames/mesh_manifest.json')['meshes']
    dims = bin_dimensions(specs['20'], next(m for m in meshes if m['name'] == MESH))
    cad = list(model_racks(args.dxf))
    ledger = evidence(beam_rows(args.workbook))
    bays = candidates(cad, ledger, frames)
    racks, occupied = verified(bays, locations(args.snapshot), dims, numbered_rows(cad, ledger))
    if not racks:
        raise ValueError('No independently verified warehouse 66 F20 bin racks')
    result = dict(schemaVersion=1, warehouseId='66', sourceDrawing=source, **dims, racks=racks)
    args.output.write_text(json.dumps(result, separators=(',', ':')) + '\n', encoding='utf8')
    print(f'{len(racks)} of {len(bays)} candidate racks verified; {len(racks)*360} locations; {occupied} occupied')


if __name__ == '__main__':
    main()
