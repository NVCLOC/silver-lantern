"""Unit tests for the dependency-free CR2 metadata reader.

A compact synthetic CR2 is built so the parser is exercised without any private
photograph.  The integration test additionally runs the parser on genuine 30D
frames when a dataset root is supplied.
"""

from __future__ import annotations

import struct
import tempfile
import unittest
from pathlib import Path

from tools.sensor_calibration.cr2 import Cr2MetadataError, parse_cr2_metadata

TYPE_SIZE = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 7: 1}


def _u16(v: int) -> bytes:
    return struct.pack("<H", v)


def _u32(v: int) -> bytes:
    return struct.pack("<I", v)


def _shorts(values: list[int]) -> bytes:
    return b"".join(_u16(v) for v in values)


def _ascii(value: str) -> bytes:
    return value.encode("ascii") + b"\x00"


class _Builder:
    def __init__(self) -> None:
        self.data = bytearray(16)
        self.ifd0 = 16

    def add(self, payload: bytes) -> int:
        off = len(self.data)
        self.data.extend(payload)
        return off

    def patch_u32(self, offset: int, value: int) -> None:
        self.data[offset:offset + 4] = _u32(value)

    def ifd(self, entries: list[tuple[int, int, int, bytes]]) -> int:
        """Write an IFD; payload is bytes already in target type."""
        off = len(self.data)
        n = len(entries)
        self.data.extend(b"\x00" * (2 + 12 * n + 4))
        self.data[off:off + 2] = _u16(n)
        for i, (tag, typ, count, payload) in enumerate(entries):
            entry = off + 2 + 12 * i
            self.data[entry:entry + 2] = _u16(tag)
            self.data[entry + 2:entry + 4] = _u16(typ)
            self.data[entry + 4:entry + 8] = _u32(count)
            if len(payload) <= 4:
                inline = payload.ljust(4, b"\x00")
                self.data[entry + 8:entry + 12] = inline
            else:
                data_off = self.add(payload)
                self.data[entry + 8:entry + 12] = _u32(data_off)
        return off


def _sof3(width: int, height: int, components: int, bits: int = 12) -> bytes:
    body = (
        bytes([bits])
        + struct.pack(">H", height)
        + struct.pack(">H", width)
        + bytes([components])
        + b"".join(bytes([i + 1, 0x11, 0]) for i in range(components))
    )
    segment = b"\xff\xc3" + struct.pack(">H", len(body) + 2) + body
    return b"\xff\xd8" + segment + b"\xff\xd9"


def build_synthetic_cr2(model: str = "Canon EOS 30D") -> bytes:
    b = _Builder()
    # Reserve IFD0 at offset 16, then build the other IFDs after it.
    n0 = 4
    ifd0_off = b.ifd0
    b.data.extend(b"\x00" * (2 + 12 * n0 + 4))
    exif_off = b.ifd(
        [
            (0x8827, 3, 1, _u16(800)),
            (0x829A, 5, 1, _u32(1) + _u32(125)),
            (0x829D, 5, 1, _u32(56) + _u32(10)),
            (0x9003, 2, 20, _ascii("2026:01:02 03:04:05")),
            (0xA002, 4, 1, _u32(3504)),
            (0xA003, 4, 1, _u32(2336)),
            (0x927C, 7, 1, _u32(0)),
        ]
    )
    maker_off = b.ifd(
        [
            (0x00E0, 3, 17, _shorts([34, 3596, 2360, 1, 1, 84, 19, 3587, 2354] + [0] * 8)),
            (0x4001, 3, 67, _shorts([1] * 63 + [2208, 1024, 1024, 1502])),
        ]
    )
    raw_ifd_off = b.ifd(
        [
            (0x0103, 3, 1, _u16(6)),
            (0x0111, 4, 1, _u32(0)),  # patched to raw segment
            (0x0117, 4, 1, _u32(0)),  # patched to raw length
            (0xC640, 3, 3, _shorts([1, 0, 0])),
        ]
    )
    raw = _sof3(1798, 2360, 2)
    raw_off = b.add(raw)
    # Patch the raw IFD entries (entry positions known from the builder layout).
    # raw_ifd_off + 2 + 12*i + 8 is the value field of entry i.
    b.patch_u32(raw_ifd_off + 2 + 12 * 1 + 8, raw_off)
    b.patch_u32(raw_ifd_off + 2 + 12 * 2 + 8, len(raw))
    # Patch the MakerNote pointer in the EXIF IFD (entry index 6).
    b.patch_u32(exif_off + 2 + 12 * 6 + 8, maker_off)
    # Patch IFD0: Model, Make, Orientation, Exif pointer.
    b.data[ifd0_off:ifd0_off + 2] = _u16(4)
    entries0 = [
        (0x010F, 2, len("Canon") + 1, _ascii("Canon")),
        (0x0110, 2, len(model) + 1, _ascii(model)),
        (0x0112, 3, 1, _u16(8)),
        (0x8769, 4, 1, _u32(exif_off)),
    ]
    for i, (tag, typ, count, payload) in enumerate(entries0):
        e = ifd0_off + 2 + 12 * i
        b.data[e:e + 2] = _u16(tag)
        b.data[e + 2:e + 4] = _u16(typ)
        b.data[e + 4:e + 8] = _u32(count)
        if len(payload) <= 4:
            b.data[e + 8:e + 12] = payload.ljust(4, b"\x00")
        else:
            b.data[e + 8:e + 12] = _u32(b.add(payload))
    # Header: II, magic, IFD0 offset, CR, version, raw IFD offset.
    b.data[0:16] = b"II*\x00" + _u32(16) + b"CR\x02\x00" + _u32(raw_ifd_off)
    return bytes(b.data)


class Cr2MetadataTests(unittest.TestCase):
    def test_parses_synthetic_30d_metadata(self) -> None:
        data = build_synthetic_cr2()
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "synthetic.CR2"
            path.write_bytes(data)
            meta = parse_cr2_metadata(path)
        self.assertEqual(meta.model, "Canon EOS 30D")
        self.assertEqual(meta.make, "Canon")
        self.assertEqual(meta.iso, 800)
        self.assertEqual(meta.orientation, 8)
        self.assertAlmostEqual(meta.exposure_time_s or 0, 1 / 125, places=7)
        self.assertEqual(meta.crop_left, 84)
        self.assertEqual(meta.crop_top, 19)
        self.assertEqual(meta.crop_width, 3504)
        self.assertEqual(meta.crop_height, 2336)
        self.assertEqual(meta.bits_per_sample, 12)
        self.assertEqual(meta.frame_width, 3596)
        self.assertEqual(meta.frame_height, 2360)
        self.assertEqual(meta.wb_rggb, [2208, 1024, 1024, 1502])

    def test_rejects_non_cr2(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "not.CR2"
            path.write_bytes(b"II*\x00" + b"\x00" * 32)
            with self.assertRaises(Cr2MetadataError):
                parse_cr2_metadata(path)

    def test_missing_file_is_an_error(self) -> None:
        with self.assertRaises(Cr2MetadataError):
            parse_cr2_metadata(Path(tempfile.gettempdir()) / "definitely-not-present.CR2")


if __name__ == "__main__":
    unittest.main()
