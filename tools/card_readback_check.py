#!/usr/bin/env python3
"""card_readback_check.py -- accept or reject a raw read-back of a 64 MiB payload card
(R1, R2, C, Q3, Q4; docs/QUALIFICATION_SINGLE_CARD_30D.md). Q1 uses
`autoload_card.py check-dflags0-card` instead.

A read of the first 67,108,864 B is OK if its SHA-256 equals the image's, or if LBA 0-2048
(MBR, gap, VBR with the markers) are byte-identical to the image *and* `autoload_card.verify`
passes against the payload (both FATs, the AUTOEXEC.BIN entry, its chain and bytes, the entry
branches). The second form admits what Windows adds when it mounts the card (System Volume
Information) and nothing the bootloader reads. Anything else is STOP: rewrite and read again.

  python -I tools/card_readback_check.py <readback.img> <card.img> <payload.bin>
  python -I tools/card_readback_check.py --self-test <qual_package out dir>

Reads files only; it never opens a device. GPLv2. Part of Silver Lantern.
"""
import hashlib
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import autoload_card as ac  # noqa: E402

BOOT = (ac.PART_START + 1) * ac.SECTOR
CARDS = {"R1_repair_ramexec": "repair_ramexec/repair_ramexec.bin",
         "R2_disarm_marker": "disarm_marker/disarm_marker.bin",
         "C_clear_bootflag": "clear_bootflag/clear_bootflag.bin",
         "Q3_passthrough": "passthrough/passthrough.bin",
         "Q4_autoload": "autoload/sl_autoload.bin"}


def classify(rb: bytes, img: bytes, payload: bytes) -> str:
    # Verify first: a read-back equal to the reference is still wrong when the
    # reference no longer carries the payload it is supposed to.
    bad = ac._fail(ac.verify_image(rb, payload))
    if bad:
        return "VERIFY_FAILED: " + ", ".join(c[0] for c in bad)
    if hashlib.sha256(rb).digest() == hashlib.sha256(img).digest():
        return "IDENTICAL"
    if rb[:BOOT] != img[:BOOT]:
        return "BOOT_REGION_DIFFERS"
    return "FS_ONLY"


def _flip(b, off, mask=0x01):
    b = bytearray(b)
    b[off] ^= mask
    return bytes(b)


def self_test(pkg: str) -> bool:
    ok = True
    for name, pl in CARDS.items():
        img = open(os.path.join(pkg, "cards", name + ".img"), "rb").read()
        payload = open(os.path.join(pkg, "build", pl), "rb").read()
        regs = dict((r[0], r[1]) for r in ac._dflags0_regions(img))
        fat1, root, data = (regs[k] * ac.SECTOR for k in ("fat1", "root", "data"))
        svi = ac._with_root_dir(img, b"SYSTEM~1   ", 0x16, lfn=True)
        pos = {"exact": (img, "IDENTICAL"), "windows-svi": (svi, "FS_ONLY")}
        vbr = ac.PART_START * ac.SECTOR
        ctl = {"marker-byte": _flip(svi, vbr + ac.MARKER2_OFF),
               "bpb-byte": _flip(svi, vbr + 0x0D),
               "mbr-entry": _flip(svi, 446 + 8),
               "gap-sector": _flip(svi, ac.SECTOR),
               "payload-byte": _flip(svi, data + 0x44),
               "dirent-renamed": _flip(svi, root),
               "fat-dirty-bit": _flip(svi, fat1 + 3, 0x80),
               "fat-chain": _flip(svi, fat1 + 4),
               "truncated": svi[:-ac.SECTOR],
               "whole-card-read": svi + bytes(1 << 20)}
        p_ok = all(classify(b, img, payload) == want for b, want in pos.values())
        missed = [k for k, b in ctl.items() if classify(b, img, payload) in ("IDENTICAL", "FS_ONLY")]
        ok &= p_ok and not missed
        print("%-18s positives %s, controls rejected %d/%d%s" % (
            name, "2/2" if p_ok else "FAIL", len(ctl) - len(missed), len(ctl),
            " ACCEPTED %s" % missed if missed else ""))
    print("card_readback_check self-test: %s" % ("PASS" if ok else "FAIL"))
    return ok


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--self-test":
        return 0 if self_test(sys.argv[2]) else 1
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    rb, img, payload = (open(p, "rb").read() for p in sys.argv[1:])
    cls = classify(rb, img, payload)
    print("read-back %d B sha256 %s" % (len(rb), hashlib.sha256(rb).hexdigest()))
    print("class %s" % cls)
    ok = cls in ("IDENTICAL", "FS_ONLY")
    print("card_readback_check: %s" % ("OK" if ok else "STOP"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
