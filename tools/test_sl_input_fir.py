#!/usr/bin/env python3
"""Negative controls for sl_input_fir.verify: each mutated build must be rejected.

Mutants patch single instructions or literals of the built blob, found by their encoding, so
the test fails loudly (pattern not found) if a rebuild moves them.
Usage: test_sl_input_fir.py <30d00106.fir> <30d00106 decrypted> <sl_input.bin>
GPLv2. Part of Silver Lantern.
"""
import struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cfw_fir
from cfw_fir import LOAD, u32
from sl_input_fir import KEY_POOL, MSG7_JT, RELAY, place, verify


def image(enc, dec, blob, mutate=None):
    img, ks = cfw_fir.load(enc, dec)
    tail = bytearray(place(img, blob))
    if mutate:
        mutate(img, tail)
    return cfw_fir.finish(img, ks, bytes(tail))[1]


def swap(old, new):
    """Mutator: replace one unique, word-aligned run of words (space-separated hex) in the blob."""
    le = lambda ws: b"".join(bytes.fromhex(w)[::-1] for w in ws.split())
    o, n = le(old), le(new)

    def m(img, tail):
        hits = [i for i in range(0, len(tail) - 3, 4) if tail[i:i + len(o)] == o]
        assert len(hits) == 1, "pattern %s found %d times" % (old, len(hits))
        tail[hits[0]:hits[0] + len(n)] = n
    return m


def bound_a9(img, tail):
    """Mutator: Canon's dispatcher ends the key class at 0xA9 instead of 0xBF (0x8B9ACC), so
    0xAA (the Quick Control Dial) goes to another callback: SET works, the rear dial does not."""
    assert u32(img, 0x8B9ACC - LOAD) == 0xE35000BF, "dispatcher bound moved"
    struct.pack_into("<I", img, 0x8B9ACC - LOAD, 0xE35000A9)


def rejects(name, img, dec):
    try:
        verify(img, dec)
    except AssertionError as e:
        print("ok   %-36s rejected: %s" % (name, str(e)[:70]))
        return
    sys.exit("FAIL %s: verify accepted a bad build" % name)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    enc, dec, blob = (open(p, "rb").read() for p in sys.argv[1:4])
    verify(image(enc, dec, blob), dec)
    print("ok   %-36s accepted" % "unmodified build")
    rejects("dial not routed to the key callback", image(enc, dec, blob, bound_a9), dec)
    rejects("case-7 hook not patched", image(enc, dec, blob,
            lambda img, t: struct.pack_into("<I", img, MSG7_JT - LOAD, RELAY)), dec)
    rejects("redraw in the ISR (key callback -> blob)", image(enc, dec, blob,
            lambda img, t: struct.pack_into("<I", img, KEY_POOL - LOAD, u32(blob, 4))), dec)
    rejects("Canon's case 7 skipped", image(enc, dec, blob, swap("00806420", "00806544")), dec)
    rejects("message read from wrong frame slot", image(enc, dec, blob, swap("e51b0010", "e51b0014")), dec)
    rejects("no invalidate (show skipped)", image(enc, dec, blob, swap("e59f3014 e12fff33", "e59f3014 e1a00000")), dec)
    rejects("no redraw (flush skipped)", image(enc, dec, blob, swap("e12fff13", "e12fff1e")), dec)
    rejects("dial direction swapped", image(enc, dec, blob, swap("e1a002a0", "e1b003a4")), dec)
    rejects("SET code 0xA7 instead of 0xA6", image(enc, dec, blob, swap("e35000a6", "e35000a7")), dec)
    rejects("dial count 255-param", image(enc, dec, blob, swap("12655c01", "126550ff")), dec)
    rejects("MENU guessed as 0xA0", image(enc, dec, blob, swap("e3700001", "e35000a0")), dec)
    rejects("variables moved into Canon RAM", image(enc, dec, blob, swap("0000ffff 00904f08", "0000ffff 00002c00")), dec)
    rejects("stack scan for 0xEF, not the 0xEE fill", image(enc, dec, blob, swap("e35100ee", "e35100ef")), dec)
    rejects("stack: TCB/base check removed", image(enc, dec, blob, swap("e1530002 1a000011", "e1530002 e1a00000")), dec)
    rejects("stack: name/size check removed", image(enc, dec, blob, swap("e1540001 138ee001", "e1540001 e1a00000")), dec)
    rejects("stack: name bound 16 B, not 12", image(enc, dec, blob, swap("e281100c", "e2811010")), dec)
    # The 605f32a bug: limit taken as base - 0x1000, no room for the name -> F---- on hardware.
    rejects("stack: limit = base - 0x1000 (605f32a)", image(enc, dec, blob, swap("e281100c", "e2811000")), dec)
    print("all negative controls rejected")
