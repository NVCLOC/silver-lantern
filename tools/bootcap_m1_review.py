#!/usr/bin/env python3
"""bootcap_m1_review.py -- M1 readiness checks for the bootloader video capture (bootcap.c).

Reuses the reviewed checks of tools/bootprobe_m1_review.py (M1 review of the probe that ran on
the 30D) on the new blob, and adds the checks the new behaviour needs. Shares no code with
tools/bootcap_fir.py.

A. Static access audit (bootprobe_m1_review.audit, unchanged): taint analysis of every blob
   instruction; no store with a window/flash/ROM-data base or index; no load through anything
   but the window base; no tainted branch; no CP15/PSR/SWI/coprocessor/swap; every store
   resolved to the blob's own variables or its stack; only the six [EXEC] SL externals.
   Added: exactly one window load, in rom8(), and rom8() is exactly
       lsl r0,#16; lsr r0,#16; add #0xF8000000; add #0x7F0000; ldrb r0,[r0]; bx lr
   so every flash address is in [0xF87F0000, 0xF8800000) by construction.
   Five binary mutants must each be rejected.
B. The flasher's protection-unit behaviour on the error path (bootprobe_m1_review.part_b,
   unchanged; the container and the flasher are byte-identical to the probe's apart from the
   blob).
C. Message-task stack (from build_bootcap.sh's -fstack-usage files next to the ELF): the burst
   path sl_msg -> sl_input_key -> sl_input_event -> flush -> draw chain, compared with the
   path the probe ran on the camera (sl_msg tail-calls flush; draw chain 136 B).

Usage: bootcap_m1_review.py <30d00106 decrypted> <bootcap.elf>
GPLv2. Part of Silver Lantern.
"""
import hashlib, os, re, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bootprobe_m1_review as R
from capstone import arm as A

ROM8 = [0xE1A00800, 0xE1A00820, 0xE280033E, 0xE280087F, 0xE5D00000, 0xE12FFF1E]
PROBE_DRAW_CHAIN = 136          # docs/SL_INPUT.md section 9: the [EXEC] path's SL share


def blob(base, data, syms):
    s = dict(syms)
    s["key"] = (base + len(data), 1)    # the capture has no search-key table: an empty K range
    return R.Blob(base, data, s)


def part_a(base, data, syms):
    b = blob(base, data, syms)
    viol, inv = R.audit(b)
    rom8 = syms["rom8"][0]
    print("A. blob %#x..%#x: %d code words, %d pool words; RW from %#x" % (
        b.base, b.end, len(b.code), len(b.pool), b.rw_lo))
    print("   window loads (W base): %s" % " ".join("%#x" % a for a in sorted(inv["W"])))
    print("   external targets: %s" % sorted({"%#x" % t for _, t in inv["ext"]}))
    for a, why in sorted(viol):
        print("   VIOLATION %#x: %s" % (a, why))
    assert not viol, "blob access audit failed"
    words = list(struct.unpack_from("<6I", data, rom8 - base))
    assert words == ROM8, "rom8 is not the bounded window read: %s" % " ".join("%08x" % w for w in words)
    assert sorted(inv["W"]) == [rom8 + 16], "a window load outside rom8"
    assert not inv["K"], "unexpected key-table loads"
    assert {t for _, t in inv["ext"]} == R.EXTERNAL, "externals differ from the six [EXEC] ones"
    stores = [a for a, i in b.code.items() if i.id in R.STORES]
    assert sorted(inv["store"]) == sorted(stores), "a store was not resolved"
    tgt = {}
    for a in stores:
        tgt.setdefault(inv["store"][a], []).append(a)
    names = {v: k for k, (v, t) in syms.items() if t == 1}
    print("   %d stores, every target resolved: %s" % (len(stores), ", ".join(
        "%s x%d" % (names.get(int(k, 16), k) if k.startswith("0x") else k, len(v)) for k, v in sorted(tgt.items()))))
    print("   rom8 == lsl/lsr #16, add #0xF8000000, add #0x7F0000, ldrb: reads only [0xF87F0000, 0xF8800000)")
    pace = syms["pace"][0]
    muts = {
        "store into the window": (rom8 + 16, 0xE5C00000),                 # strb r0, [r0]
        "load through ROM data": (rom8 + 20, 0xE5900000),                 # ldr r0, [r0]
        "branch to ROM data": (rom8 + 20, 0xE12FFF10),                    # bx r0
        "CP15 c6 write": (pace, 0xEE060F10),                              # mcr p15,0,r0,c6,c0,0
        "unbounded window offset": (rom8, 0xE1A00000),                    # nop instead of lsl
    }
    for name, (at, word) in muts.items():
        d2 = bytearray(data)
        struct.pack_into("<I", d2, at - base, word)
        try:
            v2, inv2 = R.audit(blob(base, bytes(d2), syms))
            if not v2:
                w2 = list(struct.unpack_from("<6I", d2, rom8 - base))
                assert w2 == ROM8 and sorted(inv2["W"]) == [rom8 + 16], "bound check"
        except AssertionError as e:
            print("   control rejected: %-24s (%#x <- %08x): %s" % (name, at, word, e))
            continue
        assert v2, "control not rejected: " + name
        print("   control rejected: %-24s (%#x <- %08x): %s" % (name, at, word, sorted(v2)[0][1]))
    return len(muts)


