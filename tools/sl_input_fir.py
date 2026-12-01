#!/usr/bin/env python3
"""sl_input_fir.py -- package Silver Lantern's input blob (payload/text, build_input.sh) into a
write-free FIR: the SL text container (sl_text_fir.py) plus one more flasher word.

Flasher changes (two words, nothing else):
  * 0x801C60 dialog draw callback 0x8019F0 -> sl_draw   (as sl_text_fir.py)
  * 0x806280 message-task jump table, case 7: 0x806420 -> sl_msg7
The MPU key callback (0x805D7C at 0x80156C) stays Canon's. It runs in the SIO3 interrupt
(0x8BBD98 -> 0x8BA0DC -> dispatcher 0x8B99B8), where TakeSemaphore is an error, so no SL code
may run there. Canon's callback posts each key message as {7, code, param} to the message task
0x806210; sl_msg7 decodes it there, invalidates + flushes the dialog, then continues into
Canon's case 7 (0x806420), so Canon's relay is unchanged. The blob starts with the two target
words (link_input.ld).

Usage: sl_input_fir.py <30d00106.fir> <30d00106 decrypted> <sl_input.bin> <out 30D00107.FIR>

Offline verification (aborts on any failure):
  * cfw_fir.selfcheck: round trip, checksum, ModelID, flasher differs only in the two words,
    emulated FIR check takes the error (dialog) path;
  * oracle control: Canon's own message-7 relay (0x806420, message task) run in Unicorn yields
    the GUI events read in the disassembly (dial sign, counts, SET, ignored codes);
  * decode == oracle: for every param of 0xA6/0xA9/0xAA and edge params of all other codes
    0xA0..0xBF, the decoded UP/DOWN/SET counts on the LCD equal Canon's 0x80B/0x80D/0x812 counts;
    no code produces BACK while SL_KEY_MENU is unassigned;
  * ISR exclusion: Canon's key callback word is unchanged, and no flasher word other than the
    two patched ones points into the blob;
  * each message runs from sl_msg7 through Canon's real case 7 to the loop (0x806544): exactly
    show(dialog), flush, then Canon's own posts, which must equal the standalone oracle; the
    message-task stack readout gives the right free count for the task Canon's own CreateTask
    builds on the booted flasher kernel (canon_msg_task), and for the same layout varied, and
    "----" whenever a pointer check fails; then a
    draw makes Canon's draw call pattern with the expected text; r4-r11/sp preserved; code
    confined to the blob, Canon's case 7 and 7 Canon entry points; writes only stack + blob;
    no forbidden insns.
GPLv2. Part of Silver Lantern.
"""
import hashlib, struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cfw_fir import LOAD, u32, load, finish, selfcheck
import sl_text_fir as T
from sl_text_fir import CB_POOL, CANON_CB, SL_BASE, WIN, CTX, USER, FONT_H, FULL, FORBIDDEN

KEY_POOL, CANON_KEY = 0x80156C, 0x805D7C       # MPU key callback literal (SIO3 ISR) [RE]
MSG7_JT = 0x806280                             # message-task jump table, case 7 [RE]
SHOW, FLUSH = 0x88BAB0, 0x88F6D0               # window show/invalidate, GUI update [RE]
STACK_TOP, STOP = T.STACK_TOP, T.STOP
EV = {0x80B: "U", 0x80D: "D", 0x812: "S"}      # Canon GUI events -> SL_BTN UP/DOWN/SET
RELAY, RELAY_END, GUI_POST, TIMESTAMP = 0x806420, 0x806544, 0x870084, 0x8C9964
PRIMS = {**T.PRIMS, SHOW: ("show", 1), FLUSH: ("flush", 0), GUI_POST: ("post", 4),
         TIMESTAMP: ("ts", 1)}
DISPATCH, KEY_SLOT, MSGQ_VAR = 0x8B99B8, 0x4534, 0x1BDC  # MPU dispatcher (SIO3 ISR), queue [RE]
ALLOC, POSTQ, ASSERT = 0x8C2C84, 0x8C0C4C, 0x8D286C      # malloc, PostMessageQueue, assert [RE]
MPU_SLOTS = (0x4530, 0x4538, 0x453C, 0x4540, 0x4544, 0x4548)  # the dispatcher's other callbacks
MSG_BUF, RAW_BUF, OTHER, QUEUE = 0x55000, 0x55100, 0x55200, 0x5B0C0  # emulation-only addresses


