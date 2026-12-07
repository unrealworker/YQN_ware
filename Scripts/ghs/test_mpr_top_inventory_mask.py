"""Exhaustive column patterns and packed-word boundary checks for 2D inventory."""
import unittest

from mpr_top_inventory_mask import highest_visible_slots, slot_visible


WORD = (1 << 18) - 1
ALL = (1 << 36) - 1


def words(bits):
    return bits & WORD, bits >> 18


def visible(occupied, known):
    return highest_visible_slots(*words(occupied), *words(known))


class HighestColumnInventoryTests(unittest.TestCase):
    def test_every_occupancy_pattern_in_each_column(self):
        # 12 possible tiers per column; enumerate all 4096 binary patterns.
        for column in range(3):
            for pattern in range(1 << 12):
                slots = [column + tier*3 for tier in range(12) if pattern & (1 << tier)]
                occupied = sum(1 << slot for slot in slots)
                expected = (max(slots),) if slots else ()
                self.assertEqual(visible(occupied, ALL), expected, (column, pattern))

    def test_every_known_pattern_does_not_invent_unknown_cargo(self):
        # Even if every occupied bit is stale/high, unknown slots cannot win.
        for column in range(3):
            for pattern in range(1 << 12):
                slots = [column + tier*3 for tier in range(12) if pattern & (1 << tier)]
                known = sum(1 << slot for slot in slots)
                expected = (max(slots),) if slots else ()
                self.assertEqual(visible(ALL, known), expected, (column, pattern))

    def test_columns_are_independent_across_low_high_word_boundary(self):
        occupied_slots = (0, 3, 18, 33, 1, 16, 19, 2, 17, 35)
        occupied = sum(1 << slot for slot in occupied_slots)
        self.assertEqual(visible(occupied, ALL), (19, 33, 35))
        # An unknown higher slot cannot hide a known lower slot in that column.
        known = ALL ^ (1 << 33) ^ (1 << 35)
        self.assertEqual(visible(occupied, known), (17, 18, 19))

    def test_all_empty_and_all_unknown_have_no_cargo(self):
        self.assertEqual(visible(0, ALL), ())
        self.assertEqual(visible(ALL, 0), ())
        self.assertEqual(visible(0, 0), ())
        self.assertEqual(visible(ALL, ALL), (33, 34, 35))

    def test_near_integer_words_and_slot_interpolation_are_stable(self):
        occupied = (1 << 0) | (1 << 17) | (1 << 18) | (1 << 35)
        low, high = words(occupied)
        expected = (18, 35)
        for epsilon in (-.001, 0., .001):
            values = (low+epsilon, high+epsilon, WORD+epsilon, WORD+epsilon)
            self.assertEqual(highest_visible_slots(*values), expected)
            self.assertEqual(tuple(i for i in range(36) if slot_visible(i+epsilon, *values)), expected)

    def test_frame_is_unmasked_and_invalid_slot_is_hidden(self):
        self.assertTrue(slot_visible(-1, 0, 0, 0, 0))
        self.assertFalse(slot_visible(36, WORD, WORD, WORD, WORD))


if __name__ == '__main__':
    unittest.main()
