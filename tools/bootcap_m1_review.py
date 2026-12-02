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
   The capture also reads Canon's message queue (R-61): 0x1BDC is admitted as a Canon
   variable, loads through it are Canon-owned, and a store into the queue object is a
   sixth binary mutant that must be rejected.
C. Message-task stack (from build_bootcap.sh's -fstack-usage files next to the ELF): the burst
   path sl_msg -> sl_input_key -> sl_input_event -> flush -> draw chain, compared with the
   path the probe ran on the camera (sl_msg tail-calls flush; draw chain 136 B).
D. The message task's queue (R-61), Canon's code running on the booted flasher kernel (the boot
   of sl_input_fir.canon_msg_task: usrInit to usrRoot, memInit, task-module init):
   D1 static: the error path makes the queue with CreateMessageQueue 0x8C01A8 (name 0x801284,
      0x28 entries) and stores it at 0x1BDC (both copies, 0x801348.. and 0x8014F4..); Canon's
      count accessor 0x8C0DB4 checks type word 4 and returns word +0x18;
   D2 Canon's CreateMessageQueue/PostMessageQueue/accessor: type 4, capacity 0x28, count ==
      accessor == +0x18 after each post; the 41st post fails with 0xD (queue full);
   D3 the blob's pending() on Canon's real object returns the accessor's count, reads only
      *0x1BDC and words 0 and 6 of the object, and returns 1 (stop) for a null, unaligned,
      below-0x1000 or beyond-sysMemTop pointer and for an object whose type is not 4;
   D4 Canon's TERMINATE poster 0x805C14 (MPU command 0x5C, SIO3 interrupt side; its 12-byte
      malloc 0x8C2C84 stubbed, as sl_input_fir.mpu_post does): with room it posts {5, 0, 0};
      with a full queue its post fails and it calls Canon's assert 0x8D286C (line 0x73A).
      So keys that pile up while the message task is busy can turn the power switch into an
      assert. This is why a burst must not hold the task while messages wait.

Usage: bootcap_m1_review.py <30d00106 decrypted> <bootcap.elf>
GPLv2. Part of Silver Lantern.
"""
import hashlib, os, re, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bootprobe_m1_review as R
from capstone import arm as A

ROM8 = [0xE1A00800, 0xE1A00820, 0xE280033E, 0xE280087F, 0xE5D00000, 0xE12FFF1E]
PROBE_DRAW_CHAIN = 136          # docs/SL_INPUT.md section 9: the [EXEC] path's SL share
MSGQ_VAR, QCAP, QNAME = 0x1BDC, 0x28, 0x801284
CREATE_MQ, POST_MQ, COUNT_MQ = 0x8C01A8, 0x8C0C4C, 0x8C0DB4
TERM_POST, ASSERT, ALLOC = 0x805C14, 0x8D286C, 0x8C2C84
RAM_TOP, STOP = 0x200000, 0xF0000


def blob(base, data, syms):
    s = dict(syms)
    s["key"] = (base + len(data), 1)    # the capture has no search-key table: an empty K range
    return R.Blob(base, data, s)


def part_a(base, data, syms):
    R.CANON_VARS = R.CANON_VARS | {MSGQ_VAR}       # the capture reads the message queue (R-61)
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
    pace, pend = syms["pace"][0], syms["pending"][0]
    cnt = [pend + 4 * k for k in range(16)
           if struct.unpack_from("<I", data, pend - base + 4 * k)[0] & 0xFFF00FFF == 0xE5900018]
    assert len(cnt) == 1, "pending() does not load word +0x18 exactly once"
    w = struct.unpack_from("<I", data, cnt[0] - base)[0]
    muts = {
        "store into the window": (rom8 + 16, 0xE5C00000),                 # strb r0, [r0]
        "load through ROM data": (rom8 + 20, 0xE5900000),                 # ldr r0, [r0]
        "branch to ROM data": (rom8 + 20, 0xE12FFF10),                    # bx r0
        "CP15 c6 write": (pace, 0xEE060F10),                              # mcr p15,0,r0,c6,c0,0
        "unbounded window offset": (rom8, 0xE1A00000),                    # nop instead of lsl
        "store into Canon's queue": (cnt[0], w & ~(1 << 20)),             # str rX, [rY, #0x18]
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
            "sl_text_line", "sl_hex", "load", "scan", "pace", "pending", "rom8", "crc16"]
    missing = [n for n in need if n not in su]
    assert not missing, "no stack usage for %s (run build_bootcap.sh)" % missing
    draw = su["sl_draw"] + su["sl_text_render"] + max(su["data_line"] + su["sl_text_line"],
                                                       su["data_line"] + su["sl_hex"])
    pre = su["sl_msg"] + su["sl_input_key"] + su["sl_input_event"]
    read = pre + su["load"] + max(su["rom8"], su["crc16"])
    scan = pre + su["scan"] + su["rom8"]
    queue = pre + su["pending"]
    print("C. message-task stack (static frames): burst %d B before Canon's flush, draw chain %d B"
          " (probe on the camera: 0 + %d B); read paths: page %d B, scan %d B, queue %d B" % (
              pre, draw, PROBE_DRAW_CHAIN, read, scan, queue))
    print("   SL share at Canon's text call: %d B vs %d B on the [EXEC] probe path (+%d B)" % (
        pre + draw, PROBE_DRAW_CHAIN, pre + draw - PROBE_DRAW_CHAIN))
    assert pre + draw <= 256, "burst path uses more than 256 B of SL stack"
    return pre + draw


def booted(dec):
    """Canon's flasher kernel booted as sl_input_fir.canon_msg_task boots it; returns (mu, call)
    with call(fn, *args) -> r0 for up to four register arguments."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn import arm_const as U
    mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    mu.ctl_set_cpu_model(U.UC_CPU_ARM_946)
    mu.mem_map(0, RAM_TOP)
    mu.mem_map(R.LOAD, (len(dec) + 0xFFFF) & ~0xFFFF)
    mu.mem_write(R.LOAD, bytes(dec))
    mu.mem_map(0xC0000000, 0x1000000)
    regs = [getattr(U, "UC_ARM_REG_R%d" % i) for i in range(4)]

    def dma(uc, addr, size, _):                     # the .data copy 0x8000FC(src, dst, words)
        s, t, n = (uc.reg_read(r) for r in regs[:3])
        uc.mem_write(t, bytes(uc.mem_read(s, 4 * n)))
        uc.reg_write(U.UC_ARM_REG_PC, uc.reg_read(U.UC_ARM_REG_LR))
    mu.hook_add(UC_HOOK_CODE, dma, begin=0x8000FC, end=0x8000FC)
    mu.reg_write(U.UC_ARM_REG_SP, 0x1900)
    mu.reg_write(regs[0], 2)
    mu.emu_start(0x8000BC, 0x80108C, count=5_000_000)
    assert mu.reg_read(U.UC_ARM_REG_PC) == 0x80108C, "flasher boot did not reach usrRoot"

    def call(fn, *args):
        for r, v in zip(regs, args):
            mu.reg_write(r, v)
        mu.reg_write(U.UC_ARM_REG_LR, STOP)
        mu.emu_start(fn, STOP, count=5_000_000)
        assert mu.reg_read(U.UC_ARM_REG_PC) == STOP, "0x%X did not return" % fn
        return mu.reg_read(regs[0])
    call(0x8ED0F8, mu.reg_read(regs[0]), mu.reg_read(regs[1]))
    call(0x8C1A50)
    return mu, call