def place(img, blob):
    """Patch the draw callback and case-7 words; return the tail (padding + blob) to append."""
    draw, msg7 = struct.unpack_from("<II", blob)
    for a in (draw, msg7):
        assert SL_BASE + 8 <= a < SL_BASE + len(blob) and a % 4 == 0, "bad vector 0x%X" % a
    assert u32(img, KEY_POOL - LOAD) == CANON_KEY, "key callback literal moved"
    assert u32(img, MSG7_JT - LOAD) == RELAY, "case-7 jump-table word moved"
    refs = [o for o in range(0x30, u32(img, 0x28), 4) if u32(img, o) == RELAY]
    assert refs == [MSG7_JT - LOAD], "case 7 0x806420 referenced elsewhere: %s" % refs
    tail = T.place(img, blob)                     # checks the draw literal, appends at SL_BASE
    struct.pack_into("<I", img, CB_POOL - LOAD, draw)
    struct.pack_into("<I", img, MSG7_JT - LOAD, msg7)
    return tail


class Emu:
    """One Unicorn instance holding the image, so state persists across key and draw calls.
    Canon entry points in PRIMS are stubs that record their arguments and clobber r1-r3/ip/flags.
    With `confine` = (lo, hi), code may only run in [lo, hi), Canon's case 7 or a stub and may
    only write the stack and [lo, hi)."""

    def __init__(self, img, confine=None, stubs=PRIMS):
        from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE
        from unicorn import arm_const as A
        self.A, self.img, self.confine, self.stubs = A, img, confine, stubs
        self.R = [getattr(A, "UC_ARM_REG_R%d" % i) for i in range(4)]
        self.SAVED = [getattr(A, "UC_ARM_REG_R%d" % i) for i in range(4, 12)]
        mu = self.mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        mu.ctl_set_cpu_model(A.UC_CPU_ARM_946)
        mu.mem_map(0, 0x100000)
        mu.mem_map(LOAD, (len(img) + 0xFFFF) & ~0xFFFF)
        mu.mem_write(LOAD, bytes(img))
        mu.mem_write(T.WIN_VAR, struct.pack("<II", WIN, CTX))
        self.calls, self.bad, self.seen = [], [], set()
        mu.hook_add(UC_HOOK_CODE, self._code)
        if confine:
            mu.hook_add(UC_HOOK_MEM_WRITE, self._write)

    def _code(self, uc, addr, size, _):
        A = self.A
        if addr in self.stubs:
            name, n = self.stubs[addr]
            sp = uc.reg_read(A.UC_ARM_REG_SP)
            args = [uc.reg_read(r) for r in self.R][:n]
            if n > 4:
                args += struct.unpack("<%dI" % (n - 4), uc.mem_read(sp, 4 * (n - 4)))
            if name == "text":
                s = bytes(uc.mem_read(args[4], 64))
                args[4] = s[:s.index(0)] if 0 in s else s
            self.calls.append((name, tuple(args)))
            for r in self.R[1:] + [A.UC_ARM_REG_R12]:
                uc.reg_write(r, 0xDEAD0000 | r)
            uc.reg_write(A.UC_ARM_REG_CPSR, uc.reg_read(A.UC_ARM_REG_CPSR) ^ 0xF0000000)
            uc.reg_write(self.R[0], {"font": FONT_H, "alloc": MSG_BUF}.get(name, 0))
            uc.reg_write(A.UC_ARM_REG_PC, uc.reg_read(A.UC_ARM_REG_LR))
        elif self.confine:
            if self.confine[0] <= addr < self.confine[1]:
                self.seen.add(addr)
            elif addr != STOP and not RELAY <= addr < RELAY_END:
                self.bad.append("exec 0x%X" % addr)
                uc.emu_stop()

    def _write(self, uc, access, addr, size, value, _):
        if not (STACK_TOP - 0x1000 <= addr < STACK_TOP or self.confine[0] <= addr < self.confine[1]):
            self.bad.append("write 0x%X" % addr)
            uc.emu_stop()

    def call(self, entry, *args):
        """Call `entry` with up to 4 register args + stack args (old-APCS caller: sp 4-aligned)."""
        A, mu = self.A, self.mu
        del self.calls[:]
        sp = STACK_TOP - 0x104
        mu.mem_write(sp, struct.pack("<%dI" % max(len(args) - 4, 0), *args[4:]))
        for r, v in zip(self.R, args[:4]):
            mu.reg_write(r, v)
        mu.reg_write(A.UC_ARM_REG_SP, sp)
        mu.reg_write(A.UC_ARM_REG_LR, STOP)
        for k, r in enumerate(self.SAVED):
            mu.reg_write(r, 0xCA4A0000 + k)
        mu.emu_start(entry, STOP, count=200_000)
        assert not self.bad, "confinement violated: %s" % self.bad[:4]
        assert mu.reg_read(A.UC_ARM_REG_PC) == STOP, "0x%X did not return" % entry
        assert mu.reg_read(A.UC_ARM_REG_SP) == sp, "0x%X did not restore sp" % entry
        assert [mu.reg_read(r) for r in self.SAVED] == [0xCA4A0000 + k for k in range(8)], \
            "0x%X did not preserve r4-r11" % entry
        return list(self.calls)

    def msg(self, entry, code, param):
        """Run `entry` as the message task's case 7 for message {7, code, param}, until Canon's
        loop at RELAY_END. The frame is 0x806210's: fp-0x10 holds the message pointer."""
        A, mu = self.A, self.mu
        del self.calls[:]
        fp, m = STACK_TOP - 0x200, STACK_TOP - 0x300
        sp = fp - 0x40
        mu.mem_write(m, struct.pack("<III", 7, code, param))
        mu.mem_write(fp - 0x10, struct.pack("<I", m))
        mu.reg_write(A.UC_ARM_REG_R11, fp)
        mu.reg_write(A.UC_ARM_REG_SP, sp)
        mu.reg_write(A.UC_ARM_REG_LR, STOP)
        for k, r in enumerate(self.SAVED[:-1]):          # r4-r10; r11 is the frame pointer
            mu.reg_write(r, 0xCA4A0000 + k)
        mu.emu_start(entry, RELAY_END, count=200_000)
        assert not self.bad, "confinement violated: %s" % self.bad[:4]
        assert mu.reg_read(A.UC_ARM_REG_PC) == RELAY_END, "case 7 did not reach Canon's loop"
        assert mu.reg_read(A.UC_ARM_REG_R11) == fp and mu.reg_read(A.UC_ARM_REG_SP) == sp, \
            "case 7 did not keep the task frame"
        assert [mu.reg_read(r) for r in self.SAVED[:-1]] == [0xCA4A0000 + k for k in range(7)], \
            "case 7 did not preserve r4-r10"
        assert bytes(mu.mem_read(m, 12)) == struct.pack("<III", 7, code, param), "message overwritten"
        return list(self.calls)

    def check_insns(self):
        from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
        md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
        for a in sorted(self.seen):
            i = next(md.disasm(bytes(self.img[a - LOAD:a - LOAD + 4]), a))
            assert i.mnemonic not in FORBIDDEN, "forbidden %s at 0x%X" % (i.mnemonic, a)


