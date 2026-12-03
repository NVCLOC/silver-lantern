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
  python3 tools/autoload_card.py check-dflags0-card --readback card_read.img \
      --stage before|after-blank|after-stock
  python3 tools/autoload_card.py self-test-readback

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
SECTORS_PER_CLUSTER = 32     # 16 KiB clusters (D-FLAGS-0 legacy; build_image auto-selects strict FAT16)
MIN_FAT16_CLUSTERS = 4085    # Microsoft FAT spec: < 4085 is FAT12, 4085..65524 is FAT16 (R-82)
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


def _fat16_geometry(part_sectors: int, spc: int = SECTORS_PER_CLUSTER):
    fat_sectors = 1
    for _ in range(32):
        data = part_sectors - RESERVED - FATS * fat_sectors - ROOT_SECTORS
        if data <= 0:
            raise CardError("card too small")
        clusters = data // spc
        need = ((clusters + 2) * 2 + SECTOR - 1) // SECTOR
        if need == fat_sectors:
            return fat_sectors, clusters
        fat_sectors = need
    raise CardError("FAT16 geometry did not converge")


def _choose_fat16_geometry(part_sectors: int):
    """Choose the largest power-of-2 cluster size (<= 32) that stays strictly FAT16 (4085..65524)."""
    for spc in (32, 16, 8, 4, 2, 1):
        fat_sectors, clusters = _fat16_geometry(part_sectors, spc)
        if MIN_FAT16_CLUSTERS <= clusters < 0xFFF5:
            return spc, fat_sectors, clusters
    raise CardError("no strict FAT16 geometry for %d sectors" % part_sectors)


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
    spc, fat_sectors, clusters = _choose_fat16_geometry(part_sectors)
    if clusters < MIN_FAT16_CLUSTERS or clusters >= 0xFFF5:
        raise CardError("cluster count %d is not FAT16" % clusters)
    cluster_bytes = spc * SECTOR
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
    vbr[0x0D] = spc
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
    data_sectors = part_sectors - RESERVED - FATS * fat_sectors - ROOT_SECTORS
    clusters = data_sectors // spc if data_sectors > 0 else 0
    chk("vbr-fat16-clusters", MIN_FAT16_CLUSTERS <= clusters < 0xFFF5, "%d clusters" % clusters)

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
    # R-82 negative control: double sectors/cluster so cluster count drops below 4085 (FAT12).
    bad_spc = min(128, img[vbr + 0x0D] * 2)
    while bad_spc < 128 and ((len(img) // SECTOR - PART_START - RESERVED - FATS * _u16(bytes(img[vbr:vbr + SECTOR]), 0x16) - ROOT_SECTORS) // bad_spc) >= MIN_FAT16_CLUSTERS:
        bad_spc *= 2
    mut("vbr-fat12-cluster-count", vbr + 0x0D, bytes([bad_spc]))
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


# ---------------------------------------------------------------------------------------
# Q1 card read-back: compare what the physical card holds with the reference image.
#
# A read-back may cover the whole card; only the reference image's length is compared.
# The boot region (MBR, the gap before the partition, the VBR with its BPB and markers) is
# what Canon's stage 1/2 read and what the bootloader's marker writer would change: it must
# match the reference in every stage. The file system (FATs, root, data) is judged by the
# root entries it gains. The host may add `SYSTEM~1` (Windows' "System Volume Information"
# on a mounted removable volume) at any stage; after a stock boot with the card inserted,
# Canon's main firmware may add `DCIM` and `MISC`. This bootloader holds none of these
# names. AUTOEXEC.BIN, a .FIR or any other entry is a stop (a refusal before the run).
READBACK_STAGES = ("before", "after-blank", "after-stock")
HOST_ENTRIES = {"SYSTEM~1"}
CANON_ENTRIES = {"DCIM", "MISC"}


def _dflags0_regions(ref: bytes):
    vbr_lba = PART_START
    fat_sectors = _u16(ref, vbr_lba * SECTOR + 0x16)
    fat1 = vbr_lba + RESERVED
    root = fat1 + FATS * fat_sectors
    data = root + ROOT_SECTORS
    return [("mbr", 0, 1), ("gap", 1, vbr_lba), ("vbr", vbr_lba, vbr_lba + 1),
            ("fat1", fat1, fat1 + fat_sectors), ("fat2", fat1 + fat_sectors, root),
            ("root", root, data), ("data", data, len(ref) // SECTOR)]


BOOT_REGIONS = ("mbr", "gap", "vbr")


def _root_names(img, root_lba):
    names = []
    for e in range(ROOT_ENTRIES):
        o = root_lba * SECTOR + 32 * e
        ent = bytes(img[o:o + 32])
        if ent[0] == 0x00:
            break
        if ent[0] == 0xE5 or ent[11] == 0x0F:          # deleted, long-name fragment
            continue
        base, ext = ent[0:8].rstrip(b" "), ent[8:11].rstrip(b" ")
        names.append((base + (b"." + ext if ext else b"")).decode("latin-1"))
    return names


def classify_dflags0_readback(readback: bytes, ref: bytes):
    """-> (class, details). class: SHORT, IDENTICAL, FS_ONLY or BOOT_REGION_CHANGED."""
    n = len(ref)
    if len(readback) < n:
        return "SHORT", {"readback_bytes": len(readback), "needed": n}
    prefix = memoryview(readback)[:n]
    regions = _dflags0_regions(ref)
    boot_end = dict((r[0], r[2]) for r in regions)["vbr"] * SECTOR
    details = {"prefix_sha256": hashlib.sha256(prefix).hexdigest(),
               "reference_sha256": hashlib.sha256(ref).hexdigest(),
               "boot_region_sha256": hashlib.sha256(prefix[:boot_end]).hexdigest(),
               "reference_boot_region_sha256": hashlib.sha256(ref[:boot_end]).hexdigest(),
               "tail_bytes_ignored": len(readback) - n}
    if details["prefix_sha256"] == details["reference_sha256"]:
        details["root_entries"] = []
        return "IDENTICAL", details
    changed = {}
    step = 1 << 20
    for off in range(0, n, step):
        if prefix[off:off + step] == ref[off:off + step]:
            continue
        for s in range(off // SECTOR, min(n, off + step) // SECTOR):
            a = s * SECTOR
            if prefix[a:a + SECTOR] != ref[a:a + SECTOR]:
                for name, lo, hi in regions:
                    if lo <= s < hi:
                        changed.setdefault(name, []).append(s)
                        break
    details["changed_sectors"] = {k: len(v) for k, v in changed.items()}
    details["first_changed_lba"] = {k: v[0] for k, v in changed.items()}
    details["root_entries"] = _root_names(prefix, dict((r[0], r[1]) for r in regions)["root"])
    if any(k in changed for k in BOOT_REGIONS):
        return "BOOT_REGION_CHANGED", details
    return "FS_ONLY", details


def readback_verdict(cls: str, stage: str, root_entries=()) -> str:
    """OK, or the operator action the class requires at this stage."""
    if stage not in READBACK_STAGES:
        raise CardError("unknown stage %r" % stage)
    refuse = "NOT_READY" if stage == "before" else "STOP"
    if cls == "IDENTICAL":
        return "OK"
    if cls != "FS_ONLY":
        return refuse
    allowed = HOST_ENTRIES | (CANON_ENTRIES if stage == "after-stock" else set())
    return "OK" if set(root_entries) <= allowed else refuse


def run_check_readback(readback: bytes, stage: str, ref: bytes = None, total_size: int = None):
    ref = ref if ref is not None else build_dflags0_image()
    cls, det = classify_dflags0_readback(readback, ref)
    if total_size is not None and "tail_bytes_ignored" in det:
        det["tail_bytes_ignored"] = total_size - len(ref)
    verdict = readback_verdict(cls, stage, det.get("root_entries", ()))
    for k in sorted(det):
        print("%-30s %s" % (k, det[k]))
    print("%-30s %s" % ("class", cls))
    print("check-dflags0-card %s: %s" % (stage, verdict))
    return verdict == "OK"


def _with_root_dir(ref: bytes, name83: bytes, attr: int, lfn: bool = False, base=None) -> bytes:
    """Add a directory (one cluster, '.' and '..') to the root, both FAT copies updated, as a
    host or the camera would. Used only by the self-test."""
    b = bytearray(base if base is not None else ref)
    regs = dict((r[0], (r[1], r[2])) for r in _dflags0_regions(ref))
    root = regs["root"][0] * SECTOR
    slot = next(i for i in range(ROOT_ENTRIES) if b[root + 32 * i] == 0)
    fat = regs["fat1"][0] * SECTOR
    cl = next(c for c in range(2, 4096) if struct.unpack_from("<H", b, fat + 2 * c)[0] == 0)
    e = bytearray(_dirent(cl, 0))
    e[0:11] = name83
    e[11] = attr
    if lfn:
        frag = bytearray(32)
        frag[0], frag[11] = 0x41, 0x0F
        b[root + 32 * slot:root + 32 * slot + 32] = frag
        slot += 1
    b[root + 32 * slot:root + 32 * slot + 32] = e
    for f in ("fat1", "fat2"):
        struct.pack_into("<H", b, regs[f][0] * SECTOR + 2 * cl, 0xFFFF)
    dot, dotdot = bytearray(e), bytearray(e)
    dot[0:11], dotdot[0:11] = b".          ", b"..         "
    struct.pack_into("<H", dotdot, 26, 0)
    a = (regs["data"][0] + (cl - 2) * SECTORS_PER_CLUSTER) * SECTOR
    b[a:a + 64] = bytes(dot) + bytes(dotdot)
    return bytes(b)


def self_test_readback(size_mb=64):
    ref = build_dflags0_image(size_mb)
    vbr = PART_START * SECTOR
    svi = _with_root_dir(ref, b"SYSTEM~1   ", 0x16, lfn=True)
    dcim = _with_root_dir(ref, b"DCIM       ", 0x10)
    dcim_svi = _with_root_dir(ref, b"DCIM       ", 0x10, base=svi)
    autoexec = bytearray(ref)
    root = (PART_START + RESERVED + FATS * _u16(ref, vbr + 0x16)) * SECTOR
    autoexec[root:root + 32] = _dirent(2, 64)
    fir = bytearray(autoexec)
    fir[root:root + 11] = b"30D00107FIR"

    def patched(off, data, base=ref):
        b = bytearray(base)
        b[off:off + len(data)] = data
        return bytes(b)

    positives = [
        ("exact-image/before", ref, "before", "IDENTICAL"),
        ("whole-card-readback/before", ref + b"\x5a" * (1 << 20), "before", "IDENTICAL"),
        ("host-svi/before", svi, "before", "FS_ONLY"),
        ("exact-image/after-blank", ref, "after-blank", "IDENTICAL"),
        ("host-svi/after-blank", svi, "after-blank", "FS_ONLY"),
        ("canon-dcim/after-stock", dcim, "after-stock", "FS_ONLY"),
        ("canon-dcim+host-svi/after-stock", dcim_svi, "after-stock", "FS_ONLY"),
    ]
    controls = [
        ("canon-dcim/before", dcim, "before"),
        ("canon-dcim/after-blank", dcim_svi, "after-blank"),
        ("autoexec/before", bytes(autoexec), "before"),
        ("fir/after-stock", bytes(fir), "after-stock"),
        ("vbr-marker/after-stock", patched(vbr + MARKER1_OFF, b"X", dcim), "after-stock"),
        ("vbr-bpb/after-blank", patched(vbr + 0x0D, b"\x40"), "after-blank"),
        ("mbr-entry/after-stock", patched(454, b"\x00\x10", dcim), "after-stock"),
        ("gap-sector/before", patched(SECTOR * 1, b"\x01", svi), "before"),
        ("truncated/after-blank", ref[:-SECTOR], "after-blank"),
        ("truncated/before", ref[:-SECTOR], "before"),
    ]
    ok = True
    for name, img, stage, want in positives:
        cls, det = classify_dflags0_readback(img, ref)
        good = cls == want and readback_verdict(cls, stage, det["root_entries"]) == "OK"
        print("pos %-34s %-20s %s" % (name, cls, "ok" if good else "FAIL"))
        ok = ok and good
    rejected = 0
    for name, img, stage in controls:
        cls, det = classify_dflags0_readback(img, ref)
        v = readback_verdict(cls, stage, det.get("root_entries", ()))
        rej = v != "OK"
        print("ctl %-34s %-20s %s" % (name, cls, "rejected (%s)" % v if rej else "ACCEPTED"))
        rejected += rej
        ok = ok and rej
    print("self-test-readback: %s (%d positives, %d/%d controls rejected)" %
          ("PASS" if ok else "FAIL", len(positives), rejected, len(controls)))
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
    cr = sub.add_parser("check-dflags0-card")
    cr.add_argument("--readback", required=True)
    cr.add_argument("--stage", required=True, choices=READBACK_STAGES)
    sub.add_parser("self-test-readback")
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
    if args.cmd == "check-dflags0-card":
        with open(args.readback, "rb") as f:
            readback = f.read(64 * 1024 * 1024)
        return 0 if run_check_readback(readback, args.stage,
                                       total_size=os.path.getsize(args.readback)) else 1
    if args.cmd == "self-test-readback":
        return 0 if self_test_readback() else 1
    return 0 if self_test_dflags0(args.size_mb) else 1


if __name__ == "__main__":
    sys.exit(main())
