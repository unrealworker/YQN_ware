"""Regression checks for coplanar surface ownership on independently rendered meshes."""
import unittest

from coplanar_faces import CUT_MARGIN, PLANE_EPS, area, trim_overlaps


def at_height(points, z=0):
    return [(x, y, z) for x, y in points]


def rebuild(original, pieces):
    return [[tuple(sum(w * p[axis] for w, p in zip(weights, original)) for axis in range(3))
             for weights in piece] for piece in pieces]


class CoplanarSurfaceTests(unittest.TestCase):
    def setUp(self):
        self.face = at_height([(0, 0), (4, 0), (0, 4)])

    def test_priority_owns_identical_area_in_either_winding(self):
        for other in (self.face, self.face[::-1]):
            with self.subTest(other=other):
                pairs, changes = trim_overlaps([self.face, other], [1, 0])
                self.assertEqual(pairs, [(1, 0, 8.0)])
                self.assertEqual(changes, {0: []})

    def test_partial_overlap_preserves_uncovered_area_and_winding(self):
        mask = at_height([(1, 1), (2, 1), (1, 2)])
        pairs, changes = trim_overlaps([self.face, mask], [1, 0])
        self.assertEqual(pairs, [(1, 0, 0.5)])
        pieces = rebuild(self.face, changes[0])
        areas = [area(face) for face in pieces]
        self.assertTrue(all(a > 0 for a in areas))
        self.assertAlmostEqual(sum(areas), 7.5, delta=4 * CUT_MARGIN)
        self.assertEqual(trim_overlaps([mask, *pieces], [0] * (len(pieces) + 1))[0], [])

    def test_shared_edges_and_separate_planes_are_retained(self):
        adjacent = at_height([(4, 0), (4, 4), (0, 4)])
        separated = at_height(self.face_xy(), PLANE_EPS * 4)
        self.assertEqual(trim_overlaps([self.face, adjacent, separated], [0, 0, 0]), ([], {}))

    def test_sloped_vertical_face_is_measured_in_3d(self):
        side = [(x, x, y) for x, y in self.face_xy()]
        pairs, changes = trim_overlaps([side, side[::-1]], [0, 1])
        self.assertAlmostEqual(pairs[0][2], 8 * 2 ** .5)
        self.assertEqual(changes, {1: []})

    def face_xy(self):
        return [(x, y) for x, y, _ in self.face]


if __name__ == '__main__':
    unittest.main()