def canon_relay(dec, cases):
    """Oracle: run Canon's message-task case 7 (0x806420..0x806544) on message {7, code, param}
    for each (code, param); return the list of GUI event ids it posts via 0x870084."""
    stubs = {GUI_POST: ("post", 4), TIMESTAMP: ("ts", 1)}
    emu = Emu(dec, stubs=stubs)
    A, mu, out = emu.A, emu.mu, []
    msg, fp = 0x8000, STACK_TOP - 0x200
    for code, param in cases:
        del emu.calls[:]
        mu.mem_write(msg, struct.pack("<III", 7, code, param))
        mu.mem_write(fp - 0x10, struct.pack("<I", msg))
        mu.reg_write(A.UC_ARM_REG_R11, fp)
        mu.reg_write(A.UC_ARM_REG_SP, fp - 0x40)
        mu.emu_start(RELAY, RELAY_END, count=100_000)
        assert mu.reg_read(A.UC_ARM_REG_PC) == RELAY_END, "relay did not finish"
        posts = [a for n, a in emu.calls if n == "post"]
        assert all(a[2] == (code if a[0] != 0x812 else 0) and a[3] == 3 for a in posts), posts
        out.append([a[0] for a in posts])
    return out


def mpu_post(img, code, param):
    """Interrupt side, Canon's code only: run the MPU dispatcher 0x8B99B8 on the raw message
    {3, code, param} with the key callback that the packaged flasher registers on the error path
    (literal 0x80156C, loaded at 0x801318) and the other class callbacks stubbed. Returns the
    message posted to the message task's queue *0x1BDC as (type, code, param), or None."""
    emu = Emu(img, stubs={ALLOC: ("alloc", 1), POSTQ: ("postq", 2), ASSERT: ("assert", 3),
                          OTHER: ("other", 2)})
    mu = emu.mu
    for slot in MPU_SLOTS:
        mu.mem_write(slot, struct.pack("<I", OTHER))
    mu.mem_write(KEY_SLOT, struct.pack("<I", u32(img, KEY_POOL - LOAD)))
    mu.mem_write(MSGQ_VAR, struct.pack("<I", QUEUE))
    mu.mem_write(RAW_BUF, bytes([3, code, param]))
    calls = emu.call(DISPATCH, 0, RAW_BUF)
    assert not [c for c in calls if c[0] == "assert"], "Canon's key callback asserted: %r" % calls
    posts = [a for name, a in calls if name == "postq"]
    if not posts:
        return None
    assert posts == [(QUEUE, MSG_BUF)], "posted %r" % posts
    return struct.unpack("<III", mu.mem_read(MSG_BUF, 12))


