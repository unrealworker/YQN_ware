"""Match original parking quads without deleting their authored coincident sides."""
from collections import Counter, defaultdict
from itertools import product
import math


def select_faces(sections, quads):
    unique = {}
    multiplicity = Counter()
    for quad in quads:
        signature = tuple(sorted(tuple(round(x, 5) for x in p) for p in quad))
        unique.setdefault(signature, quad)
        multiplicity[signature] += 1
    if not unique:
        raise ValueError('Parking source is empty')
    entries = list(unique.items())
    spatial = defaultdict(list)
    def key(point):
        return tuple(math.floor(x / .05) for x in point[:3])
    for i, (_, quad) in enumerate(entries):
        for p in quad:
            spatial[key(p)].append((i, p))
    cache = {}
    def nearby(point):
        xyz = tuple(point)
        if xyz not in cache:
            matches = {}
            cell = key(xyz)
            for offset in product((-1, 0, 1), repeat=3):
                for i, p in spatial.get(tuple(a + b for a, b in zip(cell, offset)), ()):
                    distance = math.dist(p[:3], xyz)
                    if distance < .025 and (i not in matches or distance < matches[i][0]):
                        matches[i] = (distance, p)
            cache[xyz] = matches
        return cache[xyz]
    faces = []
    matched = Counter()
    for vertices, indices in sections:
        attached = [nearby(p) for p in vertices]
        for start in range(0, len(indices), 3):
            corners = indices[start:start + 3]
            candidates = set(attached[corners[0]]).intersection(attached[corners[1]], attached[corners[2]])
            if not candidates:
                continue
            if len(candidates) != 1:
                raise ValueError('Ambiguous parking quad')
            index = candidates.pop()
            faces.append([[*vertices[c], *attached[c][index][1][3:]] for c in corners])
            matched[index] += 1
    for index, (signature, _) in enumerate(entries):
        if matched[index] != 2 * multiplicity[signature]:
            raise ValueError('Parking face multiplicity differs: quad %d expected %d got %d' %
                             (index, 2 * multiplicity[signature], matched[index]))
    return faces, dict(source_quads=len(quads), unique_quads=len(entries), matched_triangles=len(faces))
