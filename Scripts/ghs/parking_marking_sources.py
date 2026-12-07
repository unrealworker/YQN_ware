"""Collect only the original white parking ribbons, in an isolated Blender process."""
from collections import defaultdict
import json
import math
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / 'Scripts/ghs'))
import build_park_geometry as park
import park_parking
import park_site


def collect():
    faces = []
    def emit(role, vertices, quads):
        if role != 'Markings':
            return
        points = []
        for i, (x, y, z) in enumerate(vertices):
            px, py, _ = vertices[i ^ 1]
            assert abs(z - .047) < 1e-8
            assert abs(math.hypot(x - px, y - py) - .095) < 1e-8
            points.append([(x - park.ORIGIN[0]) * 100, (y - park.ORIGIN[1]) * 100,
                           z * 100, (x - px) * 50, (y - py) * 50])
        faces.extend([[points[j] for j in quad] for quad in quads])
    class ParkingComplete(Exception):
        pass
    original = park_parking.build_parking
    def capture(api, *args):
        api['ribbon'] = lambda role, path, width, z, *rest: park.ribbon(role, path, width, z) if role == 'Markings' else None
        saved = park.mesh
        park.mesh = emit
        try:
            report = original(api, *args)
            assert report['stall_count'] == 112
            assert len(faces) == (report['stall_count'] - report['northeast']['accessible_stalls']) * 3
        finally:
            park.mesh = saved
        raise ParkingComplete()
    noop = lambda *args, **kwargs: None
    api = {name: noop for name in ('mesh', 'poly', 'box', 'ribbon', 'car', 'tree', 'staging', 'gatehouse')}
    api.update(counts=defaultdict(int), preview=[], warehouse=park.WAREHOUSE,
               context_roads=[], rotate_point=park.rotate_point)
    saved_fence = park_site.build_fence
    park_site.build_fence = noop
    park_parking.build_parking = capture
    try:
        try:
            park_site.build_site(api)
        except ParkingComplete:
            pass
        assert faces, 'Parking collector did not reach source geometry'
    finally:
        park_parking.build_parking = original
        park_site.build_fence = saved_fence
    out = ROOT / 'Saved/GHSParkingCoverage'
    out.mkdir(parents=True, exist_ok=True)
    (out / 'parking-source-quads.json').write_text(json.dumps(faces, separators=(',', ':')), encoding='utf-8')
    print('PARKING_SOURCE_QUADS', len(faces), flush=True)


if __name__ == '__main__':
    collect()
