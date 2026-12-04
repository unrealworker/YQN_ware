"""Write the isolated pallet-deck mask without image-library dependencies.

Importing this module creates no files. Call ``write_mask(path)`` explicitly,
normally with ``SourceAssets/GHS/PalletMipTrial/T_PalletDeckMask.png``.
The PNG is 128 x 1024 RGBA: white RGB, and eight 10 cm opaque boards in alpha
over a 100 cm span. Board centres are ``-45 + i * 90 / 7`` cm, for i = 0..7.
"""

from pathlib import Path
import struct
import zlib


WIDTH = 128
HEIGHT = 1024


def _row_alpha(row):
    """Integrate board coverage over one pixel row using exact integers.

    Map y = -50..50 cm to t = 7 * (y + 50) = 0..700. Board i then occupies
    t = 90*i..90*i+70. Multiplying by HEIGHT makes both pixel and board edges
    integral, avoiding accumulated floating-point errors in the seven gaps.
    """
    low = 700 * row
    high = low + 700
    covered = sum(
        max(0, min(high, (90 * i + 70) * HEIGHT) - max(low, 90 * i * HEIGHT))
        for i in range(8)
    )
    # Round the exact area fraction to the nearest alpha byte, half upwards.
    return (covered * 255 + 350) // 700


def _chunk(kind, payload):
    body = kind + payload
    return struct.pack('>I', len(payload)) + body + struct.pack('>I', zlib.crc32(body) & 0xffffffff)


def write_mask(path):
    """Create the mask PNG at *path* and return its ``Path``.

    Alpha is pixel-area coverage, not a centre-point test. The first and last
    boards meet the image edges; (u, v) = (0.5, 0.05) lies inside an opaque
    board and is suitable for non-deck faces that need a solid mask sample.
    RGB stays white even in holes so the mask cannot tint the source material.
    No gamma chunk is emitted; import this data texture with sRGB disabled.
    """
    scanlines = bytearray()
    for row in range(HEIGHT):
        scanlines.append(0)  # PNG filter type: None.
        scanlines.extend(bytes((255, 255, 255, _row_alpha(row))) * WIDTH)

    header = struct.pack('>IIBBBBB', WIDTH, HEIGHT, 8, 6, 0, 0, 0)
    png = (
        b'\x89PNG\r\n\x1a\n'
        + _chunk(b'IHDR', header)
        + _chunk(b'IDAT', zlib.compress(bytes(scanlines), level=9))
        + _chunk(b'IEND', b'')
    )
    destination = Path(path)
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(png)
    return destination