def canon_msg_task(dec):
    """Canon's code only: boot the flasher's VxWorks (usrInit 0x8000BC as the reset code enters it,
    the .data DMA copy 0x8000FC done directly, MMIO as plain RAM) until the root task reaches
    usrRoot 0x80108C; then memInit 0x8ED0F8 and Canon's task-module init 0x8C1A50 as usrRoot and
    0x801110 do, and CreateTask 0x8C1F28 exactly as the error path (0x801360..0x801378).
    Returns (obj, {address: bytes}) for the task object and its stack + TCB."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn import arm_const as A
    mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    mu.ctl_set_cpu_model(A.UC_CPU_ARM_946)
    mu.mem_map(0, 0x200000)                      # flasher RAM: sysMemTop 0x200000 [RE]
    mu.mem_map(LOAD, (len(dec) + 0xFFFF) & ~0xFFFF)
    mu.mem_write(LOAD, bytes(dec))
    mu.mem_map(0xC0000000, 0x1000000)
    R = [getattr(A, "UC_ARM_REG_R%d" % i) for i in range(4)]

    def dma(uc, addr, size, _):                  # 0x8000FC(src, dst, words)
        s, t, n = (uc.reg_read(r) for r in R[:3])
        uc.mem_write(t, bytes(uc.mem_read(s, 4 * n)))
        uc.reg_write(A.UC_ARM_REG_PC, uc.reg_read(A.UC_ARM_REG_LR))
    mu.hook_add(UC_HOOK_CODE, dma, begin=0x8000FC, end=0x8000FC)
    mu.reg_write(A.UC_ARM_REG_SP, 0x1900)
    mu.reg_write(R[0], 2)
    mu.emu_start(0x8000BC, 0x80108C, count=5_000_000)
    assert mu.reg_read(A.UC_ARM_REG_PC) == 0x80108C, "flasher boot did not reach usrRoot"

    def call(fn, *args):
        for r, v in zip(R, args[:4]):
            mu.reg_write(r, v)
        sp = mu.reg_read(A.UC_ARM_REG_SP) - 4 * len(args[4:])
        mu.mem_write(sp, struct.pack("<%dI" % len(args[4:]), *args[4:]))
        mu.reg_write(A.UC_ARM_REG_SP, sp)
        mu.reg_write(A.UC_ARM_REG_LR, STOP)
        mu.emu_start(fn, STOP, count=5_000_000)
        assert mu.reg_read(A.UC_ARM_REG_PC) == STOP, "0x%X did not return" % fn
        return mu.reg_read(R[0])
    call(0x8ED0F8, mu.reg_read(R[0]), mu.reg_read(R[1]))
    call(0x8C1A50)
    obj = call(0x8C1F28, 0, 0x19, 0, 0x806210, 0)
    tcb = struct.unpack("<I", mu.mem_read(obj + 0x5C, 4))[0]
    return obj, {obj: bytes(mu.mem_read(obj, 0x68)),
                 tcb - 0x1000: bytes(mu.mem_read(tcb - 0x1000, 0x1000 + 0x200))}


def counters(line):
    """'U01 D00 S00 B00' -> {'U': 1, 'D': 0, 'S': 0, 'B': 0}"""
    return {f[0]: int(f[1:], 16) for f in line.decode().split()}


def verify(img, dec):
    """All emulated checks. Returns the text calls of a full draw after a short key sequence."""
    # Oracle control: what the disassembly of 0x806420 says Canon does.
    known = {(0xA9, 0x01): [0x80D], (0xAA, 0x03): [0x80D] * 3, (0xA9, 0xFF): [0x80B],
             (0xAA, 0xFE): [0x80B] * 2, (0xA9, 0x80): [0x80B] * 128, (0xA9, 0x00): [],
             (0xA6, 0x00): [0x812], (0xA6, 0x01): [0x812], (0xA0, 0x01): [], (0xAB, 0x01): [],
             (0xB0, 0x01): []}
    got = canon_relay(dec, list(known))
    assert got == list(known.values()), "control: oracle disagrees with the RE: %r" % got

    # ISR exclusion: the SIO3 interrupt's key callback stays Canon's, and no other flasher word
    # can reach the blob.
    assert u32(img, KEY_POOL - LOAD) == CANON_KEY, "key callback patched: SL code would run in the ISR"
    into = [LOAD + o for o in range(0x30, u32(img, 0x28), 4)
            if SL_BASE <= u32(img, o) < LOAD + len(img)]
    assert into == [CB_POOL, MSG7_JT], "flasher words into the blob: %s" % [hex(a) for a in into]
    draw, msg7 = struct.unpack_from("<II", img, SL_BASE - LOAD)
    assert u32(img, CB_POOL - LOAD) == draw and u32(img, MSG7_JT - LOAD) == msg7, "pointers"
    emu = Emu(img, confine=(SL_BASE, LOAD + len(img)))
    edges = (0x00, 0x01, 0x02, 0x7F, 0x80, 0x81, 0xFE, 0xFF)
    cases = [(c, p) for c in (0xA6, 0xA9, 0xAA) for p in range(256)]
    cases += [(c, p) for c in range(0xA0, 0xC0) if c not in (0xA6, 0xA9, 0xAA) for p in edges]
    oracle = canon_relay(dec, cases)

    def lines():
        calls = emu.call(draw, WIN, USER, *FULL)
        text = [c for c in calls if c[0] == "text"]
        assert calls[:2] == [("box", (WIN,) + FULL + (USER,)), ("font", (0xC,))], calls[:2]
        assert [c[1][:4] for c in text] == [(WIN, CTX, 0x14, 0x14 + 0x32 * i) for i in range(3)]
        return [c[1][4] for c in text], text

    prev, n = counters(lines()[0][1]), 0
    for (code, param), events in zip(cases, oracle):
        calls = emu.msg(msg7, code, param)
        assert calls[:2] == [("show", (WIN,)), ("flush", ())], \
            "key 0x%02X,0x%02X: %r" % (code, param, calls[:3])
        assert all(name in ("post", "ts") for name, _ in calls[2:]), calls
        posts = [a[0] for name, a in calls[2:] if name == "post"]
        assert posts == events, "key 0x%02X,0x%02X: Canon's case 7 posted %r, standalone %r" \
            % (code, param, posts, events)
        n += 1
        txt, _ = lines()
        now = counters(txt[1])
        want = {k: (prev[k] + sum(EV[e] == k for e in events)) & 0xFF for k in "UDS"}
        want["B"] = prev["B"]
        assert now == want, "key 0x%02X,0x%02X: decoded %r, Canon %r" % (code, param, now, events)
        assert txt[0] == b"KEYS M%02X RAW %02X%02X" % (n & 0xFF, code, param), txt[0]
        prev = now
    emu.check_insns()

    # Interrupt side: every key code reaches the message task the same way, through Canon's
    # dispatcher and key callback, as {7, code, param}; other classes do not (control).
    for code in range(0xA0, 0xC0):
        for param in (0x01, 0xFF):
            m = mpu_post(img, code, param)
            assert m == (7, code, param), \
                "MPU key 0x%02X,0x%02X reached the message task as %r" % (code, param, m)
    for code in (0x9A, 0xC0):
        assert mpu_post(img, code, 0x01) is None, "class 0x%02X posted to the message task" % code

    # A short sequence on a fresh instance, from raw MPU messages to the lines the operator reads.
    emu = Emu(img, confine=(SL_BASE, LOAD + len(img)))
    for code, param in ((0xA9, 0x01), (0xA9, 0xFF), (0xAA, 0x02), (0xA6, 0x00)):
        emu.msg(msg7, *mpu_post(img, code, param)[1:])
    txt, text = lines()
    assert txt == [b"KEYS M04 RAW A600", b"U01 D03 S01 B00", b"LAST SET N01 F----"], txt
    shown = [text]

    # Stack readout on the real layout: Canon's own CreateTask, run on the booted flasher kernel,
    # builds the message task; the readout must find it. taskInit puts the name "tNONAME_TA" at
    # the bottom of the 0x1000-byte stack (TCB+0x34) and raises the limit by 12 (taskStackAllot).
    mu = emu.mu
    mu.mem_map(0x100000, 0x100000)
    obj, mem = canon_msg_task(dec)
    for a, b in mem.items():
        mu.mem_write(a, b)
    tcb = struct.unpack_from("<I", mem[obj], 0x5C)[0]
    base, lim = struct.unpack_from("<II", mem[tcb - 0x1000], 0x1000 + 0x78)
    name = struct.unpack_from("<I", mem[tcb - 0x1000], 0x1000 + 0x34)[0]
    assert (base, name, lim) == (tcb, tcb - 0x1000, tcb - 0x1000 + 12), \
        "Canon's message task: base 0x%X name 0x%X limit 0x%X, TCB 0x%X" % (base, name, lim, tcb)
    assert mem[tcb - 0x1000][:12] == b"tNONAME_TA\0\xee", mem[tcb - 0x1000][:12]
    free = len(mem[tcb - 0x1000][12:0x1000]) - len(mem[tcb - 0x1000][12:0x1000].lstrip(b"\xee"))
    mu.mem_write(0x1BE0, struct.pack("<I", obj))
    emu.msg(msg7, 0xAA, 0x01)
    txt, text = lines()
    assert txt[2].split()[-1] == b"F%04X" % free and free > 0xF00, \
        "stack readout, Canon's task (0x%X never used): %r" % (free, txt[2])
    shown.append(text)

    # The same layout at a fixed address, varied (0xEE fill above the name, Canon's object at
    # *0x1BE0 -> TCB at +0x5C).
    obj, tcb = 0x60000, 0x72000
    lim = tcb - 0x1000 + 12
    for case, (used, base, l, nm, o, want) in {
            "0x2C0 used":        (0x2C0, tcb, lim, tcb - 0x1000, obj, b"F0D34"),
            "all used":          (0xFF4, tcb, lim, tcb - 0x1000, obj, b"F0000"),
            "none used":         (0, tcb, lim, tcb - 0x1000, obj, b"F0FF4"),
            "1-char name":       (0x2C0, tcb, lim - 8, tcb - 0x1000, obj, b"F0D3C"),
            "no name (limit = base - 0x1000)": (0x2C0, tcb, lim - 12, tcb - 0x1000, obj, b"F----"),
            "name over 12 B":    (0x2C0, tcb, lim + 4, tcb - 0x1000, obj, b"F----"),
            "name not at the bottom": (0x2C0, tcb, lim, tcb - 0xFFC, obj, b"F----"),
            "base != TCB":       (0x2C0, tcb + 4, lim, tcb - 0x1000, obj, b"F----"),
            "size != 0x1000":    (0x2C0, tcb, tcb - 0x800 + 12, tcb - 0x800, obj, b"F----"),
            "object unaligned":  (0x2C0, tcb, lim, tcb - 0x1000, obj + 2, b"F----"),
            "object not in RAM": (0x2C0, tcb, lim, tcb - 0x1000, 0x904A00, b"F----"),
            "no task yet":       (0x2C0, tcb, lim, tcb - 0x1000, 0, b"F----")}.items():
        mu.mem_write(l, bytes([0xEE]) * (tcb - l - used) + bytes([0x5A]) * used)
        mu.mem_write(tcb + 0x34, struct.pack("<I", nm))
        mu.mem_write(tcb + 0x78, struct.pack("<II", base, l))
        mu.mem_write(obj + 0x5C, struct.pack("<I", tcb))
        mu.mem_write(0x1BE0, struct.pack("<I", o))
        emu.msg(msg7, 0xAA, 0x01)
        txt, text = lines()
        assert txt[2].split()[-1] == want, "stack readout, %s: %r" % (case, txt[2])
        shown.append(text)
    mu.mem_write(lim, bytes([0xEE]) * (tcb - lim))
    mu.mem_write(tcb + 0x78, struct.pack("<II", tcb, lim))
    mu.mem_write(0x1BE0, struct.pack("<I", obj))
    mu.mem_write(lim + 0x123, bytes([0x00]))  # the lowest overwritten byte decides
    txt, text = lines()
    assert txt[2].endswith(b"DOWN N0F F0123"), "stack readout, deep byte: %r" % txt[2]
    shown.append(text)

    font = T.Font(img)
    for _, (_, _, x, _, s, *_r) in (t for text in shown for t in text):
        assert len(s) <= T.COLS and all(ch in font.glyph for ch in s), "unrenderable %r" % s
        assert x + sum(font.bitmap(ch)[0] for ch in s) <= T.BOX_W, "line overflows: %r" % s
    return shown[0], len(cases)


if __name__ == "__main__":
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    enc, dec, blob = (open(p, "rb").read() for p in sys.argv[1:4])
    img, ks = load(enc, dec)
    assert SL_BASE - LOAD + len(blob) <= len(enc), "blob ends beyond Canon's own FIR extent"
    out, img, ks = finish(img, ks, place(img, blob))
    n = selfcheck(out, img, dec, ks, allowed=[(CB_POOL, CB_POOL + 4), (MSG7_JT, MSG7_JT + 4)])
    text, ncases = verify(img, dec)
    open(sys.argv[4], "wb").write(out)
    T.preview(img, text, sys.argv[4] + ".preview.png")
    print("blob   %d B  sha256 %s" % (len(blob), hashlib.sha256(blob).hexdigest()))
    print("wrote  %s  %d B  sha256 %s" % (sys.argv[4], len(out), hashlib.sha256(out).hexdigest()))
    print("self-check OK: %d flasher bytes changed (words 0x%X, 0x%X only); FIR check -> error"
          " dialog path" % (n, CB_POOL, MSG7_JT))
    print("emulation OK: Canon relay oracle matches the RE; key callback (ISR) stays Canon's;"
          " every key code 0xA0-0xBF reaches the message task through Canon's dispatcher;"
          " decode == Canon relay for %d key messages; case 7 = show + flush + Canon's relay;"
          " stack readout on Canon's real message task + 13 layout cases; confined; glyphs fit"
          % ncases)
    for _, (_, _, x, y, s, *_r) in text:
        print("  (%3d,%3d) %s" % (x, y, s.decode()))
