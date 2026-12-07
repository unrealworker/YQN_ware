"""Offline checks for exact parking-ribbon selection, including authored shared sides."""
import unittest

from parking_marking_geometry import select_faces


class ParkingSelectionTests(unittest.TestCase):
    def setUp(self):
        self.quad = [[0, -4.75, 4.7, 0, -4.75], [0, 4.75, 4.7, 0, 4.75],
                     [515, 4.75, 4.7, 0, 4.75], [515, -4.75, 4.7, 0, -4.75]]
        self.vertices = [p[:3] for p in self.quad]
        self.indices = [0, 1, 2, 0, 2, 3]

    def test_shared_stall_sides_preserve_both_original_triangles(self):
        faces, audit = select_faces([(self.vertices, self.indices * 2)], [self.quad, self.quad])
        self.assertEqual(len(faces), 4)
        self.assertEqual(audit, {'source_quads': 2, 'unique_quads': 1, 'matched_triangles': 4})
        self.assertEqual(faces[:2], faces[2:])

    def test_nearby_car_and_arrow_geometry_stays_unselected(self):
        others = [[x, y, z + 3] for x, y, z in self.vertices]
        faces, _ = select_faces([(self.vertices + others, self.indices + [i + 4 for i in self.indices])], [self.quad])
        self.assertEqual(len(faces), 2)
        self.assertTrue(all(p[2] == 4.7 for f in faces for p in f))

    def test_missing_or_extra_shared_face_is_rejected(self):
        for indices, quads in [(self.indices, [self.quad, self.quad]), (self.indices * 2, [self.quad])]:
            with self.assertRaisesRegex(ValueError, 'multiplicity'):
                select_faces([(self.vertices, indices)], quads)

    def test_geometry_shift_cannot_silently_skip_parking(self):
        shifted = [[x + .1, y, z] for x, y, z in self.vertices]
        with self.assertRaisesRegex(ValueError, 'multiplicity'):
            select_faces([(shifted, self.indices)], [self.quad])


if __name__ == '__main__':
    unittest.main()