def part_c(elf):
    su = {}
    d = os.path.dirname(os.path.abspath(elf))
    for f in os.listdir(d):
        if f.endswith(".su"):
            for line in open(os.path.join(d, f)):
                m = re.match(r"\S+:\d+:\d+:(\w+)\s+(\d+)\s+(\w+)", line)
                if m:
                    assert m.group(3) == "static", "dynamic stack in %s" % m.group(1)
                    su[m.group(1)] = int(m.group(2))
    need = ["sl_msg", "sl_input_key", "sl_input_event", "sl_draw", "sl_text_render", "data_line",
            "sl_text_line", "sl_hex", "load", "scan", "pace", "rom8", "crc16"]
    missing = [n for n in need if n not in su]
    assert not missing, "no stack usage for %s (run build_bootcap.sh)" % missing
    draw = su["sl_draw"] + su["sl_text_render"] + max(su["data_line"] + su["sl_text_line"],
                                                       su["data_line"] + su["sl_hex"])
    pre = su["sl_msg"] + su["sl_input_key"] + su["sl_input_event"]
    read = pre + su["load"] + max(su["rom8"], su["crc16"])
    scan = pre + su["scan"] + su["rom8"]
    print("C. message-task stack (static frames): burst %d B before Canon's flush, draw chain %d B"
          " (probe on the camera: 0 + %d B); read paths: page %d B, scan %d B" % (
              pre, draw, PROBE_DRAW_CHAIN, read, scan))
    print("   SL share at Canon's text call: %d B vs %d B on the [EXEC] probe path (+%d B)" % (
        pre + draw, PROBE_DRAW_CHAIN, pre + draw - PROBE_DRAW_CHAIN))
    assert pre + draw <= 256, "burst path uses more than 256 B of SL stack"
    return pre + draw


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    dec = open(sys.argv[1], "rb").read()
    if hashlib.sha256(dec).hexdigest() != R.DEC_SHA:
        sys.exit("refusing: not the decrypted 30D 1.0.6 FIR (addresses are pinned)")
    base, data, syms = R.elf_blob(sys.argv[2])
    print("blob sha256 %s (%d B)" % (hashlib.sha256(data).hexdigest(), len(data)))
    na = part_a(base, data, syms)
    nb = R.part_b(dec)
    part_c(sys.argv[2])
    print("RESULT: PASS (A: access audit + %d controls; B: PU trace + %d controls; C: stack; offline)" % (na, nb))


if __name__ == "__main__":
    main()
