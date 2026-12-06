"""An icon image of a Windows executable as a PNG, for the app icon taken from the player's installed game.

An icon image inside a .exe is either a PNG (Windows Vista and later icons, usually the 256 px one) or a DIB: a
BITMAPINFOHEADER, the pixels bottom-up, and for images without an alpha channel a 1-bit AND mask. Older games have
only DIBs. This module turns either into PNG bytes with the standard library alone.
"""
import struct
import zlib

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def _chunk(kind, data):
    body = kind + data
    return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def rgba_to_png(width, height, rgba):
    """PNG bytes of width x height RGBA pixels (rows top to bottom, 4 bytes per pixel)."""
    rows = b"".join(b"\x00" + bytes(rgba[y * width * 4:(y + 1) * width * 4]) for y in range(height))
    return (PNG_SIGNATURE + _chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + _chunk(b"IDAT", zlib.compress(rows, 9)) + _chunk(b"IEND", b""))


def dib_to_png(data):
    """PNG bytes of an icon's DIB image (1, 4, 8, 24 or 32 bits per pixel, uncompressed)."""
    header, width, double_height, planes, bits, compression = struct.unpack_from("<IiiHHI", data, 0)
    height = double_height // 2
    if header < 40 or width <= 0 or height <= 0 or compression != 0 or bits not in (1, 4, 8, 24, 32):
        raise ValueError(f"unsupported icon image: {width}x{height}, {bits} bits, compression {compression}")
    colors_used = struct.unpack_from("<I", data, 32)[0]
    at = header
    palette = []
    if bits <= 8:
        count = colors_used or 1 << bits
        palette = [struct.unpack_from("<BBB", data, at + 4 * i)[::-1] for i in range(count)]   # BGR -> RGB
        at += 4 * count
    stride = ((width * bits + 31) // 32) * 4
    xor = at
    mask = xor + stride * height
    mask_stride = ((width + 31) // 32) * 4
    has_mask = len(data) >= mask + mask_stride * height
    pixels = bytearray(width * height * 4)
    alpha_seen = False
    for y in range(height):
        row = xor + stride * (height - 1 - y)               # the image is stored bottom-up
        for x in range(width):
            if bits == 32:
                b, g, r, a = data[row + 4 * x:row + 4 * x + 4]
                alpha_seen = alpha_seen or a != 0
            elif bits == 24:
                b, g, r = data[row + 3 * x:row + 3 * x + 3]
                a = 255
            else:
                per_byte = 8 // bits
                value = (data[row + x // per_byte] >> (8 - bits * (x % per_byte + 1))) & ((1 << bits) - 1)
                r, g, b = palette[value] if value < len(palette) else (0, 0, 0)
                a = 255
            out = (y * width + x) * 4
            pixels[out:out + 4] = bytes((r, g, b, a))
    if bits == 32 and not alpha_seen:
        for i in range(3, len(pixels), 4):                  # a 32-bit image without alpha: opaque
            pixels[i] = 255
    if bits != 32 or not alpha_seen:
        if has_mask:
            for y in range(height):
                row = mask + mask_stride * (height - 1 - y)
                for x in range(width):
                    if data[row + x // 8] >> (7 - x % 8) & 1:
                        pixels[(y * width + x) * 4 + 3] = 0
    return rgba_to_png(width, height, pixels)


def icon_png(image):
    """PNG bytes of one icon image's resource data (already a PNG, or a DIB)."""
    return image if image[:8] == PNG_SIGNATURE else dib_to_png(image)
