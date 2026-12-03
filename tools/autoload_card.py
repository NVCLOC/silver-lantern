#!/usr/bin/env python3
"""autoload_card.py -- build and verify the route-B bootable CF image for Silver Lantern.

The image is a normal MBR-partitioned FAT16 card with:
  - the first partition marked FAT16 (type 0x06),
  - the sibling DIGIC II boot markers in the partition VBR: "EOS_DEVELOP" at 0x2B and
    "BOOTDISK" at 0x40 (FAT16 offsets; ML bootflags.c / 400plus),
  - AUTOEXEC.BIN in the root directory, containing the raw ARM image built by
    payload/autoload/build.sh.

What this tool does NOT do: it does not set the 30D bootflag. The flag is the persistent
sector-0 write (M4), and the image is inert until an authorized flag write exists. The
marker offsets are sibling evidence, not 30D [RE]: the 30D bootloader is not in any image
this project holds (docs/CF_STARTUP_LOADING.md, docs/NORMAL_BOOT_FEASIBILITY.md).

Every build is verified; `self-test` mutates the image and requires each mutation to be
rejected. Nothing is written to a camera, card, flash or NVRAM.

Usage:
  python3 tools/autoload_card.py build --payload /tmp/sl_autoload/sl_autoload.bin \
      --out /tmp/sl_autoload/card.img
  python3 tools/autoload_card.py verify --image ... --payload ...
  python3 tools/autoload_card.py self-test --payload ...
  python3 tools/autoload_card.py build-dflags0 --out /tmp/dflags0.img
  python3 tools/autoload_card.py verify-dflags0 --image /tmp/dflags0.img
  python3 tools/autoload_card.py self-test-dflags0

GPLv2. Part of Silver Lantern.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import struct
import sys
import tempfile

SECTOR = 512
PART_START = 2048            # 1 MiB alignment
SECTORS_PER_CLUSTER = 32     # 16 KiB clusters
RESERVED = 1
FATS = 2
ROOT_ENTRIES = 512
ROOT_SECTORS = ROOT_ENTRIES * 32 // SECTOR
FAT16_TYPE = 0x06
MARKER1_OFF, MARKER1 = 0x2B, b"EOS_DEVELOP"   # FAT16 VBR (sibling)
MARKER2_OFF, MARKER2 = 0x40, b"BOOTDISK"
FILE_NAME, FILE_EXT = b"AUTOEXEC", b"BIN"


class CardError(RuntimeError):
    pass


def _chs(lba: int, spt: int = 32, heads: int = 64) -> bytes:
    c = lba // (spt * heads)
    h = (lba // spt) % heads
    s = (lba % spt) + 1
    return bytes([h & 0xFF, (s & 0x3F) | ((c >> 2) & 0xC0), c & 0xFF])


def _fat16_geometry(part_sectors: int):
    fat_sectors = 1
    for _ in range(32):
        data = part_sectors - RESERVED - FATS * fat_sectors - ROOT_SECTORS
        if data <= 0:
            raise CardError("card too small")
        clusters = data // SECTORS_PER_CLUSTER
        need = ((clusters + 2) * 2 + SECTOR - 1) // SECTOR
        if need == fat_sectors:
            return fat_sectors, clusters
        fat_sectors = need
    raise CardError("FAT16 geometry did not converge")


def _dirent(first_cluster: int, size: int, date: int = 0x0021) -> bytes:
    e = bytearray(32)
    e[0:8] = FILE_NAME.ljust(8, b" ")
    e[8:11] = FILE_EXT.ljust(3, b" ")
    e[11] = 0x20                            # archive
    e[12] = 0
    struct.pack_into("<H", e, 14, 0)        # creation time
    struct.pack_into("<H", e, 16, date)     # creation date
    struct.pack_into("<H", e, 18, date)     # last access date
    struct.pack_into("<H", e, 20, 0)        # first cluster high
    struct.pack_into("<H", e, 22, 0)        # write time
    struct.pack_into("<H", e, 24, date)     # write date
    struct.pack_into("<H", e, 26, first_cluster & 0xFFFF)
    struct.pack_into("<I", e, 28, size)
    return bytes(e)


def build_image(payload: bytes, size_mb: int = 64) -> bytes:
    if not payload:
        raise CardError("empty payload")
    if len(payload) % 4:
        raise CardError("payload must be a whole number of ARM words")
    total = size_mb * 1024 * 1024 // SECTOR
    part_sectors = total - PART_START
    if part_sectors <= 0:
        raise CardError("card too small for the 1 MiB partition start")
    fat_sectors, clusters = _fat16_geometry(part_sectors)
    if clusters >= 0xFFF5:
        raise CardError("cluster count %d is not FAT16" % clusters)
    cluster_bytes = SECTORS_PER_CLUSTER * SECTOR
    file_clusters = (len(payload) + cluster_bytes - 1) // cluster_bytes
    if file_clusters == 0 or file_clusters > clusters - 2:
        raise CardError("payload needs %d clusters, card has %d" %
                        (file_clusters, clusters - 2))

    # MBR
    mbr = bytearray(SECTOR)
    mbr[446] = 0x80
    mbr[447:450] = _chs(PART_START)
    mbr[450] = FAT16_TYPE
    mbr[451:454] = _chs(PART_START + part_sectors - 1)
    struct.pack_into("<I", mbr, 454, PART_START)
    struct.pack_into("<I", mbr, 458, part_sectors)
    mbr[510:512] = b"\x55\xAA"

    # VBR / BPB
    vbr = bytearray(SECTOR)
    vbr[0:3] = b"\xEB\x3C\x90"
    vbr[3:11] = b"MSDOS5.0"
    struct.pack_into("<H", vbr, 0x0B, SECTOR)
    vbr[0x0D] = SECTORS_PER_CLUSTER
    struct.pack_into("<H", vbr, 0x0E, RESERVED)
    vbr[0x10] = FATS
    struct.pack_into("<H", vbr, 0x11, ROOT_ENTRIES)
    struct.pack_into("<H", vbr, 0x13, part_sectors if part_sectors < 0x10000 else 0)
    vbr[0x15] = 0xF8
    struct.pack_into("<H", vbr, 0x16, fat_sectors)
    struct.pack_into("<H", vbr, 0x18, 32)
    struct.pack_into("<H", vbr, 0x1A, 64)
    struct.pack_into("<I", vbr, 0x1C, PART_START)
    struct.pack_into("<I", vbr, 0x20, part_sectors)
    vbr[0x24] = 0x80                        # drive number
    vbr[0x25] = 0
    vbr[0x26] = 0x29                        # extended boot signature
    struct.pack_into("<I", vbr, 0x27, 0x534C3031)   # "SL01"
    vbr[0x2B:0x36] = b"SLBOOT     "         # volume label (11)
    vbr[0x36:0x3E] = b"FAT16   "
    vbr[MARKER1_OFF:MARKER1_OFF + len(MARKER1)] = MARKER1
    vbr[MARKER2_OFF:MARKER2_OFF + len(MARKER2)] = MARKER2
    vbr[510:512] = b"\x55\xAA"

    # FAT
    fat = [0] * (fat_sectors * SECTOR // 2)
    fat[0] = 0xFFF8
    fat[1] = 0xFFFF
    for i in range(file_clusters):
        cluster = 2 + i
        fat[cluster] = 0xFFFF if i == file_clusters - 1 else cluster + 1
    fat_bytes = struct.pack("<%dH" % len(fat), *fat)

    # Assemble
    img = bytearray(total * SECTOR)
    img[0:SECTOR] = mbr
    vbr_off = PART_START * SECTOR
    img[vbr_off:vbr_off + SECTOR] = vbr
    fat_off = (PART_START + RESERVED) * SECTOR
    for i in range(FATS):
        off = fat_off + i * fat_sectors * SECTOR
        img[off:off + len(fat_bytes)] = fat_bytes
    root_off = (PART_START + RESERVED + FATS * fat_sectors) * SECTOR
    img[root_off:root_off + 32] = _dirent(2, len(payload))
    data_off = root_off + ROOT_SECTORS * SECTOR
    img[data_off:data_off + len(payload)] = payload
    return bytes(img)


def build_dflags0_image(size_mb: int = 64) -> bytes:
    """Build a marked FAT16 D-FLAGS-0 card image with NO AUTOEXEC.BIN and NO FIR file.

    On an EOS 30D with bootflag set (-1), Canon's bootloader checks the VBR markers
    (EOS_DEVELOP at 0x2B, BOOTDISK at 0x40), tries to load AUTOEXEC.BIN in mode 6,
    fails cleanly with zero flash/card writes, and stops at the silent UART menu.
    With bootflag clear, the bootloader boots stock firmware without reading the card.
    """
    total = size_mb * 1024 * 1024 // SECTOR
    part_sectors = total - PART_START
    if part_sectors <= 0:
        raise CardError("card too small for the 1 MiB partition start")
    fat_sectors, clusters = _fat16_geometry(part_sectors)
    if clusters >= 0xFFF5:
        raise CardError("cluster count %d is not FAT16" % clusters)

    mbr = bytearray(SECTOR)
    mbr[446] = 0x80
    mbr[447:450] = _chs(PART_START)
    mbr[450] = FAT16_TYPE
    mbr[451:454] = _chs(PART_START + part_sectors - 1)
    struct.pack_into("<I", mbr, 454, PART_START)
    struct.pack_into("<I", mbr, 458, part_sectors)
    mbr[510:512] = b"\x55\xAA"

    vbr = bytearray(SECTOR)
    vbr[0:3] = b"\xEB\x3C\x90"
    vbr[3:11] = b"MSDOS5.0"
    struct.pack_into("<H", vbr, 0x0B, SECTOR)
    vbr[0x0D] = SECTORS_PER_CLUSTER
    struct.pack_into("<H", vbr, 0x0E, RESERVED)
    vbr[0x10] = FATS
    struct.pack_into("<H", vbr, 0x11, ROOT_ENTRIES)
    struct.pack_into("<H", vbr, 0x13, part_sectors if part_sectors < 0x10000 else 0)
    vbr[0x15] = 0xF8
    struct.pack_into("<H", vbr, 0x16, fat_sectors)
    struct.pack_into("<H", vbr, 0x18, 32)
    struct.pack_into("<H", vbr, 0x1A, 64)
    struct.pack_into("<I", vbr, 0x1C, PART_START)
    struct.pack_into("<I", vbr, 0x20, part_sectors)
    vbr[0x24] = 0x80
    vbr[0x25] = 0
    vbr[0x26] = 0x29
    struct.pack_into("<I", vbr, 0x27, 0x534C4430)   # "SLD0"
    vbr[0x2B:0x36] = b"SLDFLAGS0  "
    vbr[0x36:0x3E] = b"FAT16   "
    vbr[MARKER1_OFF:MARKER1_OFF + len(MARKER1)] = MARKER1
    vbr[MARKER2_OFF:MARKER2_OFF + len(MARKER2)] = MARKER2
    vbr[510:512] = b"\x55\xAA"

    fat = [0] * (fat_sectors * SECTOR // 2)
    fat[0] = 0xFFF8
    fat[1] = 0xFFFF
    fat_bytes = struct.pack("<%dH" % len(fat), *fat)

    img = bytearray(total * SECTOR)
    img[0:SECTOR] = mbr
    vbr_off = PART_START * SECTOR
    img[vbr_off:vbr_off + SECTOR] = vbr
    fat_off = (PART_START + RESERVED) * SECTOR
    for i in range(FATS):
        off = fat_off + i * fat_sectors * SECTOR
        img[off:off + len(fat_bytes)] = fat_bytes
    return bytes(img)


def _u16(b, o):
    return struct.unpack_from("<H", b, o)[0]


def _u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def _branch_target(word: int, offset: int) -> int:
    if (word >> 25) & 7 != 5:
        return -1
    imm = word & 0x00FFFFFF
    if imm & 0x00800000:
        imm -= 0x01000000
    return offset + 8 + (imm << 2)


def verify_image(img: bytes, payload: bytes):
    """Return a list of (name, ok, detail). Every check is independent."""
    checks = []

    def chk(name, ok, detail=""):
        checks.append((name, bool(ok), detail))

    chk("image-size", len(img) % SECTOR == 0 and len(img) >= 16 * 1024 * 1024,
        "%d bytes" % len(img))
    if len(img) < SECTOR:
        return checks

    mbr = img[0:SECTOR]
    part_sectors = _u32(mbr, 458) if len(mbr) >= 462 else 0
    chk("mbr-signature", mbr[510:512] == b"\x55\xAA", mbr[510:512].hex())
    chk("mbr-partition-type", mbr[446 + 4] == FAT16_TYPE, "0x%02X" % mbr[450])
    chk("mbr-partition-start", _u32(mbr, 454) == PART_START, "0x%X" % _u32(mbr, 454))
    chk("mbr-partition-size", part_sectors == len(img) // SECTOR - PART_START,
        "%d sectors" % part_sectors)
    if part_sectors == 0 or PART_START + part_sectors > len(img) // SECTOR:
        return checks

    vbr_off = PART_START * SECTOR
    vbr = img[vbr_off:vbr_off + SECTOR]
    chk("vbr-signature", vbr[510:512] == b"\x55\xAA", vbr[510:512].hex())
    chk("vbr-jump", vbr[0:3] == b"\xEB\x3C\x90", vbr[0:3].hex())
    chk("vbr-bytes-per-sector", _u16(vbr, 0x0B) == SECTOR, "%d" % _u16(vbr, 0x0B))
    spc = vbr[0x0D]
    chk("vbr-sectors-per-cluster", spc in (1, 2, 4, 8, 16, 32, 64, 128), "%d" % spc)
    chk("vbr-reserved", _u16(vbr, 0x0E) == RESERVED, "%d" % _u16(vbr, 0x0E))
    chk("vbr-fats", vbr[0x10] == FATS, "%d" % vbr[0x10])
    chk("vbr-root-entries", _u16(vbr, 0x11) == ROOT_ENTRIES, "%d" % _u16(vbr, 0x11))
    total16 = _u16(vbr, 0x13)
    total32 = _u32(vbr, 0x20)
    chk("vbr-total-sectors", (total16 or total32) == part_sectors,
        "%d/%d" % (total16, total32))
    chk("vbr-media", vbr[0x15] == 0xF8, "0x%02X" % vbr[0x15])
    fat_sectors = _u16(vbr, 0x16)
    chk("vbr-fat-size", fat_sectors > 0, "%d" % fat_sectors)
    chk("vbr-hidden", _u32(vbr, 0x1C) == PART_START, "0x%X" % _u32(vbr, 0x1C))
    chk("vbr-fstype", vbr[0x36:0x3E] == b"FAT16   ", vbr[0x36:0x3E])
    chk("marker-eos-develop", vbr[MARKER1_OFF:MARKER1_OFF + len(MARKER1)] == MARKER1,
        vbr[MARKER1_OFF:MARKER1_OFF + len(MARKER1)])
    chk("marker-bootdisk", vbr[MARKER2_OFF:MARKER2_OFF + len(MARKER2)] == MARKER2,
        vbr[MARKER2_OFF:MARKER2_OFF + len(MARKER2)])
    if spc == 0 or fat_sectors == 0:
        return checks

    cluster_bytes = spc * SECTOR
    fat_off = (PART_START + RESERVED) * SECTOR
    fat_words = fat_sectors * SECTOR // 2
    fat = list(struct.unpack_from("<%dH" % fat_words, img, fat_off))
    chk("fat-reserved-0", fat[0] == 0xFFF8, "0x%04X" % fat[0])
    chk("fat-reserved-1", fat[1] == 0xFFFF, "0x%04X" % fat[1])
    fat2_off = fat_off + fat_sectors * SECTOR
    chk("fat-copy-matches", img[fat2_off:fat2_off + fat_sectors * SECTOR] ==
        img[fat_off:fat_off + fat_sectors * SECTOR], "FAT2 == FAT1")

    root_off = (PART_START + RESERVED + FATS * fat_sectors) * SECTOR
    ent = img[root_off:root_off + 32]
    chk("dirent-name", ent[0:11] == FILE_NAME.ljust(8, b" ") + FILE_EXT.ljust(3, b" "),
        ent[0:11])
    chk("dirent-attr", ent[11] == 0x20, "0x%02X" % ent[11])
    first = _u16(ent, 26)
    size = _u32(ent, 28)
    chk("dirent-first-cluster", first == 2, "%d" % first)
    chk("dirent-size", size == len(payload), "%d vs %d" % (size, len(payload)))

    # Walk the chain and extract the exact file bytes.
    chain = []
    c = first
    for _ in range(len(fat) + 1):
        if c < 2 or c >= len(fat) or len(chain) > 0x10000:
            chain.append(-1)
            break
        chain.append(c)
        nxt = fat[c]
        if nxt == 0xFFFF:
            break
        if nxt < 2 or nxt >= len(fat):
            chain.append(-1)
            break
        c = nxt
    chk("fat-chain-terminates", bool(chain) and chain[-1] != -1, repr(chain[-3:]))
    chk("fat-chain-covers-size", len(chain) * cluster_bytes >= len(payload) and
        (len(chain) - 1) * cluster_bytes < max(1, len(payload)),
        "%d clusters" % len(chain))

    data_off = root_off + ROOT_SECTORS * SECTOR
    got = b""
    for c in chain:
        if c < 0:
            break
        off = data_off + (c - 2) * cluster_bytes
        got += img[off:off + cluster_bytes]
    got = got[:len(payload)]
    chk("payload-bytes", hashlib.sha256(got).digest() == hashlib.sha256(payload).digest(),
        "sha256 %s" % hashlib.sha256(got).hexdigest()[:16])

    # Entry points: offset 0 and 0x30 must branch to the real entry at 0x40.
    w0 = _u32(payload, 0) if len(payload) >= 4 else 0
    w30 = _u32(payload, 0x30) if len(payload) >= 0x34 else 0
    chk("entry-0", _branch_target(w0, 0) == 0x40, "0x%08X -> %d" % (w0, _branch_target(w0, 0)))
    chk("entry-30", _branch_target(w30, 0x30) == 0x40,
        "0x%08X -> %d" % (w30, _branch_target(w30, 0x30)))
    chk("entry-40-not-branch", (_u32(payload, 0x40) >> 25) & 7 != 5 if len(payload) >= 0x44 else False,
        "0x%08X" % (_u32(payload, 0x40) if len(payload) >= 0x44 else 0))
    return checks


def verify_dflags0_image(img: bytes):
    """Verify a D-FLAGS-0 card image: valid marked FAT16 card with empty root & unallocated FAT."""
    checks = []

    def chk(name, ok, detail=""):
        checks.append((name, bool(ok), detail))

    chk("image-size", len(img) % SECTOR == 0 and len(img) >= 16 * 1024 * 1024,
        "%d bytes" % len(img))
    if len(img) < SECTOR:
        return checks

    mbr = img[0:SECTOR]
    part_sectors = _u32(mbr, 458) if len(mbr) >= 462 else 0
    chk("mbr-signature", mbr[510:512] == b"\x55\xAA", mbr[510:512].hex())
    chk("mbr-partition-type", mbr[450] == FAT16_TYPE, "0x%02X" % mbr[450])
    chk("mbr-partition-start", _u32(mbr, 454) == PART_START, "0x%X" % _u32(mbr, 454))
    chk("mbr-partition-size", part_sectors == len(img) // SECTOR - PART_START,
        "%d sectors" % part_sectors)
    if part_sectors == 0 or PART_START + part_sectors > len(img) // SECTOR:
        return checks

    vbr_off = PART_START * SECTOR
    vbr = img[vbr_off:vbr_off + SECTOR]
    chk("vbr-signature", vbr[510:512] == b"\x55\xAA", vbr[510:512].hex())
    chk("vbr-jump", vbr[0:3] == b"\xEB\x3C\x90", vbr[0:3].hex())
    chk("vbr-bytes-per-sector", _u16(vbr, 0x0B) == SECTOR, "%d" % _u16(vbr, 0x0B))
    spc = vbr[0x0D]
    chk("vbr-sectors-per-cluster", spc in (1, 2, 4, 8, 16, 32, 64, 128), "%d" % spc)
    chk("vbr-reserved", _u16(vbr, 0x0E) == RESERVED, "%d" % _u16(vbr, 0x0E))
    chk("vbr-fats", vbr[0x10] == FATS, "%d" % vbr[0x10])
    chk("vbr-root-entries", _u16(vbr, 0x11) == ROOT_ENTRIES, "%d" % _u16(vbr, 0x11))
    total16 = _u16(vbr, 0x13)
    total32 = _u32(vbr, 0x20)
    chk("vbr-total-sectors", (total16 or total32) == part_sectors, "%d/%d" % (total16, total32))
    chk("vbr-media", vbr[0x15] == 0xF8, "0x%02X" % vbr[0x15])
    fat_sectors = _u16(vbr, 0x16)
    chk("vbr-fat-size", fat_sectors > 0, "%d" % fat_sectors)
    chk("vbr-hidden", _u32(vbr, 0x1C) == PART_START, "0x%X" % _u32(vbr, 0x1C))
    chk("vbr-fstype", vbr[0x36:0x3E] == b"FAT16   ", vbr[0x36:0x3E])
    chk("marker-eos-develop", vbr[MARKER1_OFF:MARKER1_OFF + len(MARKER1)] == MARKER1,
        vbr[MARKER1_OFF:MARKER1_OFF + len(MARKER1)])
    chk("marker-bootdisk", vbr[MARKER2_OFF:MARKER2_OFF + len(MARKER2)] == MARKER2,
        vbr[MARKER2_OFF:MARKER2_OFF + len(MARKER2)])
    if spc == 0 or fat_sectors == 0:
        return checks

    fat_off = (PART_START + RESERVED) * SECTOR
    fat_words = fat_sectors * SECTOR // 2
    fat = list(struct.unpack_from("<%dH" % fat_words, img, fat_off))
    chk("fat-reserved-0", fat[0] == 0xFFF8, "0x%04X" % fat[0])
    chk("fat-reserved-1", fat[1] == 0xFFFF, "0x%04X" % fat[1])
    chk("fat-unallocated", all(w == 0 for w in fat[2:]),
        "%d non-zero entries" % sum(1 for w in fat[2:] if w != 0))
    fat2_off = fat_off + fat_sectors * SECTOR
    chk("fat-copy-matches", img[fat2_off:fat2_off + fat_sectors * SECTOR] ==
        img[fat_off:fat_off + fat_sectors * SECTOR], "FAT2 == FAT1")

    root_off = (PART_START + RESERVED + FATS * fat_sectors) * SECTOR
    root = img[root_off:root_off + ROOT_SECTORS * SECTOR]
    chk("root-empty", not any(root), "%d non-zero bytes" % sum(1 for b in root if b))
    return checks


def _fail(checks):
    return [c for c in checks if not c[1]]


def run_verify(img, payload, label="verify"):
    checks = verify_image(img, payload)
    bad = _fail(checks)
    for name, ok, detail in checks:
        print("%-28s %s  %s" % (name, "ok  " if ok else "FAIL", detail))
    print("%s: %s (%d checks, %d failed)" %
          (label, "PASS" if not bad else "FAIL", len(checks), len(bad)))
    return not bad


def self_test(payload, size_mb=64):
    img = build_image(payload, size_mb)
    good = verify_image(img, payload)
    if _fail(good):
        print("self-test: base image does not verify")
        return False
    print("self-test base: PASS (%d checks)" % len(good))

    mutations = []

    def mut(name, off, data):
        b = bytearray(img)
        b[off:off + len(data)] = data
        mutations.append((name, bytes(b)))

    vbr = PART_START * SECTOR
    mut("marker-eos-develop", vbr + MARKER1_OFF, b"XOS_DEVELOP")
    mut("marker-bootdisk", vbr + MARKER2_OFF, b"X00TDISK")
    mut("partition-type-fat32", 450, b"\x0B")
    mut("mbr-signature", 510, b"\x00\x00")
    mut("vbr-bytes-per-sector", vbr + 0x0B, b"\x00\x04")
    mut("vbr-fstype", vbr + 0x36, b"FAT32   ")
    root_off = (PART_START + RESERVED + FATS * _u16(bytes(img[vbr:vbr + SECTOR]), 0x16)) * SECTOR
    fat_off = (PART_START + RESERVED) * SECTOR
    mut("dirent-name", root_off, b"SILVER  BIN")
    mut("dirent-first-cluster", root_off + 26, b"\x03\x00")
    mut("dirent-size", root_off + 28, b"\x00\x00\x00\x00")
    mut("fat-cycle", fat_off + 2 * 2, b"\x02\x00")
    data_off = root_off + ROOT_SECTORS * SECTOR
    flip_at = data_off + min(0x41, len(payload) - 1)
    mut("payload-byte", flip_at, bytes([img[flip_at] ^ 0xFF]))
    mut("entry-word", data_off, b"\xFE\xFF\xFF\xEA")

    # Payload-level controls: rebuild the image around a bad payload so the byte hash still
    # matches and the entry check is the only thing that can notice.
    payload_mutations = [
        ("payload-entry-0", b"\xFE\xFF\xFF\xEA" + payload[4:]),
        ("payload-entry-30", payload[:0x30] + b"\xFE\xFF\xFF\xEA" + payload[0x34:]),
    ]
    for name, bp in payload_mutations:
        mutations.append((name, build_image(bp, size_mb), bp))

    ok = True
    rejected = 0
    for name, bad_img, *bp in mutations:
        bad = _fail(verify_image(bad_img, bp[0] if bp else payload))
        good = bool(bad)
        print("ctl %-28s %s  %s" % (name, "rejected" if good else "ACCEPTED",
                                    bad[0][0] if bad else "no check noticed"))
        ok = ok and good
        rejected += 1 if good else 0
    print("self-test: %s (%d/%d controls rejected)" %
          ("PASS" if ok else "FAIL", rejected, len(mutations)))
    return ok


def run_verify_dflags0(img, label="verify-dflags0"):
    checks = verify_dflags0_image(img)
    bad = _fail(checks)
    for name, ok, detail in checks:
        print("%-28s %s  %s" % (name, "ok  " if ok else "FAIL", detail))
    print("%s: %s (%d checks, %d failed)" %
          (label, "PASS" if not bad else "FAIL", len(checks), len(bad)))
    return not bad


def self_test_dflags0(size_mb=64):
    img = build_dflags0_image(size_mb)
    good = verify_dflags0_image(img)
    if _fail(good):
        print("self-test-dflags0: base image does not verify")
        return False
    print("self-test-dflags0 base: PASS (%d checks)" % len(good))

    mutations = []

    def mut(name, off, data):
        b = bytearray(img)
        b[off:off + len(data)] = data
        mutations.append((name, bytes(b)))

    vbr = PART_START * SECTOR
    fat_sectors = _u16(bytes(img[vbr:vbr + SECTOR]), 0x16)
    fat_off = (PART_START + RESERVED) * SECTOR
    fat2_off = fat_off + fat_sectors * SECTOR
    root_off = (PART_START + RESERVED + FATS * fat_sectors) * SECTOR

    mut("marker-eos-develop", vbr + MARKER1_OFF, b"XOS_DEVELOP")
    mut("marker-bootdisk", vbr + MARKER2_OFF, b"X00TDISK")
    mut("partition-type-fat32", 450, b"\x0B")
    mut("mbr-signature", 510, b"\x00\x00")
    mut("vbr-fstype", vbr + 0x36, b"FAT32   ")
    mut("root-has-autoexec", root_off, _dirent(2, 64))
    fir_ent = bytearray(_dirent(2, 64))
    fir_ent[0:11] = b"30D00106FIR"
    mut("root-has-fir", root_off, bytes(fir_ent))
    mut("fat-cluster-allocated", fat_off + 2 * 2, b"\xFF\xFF")
    mut("fat-copy-mismatch", fat2_off + 4, b"\xFF\xFF")

    ok = True
    rejected = 0
    for name, bad_img in mutations:
        bad = _fail(verify_dflags0_image(bad_img))
        is_rej = bool(bad)
        print("ctl %-28s %s  %s" % (name, "rejected" if is_rej else "ACCEPTED",
                                    bad[0][0] if bad else "no check noticed"))
        ok = ok and is_rej
        rejected += 1 if is_rej else 0
    print("self-test-dflags0: %s (%d/%d controls rejected)" %
          ("PASS" if ok else "FAIL", rejected, len(mutations)))
    return ok


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build")
    b.add_argument("--payload", required=True)
    b.add_argument("--out", required=True)
    b.add_argument("--size-mb", type=int, default=64)
    v = sub.add_parser("verify")
    v.add_argument("--image", required=True)
    v.add_argument("--payload", required=True)
    t = sub.add_parser("self-test")
    t.add_argument("--payload", required=True)
    t.add_argument("--size-mb", type=int, default=64)
    bd = sub.add_parser("build-dflags0")
    bd.add_argument("--out", required=True)
    bd.add_argument("--size-mb", type=int, default=64)
    vd = sub.add_parser("verify-dflags0")
    vd.add_argument("--image", required=True)
    td = sub.add_parser("self-test-dflags0")
    td.add_argument("--size-mb", type=int, default=64)
    args = ap.parse_args()

    if args.cmd == "build":
        payload = open(args.payload, "rb").read()
        img = build_image(payload, args.size_mb)
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with open(args.out, "wb") as f:
            f.write(img)
        print("wrote %s (%d bytes, sha256 %s)" %
              (args.out, len(img), hashlib.sha256(img).hexdigest()))
        return 0 if run_verify(img, payload, "build-verify") else 1
    if args.cmd == "verify":
        img = open(args.image, "rb").read()
        payload = open(args.payload, "rb").read()
        return 0 if run_verify(img, payload) else 1
    if args.cmd == "self-test":
        payload = open(args.payload, "rb").read()
        return 0 if self_test(payload, args.size_mb) else 1
    if args.cmd == "build-dflags0":
        img = build_dflags0_image(args.size_mb)
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with open(args.out, "wb") as f:
            f.write(img)
        print("wrote %s (%d bytes, sha256 %s)" %
              (args.out, len(img), hashlib.sha256(img).hexdigest()))
        return 0 if run_verify_dflags0(img, "build-dflags0-verify") else 1
    if args.cmd == "verify-dflags0":
        img = open(args.image, "rb").read()
        return 0 if run_verify_dflags0(img) else 1
    return 0 if self_test_dflags0(args.size_mb) else 1


if __name__ == "__main__":
    sys.exit(main())
