"""Trim coincident triangle area. Units are centimetres (Unreal local mesh space)."""
from collections import defaultdict
from math import floor, hypot, sqrt


# Submicron plane tolerance accounts for the float32 positions in the GPU buffers.
PLANE_EPS = 0.0001
AREA_EPS = 0.0001  # cm²; ignore numerical dust along shared edges
CELL = 20.0
# Leave half a micron for the float32 round-trip when cutting a confirmed overlap.
CUT_MARGIN = 0.00005


def cross2(a, b, p):
    return (b[0]-a[0])*(p[1]-a[1]) - (b[1]-a[1])*(p[0]-a[0])


def area(poly):
    return sum(cross2(poly[0], poly[i], poly[i+1]) for i in range(1, len(poly)-1)) * .5 if poly else 0


def split(poly, a, b, sign, margin):
    inside, outside = [], []
    prev = poly[-1]
    offset = margin * hypot(b[0]-a[0], b[1]-a[1])
    prev_d = sign * cross2(a, b, prev) + offset
    for p in poly:
        d = sign * cross2(a, b, p) + offset
        if (prev_d < 0 < d) or (d < 0 < prev_d):
            t = prev_d / (prev_d - d)
            cut = (prev[0] + (p[0]-prev[0])*t, prev[1] + (p[1]-prev[1])*t)
            inside.append(cut)
            outside.append(cut)
        if d >= 0:
            inside.append(p)
        if d <= 0:
            outside.append(p)
        prev, prev_d = p, d
    return inside, outside


def difference(poly, mask, margin=0.0):
    remaining = poly
    outside = []
    sign = 1 if area(mask) > 0 else -1
    for i, a in enumerate(mask):
        remaining, strip = split(remaining, a, mask[(i+1) % 3], sign, margin)
        if abs(area(remaining)) <= AREA_EPS:
            return 0.0, [poly]
        if abs(area(strip)) > AREA_EPS:
            outside.append(strip)
    return abs(area(remaining)), outside


def barycentric(p, tri):
    scale = cross2(*tri)
    b = cross2(tri[2], tri[0], p) / scale
    c = cross2(tri[0], tri[1], p) / scale
    return (1-b-c, b, c)


def face_info(tri):
    a,b,c = tri
    u = [b[i]-a[i] for i in range(3)]
    v = [c[i]-a[i] for i in range(3)]
    normal = [u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0]]
    axis = max(range(3), key=lambda k: abs(normal[k]))
    length = sqrt(sum(n*n for n in normal))
    if length <= 2*AREA_EPS:
        return None
    normal = tuple(n / length for n in normal)
    xy = [tuple(p[i] for i in range(3) if i != axis) for p in tri]
    box = (min(p[0] for p in xy), min(p[1] for p in xy),
           max(p[0] for p in xy), max(p[1] for p in xy))
    return normal, axis, xy, box


def trim_overlaps(triangles, priorities):
    """Return (overlap pairs, replacements). Lower priorities own shared surface area.

    Pairs are (owner ID, other ID, area cm²), including same and opposite windings.
    Each replacement is zero or more triangles in the original face's barycentric
    coordinates, preserving independently indexed normals, UV channels and slot IDs.
    """
    assert len(triangles) == len(priorities)
    grid = defaultdict(list)
    info = {}
    pairs, replacements = [], {}
    for i in sorted(range(len(triangles)), key=lambda k: (priorities[k], k)):
        tri = triangles[i]
        data = face_info(tri)
        if data is None:
            continue
        n, axis, xy, box = data
        keys = [(axis, h, v)
                for h in range(floor(box[0]/CELL), floor(box[2]/CELL)+1)
                for v in range(floor(box[1]/CELL), floor(box[3]/CELL)+1)]
        neighbors = sorted({j for key in keys for j in grid[key]})
        pieces = [xy]
        touched = False
        for j in neighbors:
            jn, mask, other_box, origin = info[j]
            if (box[0] >= other_box[2] or box[2] <= other_box[0] or
                    box[1] >= other_box[3] or box[3] <= other_box[1]):
                continue
            if abs(sum(n[k]*jn[k] for k in range(3))) < 1 - 1.e-10:
                continue
            if any(abs(sum(jn[k]*(p[k]-origin[k]) for k in range(3))) > PLANE_EPS for p in tri):
                continue
            overlap, _ = difference(xy, mask)
            if not overlap:
                continue
            pairs.append((j, i, overlap / abs(n[axis])))
            pieces = [piece for poly in pieces for piece in difference(poly, mask, CUT_MARGIN)[1]]
            touched = True
        if touched:
            replacements[i] = [[barycentric(p, xy) for p in (poly[0], poly[k], poly[k+1])]
                               for poly in pieces for k in range(1,len(poly)-1)
                               if abs(cross2(poly[0], poly[k], poly[k+1])) > 2*AREA_EPS]
        info[i] = (n, xy, box, tri[0])
        for key in keys:
            grid[key].append(i)
    return pairs, replacements
