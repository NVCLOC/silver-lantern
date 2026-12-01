#!/usr/bin/env python3
"""Negative controls for sl_text_fir.verify: each mutated build must be rejected.

Usage: test_sl_text_fir.py <30d00106.fir> <30d00106 decrypted> <sl_text.bin>
GPLv2. Part of Silver Lantern.
"""
import struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cfw_fir
from cfw_fir import LOAD, u32
from sl_text_fir import SL_BASE, CB_POOL, place, verify


def image(enc, dec, blob, mutate=None):
    img, ks = cfw_fir.load(enc, dec)
    tail = bytearray(place(img, blob))
    if mutate:
        mutate(img, tail)
    return cfw_fir.finish(img, ks, bytes(tail))[1]


def pool_word(tail, old, new):
    """Swap a literal word in the blob (tail = padding + blob, starting after the data index)."""
    hits = [o for o in range(0, len(tail) - 3) if u32(tail, o) == old]
    assert len(hits) == 1, hex(old)
    struct.pack_into("<I", tail, hits[0], new)


def redirect_vars(tail, size, to):
    """Point every literal that addresses the blob's 16 bytes of variables (end of the blob)
    at Canon RAM instead."""
    lo = SL_BASE + size - 16
    hits = [o for o in range(0, len(tail) - 3, 4) if lo <= u32(tail, o) < lo + 16]
    assert hits
    for o in hits:
        struct.pack_into("<I", tail, o, to + u32(tail, o) - lo)


def rejects(name, img, dec):
    try:
        verify(img, dec)
    except AssertionError as e:
        print("ok   %-34s rejected: %s" % (name, str(e)[:70]))
        return
    sys.exit("FAIL %s: verify accepted a bad build" % name)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    enc, dec, blob = (open(p, "rb").read() for p in sys.argv[1:4])
    verify(image(enc, dec, blob), dec)
    print("ok   %-34s accepted" % "unmodified build")
    base = cfw_fir.build(enc, dec)[1]                      # the hardware-verified baseline
    rejects("baseline (static dialog strings)", base, dec)
    rejects("callback not patched", image(enc, dec, blob,
            lambda img, t: struct.pack_into("<I", img, CB_POOL - LOAD, 0x8019F0)), dec)
    rejects("blob at wrong address", image(enc, dec, blob,
            lambda img, t: t.__setitem__(slice(0, 0), bytes(16))), dec)
    rejects("calls an unlisted Canon routine", image(enc, dec, blob,
            lambda img, t: pool_word(t, 0x88BD24, 0x88BD28)), dec)
    rejects("writes a Canon global", image(enc, dec, blob,
            lambda img, t: redirect_vars(t, len(blob), 0x2C00)), dec)
    rejects("wrong text position", image(enc, dec, blob,
            lambda img, t: pool_word(t, 0xE3A0E032, 0xE3A0E033)), dec)
    # Skeptic F4 mutant: sl_text_render's epilogue drops sp correctly but skips restoring r4-r7
    # (add sp,#0x1C; pop {r4-r7,pc}  ->  add sp,#0x2C; ldr pc,[sp],#4).
    rejects("does not restore r4-r7", image(enc, dec, blob, lambda img, t: t.__setitem__(
            slice(None), t.replace(bytes.fromhex("1cd08de2f080bde8"), bytes.fromhex("2cd08de204f09de4")))), dec)
    print("all negative controls rejected")
