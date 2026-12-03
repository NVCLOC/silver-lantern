#!/usr/bin/env python3
"""Build the Q7 route-B FAT16 card image: AUTOEXEC.BIN plus A:/SL/ENGINE.BIN, ordinary files only.

Usage (WSL):
  python3 tools/q7_card.py build BUILD_DIRECTORY OUTPUT.img
  python3 tools/q7_card.py verify BUILD_DIRECTORY IMAGE.img
  python3 tools/q7_card.py self-test BUILD_DIRECTORY

The image is tools/autoload_card.py's strict FAT16 card (every one of its boot checks
still applies) with one extra root directory, SL, holding ENGINE.BIN. `verify` re-reads
both files through the FAT chains, as a FAT16 reader would, and compares them byte for
byte with the build. `self-test` builds an image in memory and shows that verify rejects
damaged copies. No camera data is written here, and the image holds no DCIM folder.
GPLv2. Part of Silver Lantern.
"""
from pathlib import Path
import argparse
import struct

import autoload_card as card


def entry(name, attr, start, size=0):
    ent = bytearray(32)
    ent[:11] = name
    ent[11] = attr
    struct.pack_into("<HI", ent, 26, start, size)
    return ent


def geometry(img):
    vbr = card.PART_START * card.SECTOR
    spc = img[vbr + 13]
    fat_size = struct.unpack_from("<H", img, vbr + 22)[0] * card.SECTOR
    fat = vbr + card.RESERVED * card.SECTOR
    root = fat + card.FATS * fat_size
    data = root + card.ROOT_SECTORS * card.SECTOR
    return spc * card.SECTOR, fat, fat_size, root, data


def image(boot, module):
    if not module or len(module) > 256 * 1024:
        raise ValueError("module size outside Q7 envelope")
    img = bytearray(card.build_image(boot))
    cluster, fat, fat_size, root, data = geometry(img)
    directory = 2 + (len(boot) + cluster - 1) // cluster
    first = directory + 1
    count = (len(module) + cluster - 1) // cluster
    if data + (first - 2 + count) * cluster > len(img):
        raise ValueError("insufficient image capacity")
    for n in range(card.FATS):
        base = fat + n * fat_size
        for c in range(directory, first + count):
            if struct.unpack_from("<H", img, base + c * 2)[0]:
                raise ValueError(f"cluster {c} already allocated")
            link = 0xFFFF if c in (directory, first + count - 1) else c + 1
            struct.pack_into("<H", img, base + c * 2, link)
    if any(img[root + 32:root + 64]):
        raise ValueError("root slot 1 already used")
    img[root + 32:root + 64] = entry(b"SL         ", 0x10, directory)
    d = data + (directory - 2) * cluster
    img[d:d + 96] = (entry(b".          ", 0x10, directory) + entry(b"..         ", 0x10, 0) +
                     entry(b"ENGINE  BIN", 0x20, first, len(module)))
    off = d + cluster
    img[off:off + len(module)] = module
    if not all(ok for _, ok, _ in card.verify_image(img, boot)):
        raise ValueError("boot image failed verification")
    return bytes(img)


def read_file(img, path):
    """Follow FAT16 directory entries and cluster chains; both FAT copies must agree."""
    cluster, fat, fat_size, root, data = geometry(img)
    if img[fat:fat + fat_size] != img[fat + fat_size:fat + 2 * fat_size]:
        raise ValueError("FAT copies differ")

    def chain(start):
        seen, c = [], start
        while 2 <= c < 0xFFF8:
            if c in seen or len(seen) > 65536:
                raise ValueError("FAT chain loops")
            seen.append(c)
            c = struct.unpack_from("<H", img, fat + 2 * c)[0]
        if c < 0xFFF8:
            raise ValueError(f"FAT chain from {start} ends in {c:#x}")
        return seen

    def lookup(entries, name):
        for i in range(0, len(entries), 32):
            ent = entries[i:i + 32]
            if ent[0] == 0:
                break
            if ent[:11] == name and ent[0] != 0xE5:
                return ent[11], struct.unpack_from("<H", ent, 26)[0], struct.unpack_from("<I", ent, 28)[0]
        raise ValueError(f"{name!r} not found")

    entries = bytes(img[root:root + card.ROOT_SECTORS * card.SECTOR])
    parts = path.split("/")
    for depth, part in enumerate(parts):
        stem, _, ext = part.partition(".")
        attr, start, size = lookup(entries, f"{stem:<8}{ext:<3}".encode())
        clusters = chain(start)
        blob = b"".join(img[data + (c - 2) * cluster:data + (c - 1) * cluster] for c in clusters)
        if depth < len(parts) - 1:
            if not attr & 0x10:
                raise ValueError(f"{part} is not a directory")
            entries = blob
        else:
            if attr & 0x10 or len(clusters) != max(1, (size + cluster - 1) // cluster):
                raise ValueError(f"{part}: size {size} does not match its chain")
            return blob[:size]


def verify(img, boot, module):
    checks = [(name, ok) for name, ok, _ in card.verify_image(img, boot)]
    checks.append(("autoexec-readback", read_file(img, "AUTOEXEC.BIN") == boot))
    checks.append(("engine-readback", read_file(img, "SL/ENGINE.BIN") == module))
    return checks


def self_test(boot, module):
    img = image(boot, module)
    checks = verify(img, boot, module)
    assert all(ok for _, ok in checks), checks
    cluster, fat, fat_size, root, data = geometry(img)
    d = data + (2 + (len(boot) + cluster - 1) // cluster - 2) * cluster
    start = struct.unpack_from("<H", img, d + 64 + 26)[0]
    controls = {
        "engine-byte": lambda b: b.__setitem__(d + cluster + 100, b[d + cluster + 100] ^ 1),
        "engine-size": lambda b: struct.pack_into("<I", b, d + 64 + 28, len(module) - 1),
        "fat-copy": lambda b: struct.pack_into("<H", b, fat + 2 * start, 0x0000),
        "fat-both": lambda b: [struct.pack_into("<H", b, fat + n * fat_size + 2 * start, 0xFFFF)
                               for n in range(card.FATS)],
        "sl-name": lambda b: b.__setitem__(slice(root + 32, root + 34), b"XX"),
    }
    for name, damage in controls.items():
        bad = bytearray(img)
        damage(bad)
        try:
            ok = all(ok for _, ok in verify(bytes(bad), boot, module))
        except ValueError:
            ok = False
        assert not ok, f"control {name} accepted"
        print(f"ctl {name:12s} rejected")
    print(f"self-test: PASS ({len(checks)} checks, {len(controls)}/{len(controls)} controls rejected)")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=("build", "verify", "self-test"))
    ap.add_argument("build", type=Path)
    ap.add_argument("image", type=Path, nargs="?")
    a = ap.parse_args()
    boot = (a.build / "AUTOEXEC.BIN").read_bytes()
    module = (a.build / "SL/ENGINE.BIN").read_bytes()
    if a.cmd == "self-test":
        self_test(boot, module)
    elif a.cmd == "build":
        contents = image(boot, module)
        with a.image.open("xb") as output:
            output.write(contents)
        print(f"wrote {a.image} ({len(contents)} B)")
    else:
        checks = verify(a.image.read_bytes(), boot, module)
        for name, ok in checks:
            print(f"{'PASS' if ok else 'FAIL'} {name}")
        if not all(ok for _, ok in checks):
            raise SystemExit("verify: FAIL")
        print(f"verify: PASS ({len(checks)}/{len(checks)})")


if __name__ == "__main__":
    main()
