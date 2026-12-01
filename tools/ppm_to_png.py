#!/usr/bin/env python3
"""Convert binary PPM (P6) files to PNG with the Python standard library only.

Usage: python3 tools/ppm_to_png.py FILE.ppm [FILE.ppm ...]

Each FILE.ppm gets a sibling FILE.png.  The converter is deliberately small and
dependency-free so the diagnostic preview can be regenerated offline.
"""

import struct
import sys
import zlib


def _read_token(data, pos):
    n = len(data)
    while pos < n:
        c = data[pos:pos + 1]
        if c in b" \t\r\n":
            pos += 1
        elif c == b"#":
            while pos < n and data[pos:pos + 1] not in b"\r\n":
                pos += 1
        else:
            break
    start = pos
    while pos < n and data[pos:pos + 1] not in b" \t\r\n":
        pos += 1
    if start == pos:
        raise ValueError("truncated PPM header")
    return data[start:pos], pos


def read_ppm(path):
    data = open(path, "rb").read()
    tokens = []
    pos = 0
    for _ in range(4):
        tok, pos = _read_token(data, pos)
        tokens.append(tok)
    magic, width, height, maxval = tokens
    if magic != b"P6":
        raise ValueError("%s: not a binary PPM (P6)" % path)
    width, height, maxval = int(width), int(height), int(maxval)
    if maxval != 255:
        raise ValueError("%s: only 8-bit PPM is supported" % path)
    if pos >= len(data) or data[pos:pos + 1] not in b" \t\r\n":
        raise ValueError("%s: missing header terminator" % path)
    pos += 1
    size = width * height * 3
    pixels = data[pos:pos + size]
    if len(pixels) != size:
        raise ValueError("%s: truncated pixel data" % path)
    return width, height, pixels


def _chunk(kind, payload):
    body = kind + payload
    return struct.pack(">I", len(payload)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def write_png(path, width, height, pixels):
    stride = width * 3
    raw = b"".join(b"\x00" + pixels[y * stride:(y + 1) * stride] for y in range(height))
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    png = (b"\x89PNG\r\n\x1a\n" + _chunk(b"IHDR", ihdr) +
           _chunk(b"IDAT", zlib.compress(raw, 9)) + _chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


def main(argv):
    if not argv:
        sys.stderr.write(__doc__)
        return 2
    for src in argv:
        width, height, pixels = read_ppm(src)
        dst = src[:-4] + ".png" if src.lower().endswith(".ppm") else src + ".png"
        write_png(dst, width, height, pixels)
        print("%s -> %s (%dx%d)" % (src, dst, width, height))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
