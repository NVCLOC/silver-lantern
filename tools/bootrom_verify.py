#!/usr/bin/env python3
"""Check an offline EOS 30D bootloader capture against the hardware fact probe."""

import argparse
import hashlib
import os
from pathlib import Path
import stat
import struct
import sys
import zlib


WINDOW_SIZE = 0x10000
SECTOR_SIZE = 0x2000
# VERIFICATION.md, "EOS 30D bootloader fact probe on hardware (2026-12-01)".
PROBE_CRC = 0xF2139226
PROBE_SECTORS = (0x1E54, 0x1EE9, 0x1F8B, 0x1F56, 0x1F44, 0x1F6F, 0x1F26, 0x0A9F)
PROBE_WORDS = {
    0x0000: 0xE59FF018,
    0x0020: 0xFFFF0044,
    0x0234: 0xE3A00502,
    0x0238: 0xE1A0F000,
    0x0518: 0xF8000004,
}
PROBE_STRINGS = {
    0x2AB8: b"AUTOEXEC.BIN",
    0x4614: b"EOS_DEVELOP",
    0x4620: b"BOOTDISK",
}
WINDOW_OFFSETS = {
    WINDOW_SIZE: (0,),
    0x800000: (0x7F0000,),                 # complete flash at 0xF8000000
    0x1000000: (0x7F0000, 0xFF0000),      # ROM1 mapped at 0xFF000000
}


def mismatch(window):
    if len(window) != WINDOW_SIZE:
        return "short bootloader window"
    crc = zlib.crc32(window)
    if crc != PROBE_CRC:
        return f"CRC-32 {crc:08X}, expected {PROBE_CRC:08X}"
    sectors = tuple(
        SECTOR_SIZE - window[off:off + SECTOR_SIZE].count(0xFF)
        for off in range(0, WINDOW_SIZE, SECTOR_SIZE)
    )
    if sectors != PROBE_SECTORS:
        return "non-erased counts per sector differ from the probe"
    for offset, expected in PROBE_WORDS.items():
        if struct.unpack_from("<I", window, offset)[0] != expected:
            return f"bootloader word differs at offset 0x{offset:04X}"
    for offset, expected in PROBE_STRINGS.items():
        if not window.startswith(expected, offset):
            return f"bootloader string differs at offset 0x{offset:04X}"
    return None


def identify(capture):
    info = os.fstat(capture.fileno())
    if not stat.S_ISREG(info.st_mode):
        raise ValueError("input must be a regular capture file")
    offsets = WINDOW_OFFSETS.get(info.st_size)
    if offsets is None:
        raise ValueError(f"unsupported size {info.st_size}; expected 64 KiB, 8 MiB, or 16 MiB")

    windows = []
    failures = []
    for offset in offsets:
        capture.seek(offset)
        window = capture.read(WINDOW_SIZE)
        error = mismatch(window)
        if error:
            failures.append(f"0x{offset:06X}: {error}")
        else:
            windows.append((offset, window))
    if not windows:
        raise ValueError("no window matches the hardware probe (" + ", ".join(failures) + ")")

    first = windows[0][1]
    if any(window != first for _, window in windows[1:]):
        raise ValueError("both windows match the fingerprint but differ byte-for-byte")
    return [offset for offset, _ in windows], hashlib.sha256(first).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path, help="64 KiB, 8 MiB flash, or 16 MiB ROM1 file")
    args = parser.parse_args()
    try:
        if not args.capture.is_file():
            raise ValueError("input must be a regular capture file")
        with args.capture.open("rb") as capture:
            offsets, digest = identify(capture)
    except (OSError, ValueError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    print("PASS: capture matches the 2026-12-01 probe fingerprint")
    print("Window file offsets:", ", ".join(f"0x{offset:06X}" for offset in offsets))
    print(f"Window CRC-32: {PROBE_CRC:08X}")
    print(f"Window SHA-256: {digest}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