def part_d(dec, base, data, syms):
    from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ
    u32 = lambda a: struct.unpack_from("<I", dec, a - R.LOAD)[0]
    bl = lambda at, t: 0xEB000000 | ((t - at - 8) >> 2) & 0xFFFFFF
    # D1: the queue the error path makes, and Canon's own count accessor.
    for at in (0x801348, 0x8014F4):
        lit = lambda a: u32(a + 8 + (u32(a) & 0xFFF))
        assert lit(at) == QNAME and u32(at + 4) == 0xE3A01028 and u32(at + 8) == bl(at + 8, CREATE_MQ) \
            and lit(at + 0x10) == MSGQ_VAR and u32(at + 0x14) == 0xE5823000, \
            "0x%X: not CreateMessageQueue(0x801284, 0x28) -> *0x1BDC" % at
    assert [u32(COUNT_MQ + 0x20 + 4 * k) for k in range(3)] == [0xE5943000, 0xE3530004, 0x0A000002] \
        and u32(COUNT_MQ + 0x38) == 0xE5943018 and u32(COUNT_MQ + 0x3C) == 0xE5853000, \
        "0x8C0DB4 is not 'type 4 -> *out = word +0x18'"
    print("D. D1 error path: CreateMessageQueue(0x801284, 0x28) -> *0x1BDC (0x801350, 0x8014FC);"
          " accessor 0x8C0DB4: type 4, count = word +0x18")
    # D2: Canon's own queue functions.
    mu, call = booted(dec)
    w = lambda a: struct.unpack("<I", mu.mem_read(a, 4))[0]
    q = call(CREATE_MQ, QNAME, QCAP)
    assert R.LOAD > q >= 0x1000 and q % 4 == 0 and q + 0x20 <= RAM_TOP, "queue at 0x%X" % q
    assert w(q) == 4 and w(q + 4) == QNAME and w(q + 0x1C) == QCAP and w(q + 0x18) == 0, "layout"
    out, msgs = 0x7F000, 0x70000
    def count():
        assert call(COUNT_MQ, q, out) == 0, "accessor refused the queue"
        assert w(out) == w(q + 0x18), "accessor and word +0x18 differ"
        return w(out)
    assert count() == 0
    mu.mem_write(MSGQ_VAR, struct.pack("<I", q))
    # D3 runs the blob in the same machine, against this object.
    mu.mem_write(base, data)
    pend, reads = syms["pending"][0], []
    h = mu.hook_add(UC_HOOK_MEM_READ, lambda uc, acc, a, size, v, _: reads.append(a), begin=0, end=0xFFFFFFFF)
    def pending():
        del reads[:]
        r = call(pend)
        return r, sorted({a for a in reads if not base <= a < base + len(data)})   # not its pool
    for k in range(QCAP):
        assert pending() == (k, [MSGQ_VAR, q, q + 0x18]), "pending() %r with %d posted" % (pending(), k)
        mu.mem_write(msgs + 12 * k, struct.pack("<III", 7, 0xA6, k))
        assert call(POST_MQ, q, msgs + 12 * k) == 0 and count() == k + 1, "post %d" % k
    assert call(POST_MQ, q, msgs) == 0xD and count() == QCAP, "a post to a full queue did not fail"
    assert pending()[0] == QCAP
    ld = [pend + 4 * k for k in range(16)
          if struct.unpack("<I", mu.mem_read(pend + 4 * k, 4))[0] & 0xFFF00FFF == 0xE5900018]
    assert len(ld) == 1
    good = bytes(mu.mem_read(ld[0], 4))
    mu.mem_write(ld[0], struct.pack("<I", struct.unpack("<I", good)[0] + 4))     # +0x18 -> +0x1C
    mu.ctl_remove_cache(pend, pend + 0x40)                    # drop the translated old code
    q1 = call(CREATE_MQ, QNAME, QCAP)                                             # a fresh queue
    mu.mem_write(MSGQ_VAR, struct.pack("<I", q1))
    assert call(POST_MQ, q1, msgs) == 0 and pending()[0] == QCAP != 1, \
        "control: a blob reading +0x1C agreed with Canon's count"
    mu.mem_write(ld[0], good)
    mu.ctl_remove_cache(pend, pend + 0x40)
    assert pending()[0] == 1
    mu.mem_write(MSGQ_VAR, struct.pack("<I", q))
    print("   D2 Canon's CreateMessageQueue/PostMessageQueue at 0x%X: type 4, capacity 0x28, count"
          " +1 per post (accessor == word +0x18); post 41 -> 0xD (full)" % q)
    print("   D3 blob pending() == Canon's count for 0..0x28 posted; reads only *0x1BDC, +0, +0x18;"
          " control: the load moved to +0x1C disagrees")
    for name, p in (("null", 0), ("unaligned", q + 2), ("below 0x1000", 0xFFC),
                    ("beyond sysMemTop", RAM_TOP - 0x20), ("the window", 0xF87F0000)):
        mu.mem_write(MSGQ_VAR, struct.pack("<I", p))
        assert pending() == (1, [MSGQ_VAR]), "pending() with %s queue pointer: %r" % (name, pending())
    mu.mem_write(MSGQ_VAR, struct.pack("<I", q))
    mu.mem_write(q, struct.pack("<I", 5))
    assert pending() == (1, [MSGQ_VAR, q]), "pending() on a type-5 object"
    mu.mem_write(q, struct.pack("<I", 4))
    mu.hook_del(h)
    print("   D3 unusable queue (null, unaligned, below 0x1000, beyond sysMemTop, window, type 5):"
          " pending() == 1 without reading the object (or only its type word)")
    # D4: Canon's TERMINATE poster, with room and with a full queue.
    asserts = []
    def stub(uc, addr, size, _):                    # record the assert's line, then return
        from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_R2
        asserts.append(uc.reg_read(UC_ARM_REG_R2))
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
    mu.hook_add(UC_HOOK_CODE, stub, begin=ASSERT, end=ASSERT)
    heap = [0x7E000]
    def alloc(uc, addr, size, _):                   # Canon's malloc 0x8C2C84 needs a later init
        from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_R0
        uc.reg_write(UC_ARM_REG_R0, heap[0])        # as sl_input_fir.mpu_post stubs it
        heap[0] += 0x10
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
    mu.hook_add(UC_HOOK_CODE, alloc, begin=ALLOC, end=ALLOC)
    q2 = call(CREATE_MQ, QNAME, QCAP)
    mu.mem_write(MSGQ_VAR, struct.pack("<I", q2))
    call(TERM_POST)
    buf, wr = w(q2 + 0x20), w(q2 + 0x24)
    m = w(buf + 4 * (wr - 1))
    assert not asserts and w(q2 + 0x18) == 1 and mu.mem_read(m, 12) == struct.pack("<III", 5, 0, 0), \
        "TERMINATE with room: %r" % asserts
    for k in range(QCAP - 1):
        assert call(POST_MQ, q2, msgs + 12 * k) == 0
    call(TERM_POST)
    assert asserts == [0x73A] and w(q2 + 0x18) == QCAP, "TERMINATE into a full queue: %r" % asserts
    print("   D4 TERMINATE poster 0x805C14: with room posts {5,0,0}; into a full queue (0x28"
          " waiting) its post fails and it calls assert 0x8D286C (line 0x73A, the post check)")
    return 6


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
    nd = part_d(dec, base, data, syms)
    print("RESULT: PASS (A: access audit + %d controls; B: PU trace + %d controls; C: stack;"
          " D: message queue, %d unusable-queue cases; offline)" % (na, nb, nd))


if __name__ == "__main__":
    main()
