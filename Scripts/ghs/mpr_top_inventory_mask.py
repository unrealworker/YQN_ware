"""Pure Python reference and HLSL for the GHS 2D highest occupied column mask.

Inventory slots are ordered bottom-to-top, three columns per tier. Only known
occupied slots participate: unknown inventory never invents visible cargo.
Packed words are rounded before decoding, matching the existing render fix.
"""
from math import floor


MASK_CODE = '''int slot = (int)floor(LocalSlot.x + 0.5);
if (slot < 0) return 1.0;
if (slot >= 36) return 0.0;
// Restore integer words before bit decoding to avoid per-pixel interpolation
// noise at exact integer boundaries. Unknown slots are not display inventory.
float knownLow = floor(KnownLow + 0.5);
float knownHigh = floor(KnownHigh + 0.5);
float occupiedLow = floor(OccupiedLow + 0.5);
float occupiedHigh = floor(OccupiedHigh + 0.5);
float bit = exp2(fmod((float)slot, 18.0));
float known = slot < 18 ? knownLow : knownHigh;
float occupied = slot < 18 ? occupiedLow : occupiedHigh;
if (fmod(floor(known / bit), 2.0) < 0.5 ||
    fmod(floor(occupied / bit), 2.0) < 0.5) return 0.0;
// Higher slots in this column are spaced by three; other columns are unrelated.
[loop]
for (int higher = slot + 3; higher < 36; higher += 3)
{
    float higherBit = exp2(fmod((float)higher, 18.0));
    float higherKnown = higher < 18 ? knownLow : knownHigh;
    float higherOccupied = higher < 18 ? occupiedLow : occupiedHigh;
    if (fmod(floor(higherKnown / higherBit), 2.0) >= 0.5 &&
        fmod(floor(higherOccupied / higherBit), 2.0) >= 0.5) return 0.0;
}
return 1.0;'''


def slot_visible(local_slot, occupied_low, occupied_high, known_low, known_high):
    """Mirror the shader's decision for one integer-indexed candidate surface."""
    slot = floor(local_slot + .5)
    if slot < 0:
        return True
    if slot >= 36:
        return False
    known = (floor(known_low + .5), floor(known_high + .5))
    occupied = (floor(occupied_low + .5), floor(occupied_high + .5))

    def occupied_and_known(index):
        word, bit = divmod(index, 18)
        return bool((known[word] & occupied[word]) & (1 << bit))

    return occupied_and_known(slot) and not any(
        occupied_and_known(higher) for higher in range(slot + 3, 36, 3))


def highest_visible_slots(occupied_low, occupied_high, known_low, known_high):
    """Return original slot indices; callers must not reinterpret them as tier 0."""
    return tuple(slot for slot in range(36) if slot_visible(
        slot, occupied_low, occupied_high, known_low, known_high))
