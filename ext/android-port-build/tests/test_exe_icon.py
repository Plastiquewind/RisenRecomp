"""exe_icon turns the icon images found in executables into PNG bytes: PNG-encoded ones pass through, DIB ones
(32, 24 and 4 bits per pixel, with and without an AND mask) are decoded."""
from pathlib import Path
import struct
import sys
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import exe_icon


def decode(png):
    """RGBA rows of a PNG written by exe_icon (8-bit RGBA, filter 0)."""
    assert png[:8] == exe_icon.PNG_SIGNATURE
    at, data, size = 8, b"", None
    while at < len(png):
        length, kind = struct.unpack_from(">I4s", png, at)
        body = png[at + 8:at + 8 + length]
        if kind == b"IHDR":
            size = struct.unpack(">II", body[:8])
        elif kind == b"IDAT":
            data += body
        at += 12 + length
    width, height = size
    raw = zlib.decompress(data)
    stride = 1 + width * 4
    rows = []
    for y in range(height):
        assert raw[y * stride] == 0
        row = raw[y * stride + 1:(y + 1) * stride]
        rows.append([tuple(row[x * 4:x * 4 + 4]) for x in range(width)])
    return rows


def header(width, height, bits, colors=0):
    return struct.pack("<IiiHHIIiiII", 40, width, height * 2, 1, bits, 0, 0, 0, 0, colors, 0)


class ExeIconTest(unittest.TestCase):
    def test_png_passes_through(self):
        png = exe_icon.rgba_to_png(1, 1, bytes((1, 2, 3, 4)))
        self.assertIs(exe_icon.icon_png(png), png)

    def test_32_bit_with_alpha_is_top_down_rgba(self):
        # bottom row first: (blue, green, red, alpha) per pixel
        bottom = bytes((255, 0, 0, 255, 0, 255, 0, 128))     # blue, half-transparent green
        top = bytes((0, 0, 255, 255, 255, 255, 255, 0))      # red, transparent white
        rows = decode(exe_icon.dib_to_png(header(2, 2, 32) + bottom + top))
        self.assertEqual(rows[0], [(255, 0, 0, 255), (255, 255, 255, 0)])
        self.assertEqual(rows[1], [(0, 0, 255, 255), (0, 255, 0, 128)])

    def test_24_bit_uses_the_and_mask(self):
        stride = 8                                           # 2 pixels * 3 bytes, padded to 4
        bottom = bytes((255, 0, 0, 0, 255, 0)) + bytes(stride - 6)   # blue, green
        top = bytes((0, 0, 255, 9, 9, 9)) + bytes(stride - 6)        # red, masked out
        mask = bytes(4) + bytes((0b01000000, 0, 0, 0))       # bottom row first; top row: second pixel transparent
        rows = decode(exe_icon.dib_to_png(header(2, 2, 24) + bottom + top + mask))
        self.assertEqual(rows[0], [(255, 0, 0, 255), (9, 9, 9, 0)])
        self.assertEqual(rows[1], [(0, 0, 255, 255), (0, 255, 0, 255)])

    def test_4_bit_palette(self):
        palette = bytes((0, 0, 255, 0,  255, 0, 0, 0)) + bytes(4 * 14)    # entry 0 red, entry 1 blue (BGRA order)
        bottom = bytes((0x01, 0, 0, 0))                      # entries 0, 1
        top = bytes((0x10, 0, 0, 0))                         # entries 1, 0
        mask = bytes(4) * 2
        rows = decode(exe_icon.dib_to_png(header(2, 2, 4, 16) + palette + bottom + top + mask))
        self.assertEqual(rows[0], [(0, 0, 255, 255), (255, 0, 0, 255)])
        self.assertEqual(rows[1], [(255, 0, 0, 255), (0, 0, 255, 255)])

    def test_32_bit_without_any_alpha_is_opaque(self):
        pixels = bytes((10, 20, 30, 0)) * 4
        rows = decode(exe_icon.dib_to_png(header(2, 2, 32) + pixels + bytes(8)))
        self.assertEqual(rows[0][0], (30, 20, 10, 255))

    def test_unsupported_images_are_refused(self):
        with self.assertRaises(ValueError):
            exe_icon.dib_to_png(header(2, 2, 16) + bytes(64))
        compressed = struct.pack("<IiiHHIIiiII", 40, 2, 4, 1, 8, 1, 0, 0, 0, 0, 0)
        with self.assertRaises(ValueError):
            exe_icon.dib_to_png(compressed + bytes(64))


if __name__ == "__main__":
    unittest.main()
