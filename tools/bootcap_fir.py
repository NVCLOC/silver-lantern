#!/usr/bin/env python3
"""bootcap_fir.py -- package and verify the read-only 30D bootloader video capture.

The capture (payload/text/bootcap.c, built by build_bootcap.sh) is packaged exactly like the
bootloader fact probe that ran on the 30D (bootprobe_fir.image: the dialog draw-callback word
and the message-task case-7 word, nothing else). It reads only [0xF87F0000, 0xF8800000) and
shows the window as 2428 self-checking data pages that run by themselves for filming;
tools/bootcap_decode.py rebuilds the image from the video. docs/BOOTLOADER_CAPTURE_30D.md.

Usage:
  bootcap_fir.py <30d00106.fir> <30d00106 decrypted> <bootcap.elf> [<out 30D00107.FIR>] [--quick]

Offline verification (aborts on any failure; every ROM is synthetic and says nothing about the
camera):
  * window fact (bootprobe_fir.window_fact) with its moved-window control;
  * cfw_fir.selfcheck: round trip, checksum, ModelID, only the two flasher words differ, the
    emulated FIR check takes the error (dialog) path; Canon's case-7 relay control;
  * for six synthetic 64 KB ROMs the blob runs in Unicorn with the ROM mapped read-only at
    0xF87F0000 and nothing else above RAM, keys entering through Canon's real MPU dispatcher
    and case 7. Canon's flush is intercepted, and every redraw runs the blob's real draw
    callback nested on the message-task stack. Checked: no ROM read before the first key;
    the first key reads each window byte once; draws never read the ROM; the control page
    (CRC-32 == zlib, used count, NEXT, PASS, MODE) and its dial wrap; a full automatic pass
    is exactly pages 0..0x97B in order, BURST per SET, one pace per page with the MODE's
    count, 27 ROM reads per page; every page equals tools/bootcap_decode.page_lines;
  * end to end: the drawn frames, decoded by bootcap_decode, rebuild every ROM byte-exact;
    the ROM shaped like the hardware probe fingerprint passes bootrom_verify;
  * STEP mode on ROM A: SET/dial stepping, multi-detent, both ends back to the control page;
  * the message queue on ROM A (R-61): *0x1BDC points at an object laid out as Canon's
    CreateMessageQueue 0x8C01A8 builds it (count at +0x18), and messages "arrive" during a
    page's pace as Canon's PostMessageQueue counts them. The burst must end after that page,
    every SET still waiting must show no page, a dial still changes MODE, and an unusable
    queue pointer or object must stop a burst (no page, no ROM read) but not STEP mode. A full
    pass made of interrupted bursts must decode byte-exact;
  * pace() itself: the real loop runs n iterations (n = 0 as 1) and touches no memory;
  * confinement: code only in the blob, Canon's case 7 and the stubbed primitives; writes only
    the stack and the blob; no forbidden instruction; every glyph exists and every line fits;
  * negative controls: source mutants (built with the same flags) and two flasher-word
    mutants, each of which must be rejected.
GPLv2. Part of Silver Lantern.
"""
import hashlib, os, random, shutil, struct, subprocess, sys, tempfile, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cfw_fir
from cfw_fir import LOAD, u32
import sl_text_fir as T
from sl_text_fir import CB_POOL, SL_BASE, WIN, USER, FULL, STACK_TOP, STOP
from sl_input_fir import MSG7_JT, RELAY, RELAY_END, FLUSH, MSGQ_VAR, Emu, canon_relay, mpu_post
from bootprobe_fir import BL_BASE, BL_SIZE, window_fact, image, rom_a, rom_d
from bootprobe_m1_review import elf_blob
import bootcap_decode as D

PB, NPAGES, BURST, NMODES, MODE0 = D.PB, D.NPAGES, 0x80, 9, 5
PRE = ["CAP F87F0000-F87FFFFF", "SET OR DIAL: READ ROM", "BOOTCAP 1 PAGES 097C"]
CW, CCW, SET = (0xAA, 0x01), (0xAA, 0xFF), (0xA6, 0x00)    # QCD and SET [EXEC] SL input
PARK = 0xF0100                     # emulation only: where an intercepted flush parks the CPU
QOBJ, QBUF = 0x5C000, 0x5C100      # emulation only: the message task's queue object, buffer
QCAP, QNAME = 0x28, 0x801284       # 0x801348..0x801350: CreateMessageQueue(0x801284, 0x28)
RAM_TOP = 0x200000                 # flasher sysMemTop
HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "payload", "text")


def delay(mode):
    return 1 << (mode + 16)


def queue_object(at, count=0):
    """The 13 words CreateMessageQueue 0x8C01A8 stores (0x8C023C..0x8C02A8): type 4, name, two
    empty list heads, pending count (+0x18), capacity (+0x1C), buffer, write and read index,
    link. tools/bootcap_m1_review.py D checks this layout against Canon's code running."""
    return struct.pack("<13I", 4, QNAME, at + 8, at + 8, at + 0x10, at + 0x10, count, QCAP, QBUF,
                       0, 0, 0, 0)


def control(rom, nxt, passes, mode):
    used = BL_SIZE - rom.count(0xFF)
    return ["CRC %08X USED %05X" % (zlib.crc32(rom), used), "NEXT %04X/097C PASS %X" % (nxt, passes),
            "MODE %X %s" % (mode, "BURST 80" if mode else "STEP")]


def probe_like():
    """Synthetic window with the hardware probe's fingerprint (tools/test_bootrom_verify)."""
    from test_bootrom_verify import sample
    return bytes(sample())


def roms():
    rnd = random.Random(31)
    return [("A sibling-shaped", rom_a()[0]),
            ("B erased", b"\xff" * BL_SIZE),
            ("C random", bytes(rnd.getrandbits(8) for _ in range(BL_SIZE))),
            ("D edges", rom_d()[0]),
            ("E ascending", bytes(i & 0xFF for i in range(BL_SIZE))),
            ("F probe fingerprint", probe_like())]


class CapEmu(Emu):
    """sl_input_fir.Emu with the ROM mapped read-only at 0xF87F0000 (nothing else above RAM),
    Canon's flush running the blob's draw callback nested on the caller's stack, and pace()
    recorded and skipped (its loop is checked separately by check_pace). *0x1BDC points at the
    message task's queue object (queue_object); post_at = {pace number: messages} makes messages
    arrive during that pace, counted as Canon's PostMessageQueue counts them (0x8C0CD8..CE0)."""

    def __init__(self, img, rom, draw, msg7, pace_at):
        from unicorn import UC_PROT_READ, UC_HOOK_MEM_READ
        super().__init__(img, confine=(SL_BASE, LOAD + len(img)))
        self.mu.mem_map(BL_BASE, BL_SIZE, UC_PROT_READ)
        self.mu.mem_write(BL_BASE, rom)
        self.mu.mem_write(QOBJ, queue_object(QOBJ))
        self.mu.mem_write(MSGQ_VAR, struct.pack("<I", QOBJ))
        self.draw, self.msg7, self.pace_at = draw, msg7, pace_at
        self.rom_reads, self.paces, self.frames, self.shown, self.parked = 0, [], [], [], False
        self.post_at = {}
        self.mu.hook_add(UC_HOOK_MEM_READ, self._rd, begin=BL_BASE, end=BL_BASE + BL_SIZE - 1)

    def _rd(self, uc, access, addr, size, value, _):
        assert size == 1, "ROM read of %d bytes at 0x%X" % (size, addr)
        self.rom_reads += 1

    def qword(self, k, value=None):
        """Word k of the queue object (6 = pending count); written when value is given."""
        if value is not None:
            self.mu.mem_write(QOBJ + 4 * k, struct.pack("<I", value))
        return struct.unpack("<I", self.mu.mem_read(QOBJ + 4 * k, 4))[0]

    def receive(self):
        """The message task takes the next waiting message (0x8C0614..0x8C0624: count - 1)."""
        n = self.qword(6)
        assert n > 0, "no message waiting"
        self.qword(6, n - 1)

    def waiting(self):
        """Model of the burst's stop rule: a message waits in a recognisable queue object, or the
        object is not recognisable (null, unaligned, outside RAM, not type 4)."""
        q = struct.unpack("<I", self.mu.mem_read(MSGQ_VAR, 4))[0]
        if not 0x1000 <= q < RAM_TOP - 0x20 or q & 3:
            return True
        if q != QOBJ:
            return struct.unpack("<I", self.mu.mem_read(q, 4))[0] != 4 or \
                struct.unpack("<I", self.mu.mem_read(q + 0x18, 4))[0] != 0
        return self.qword(0) != 4 or self.qword(6) != 0

    def _code(self, uc, addr, size, _):
        A = self.A
        if addr == self.pace_at:
            self.seen.add(addr)
            self.paces.append(uc.reg_read(A.UC_ARM_REG_R0))
            n = self.post_at.pop(len(self.paces), 0)
            if n:
                self.qword(6, self.qword(6) + n)
            uc.reg_write(A.UC_ARM_REG_PC, uc.reg_read(A.UC_ARM_REG_LR))
        elif addr == FLUSH:
            self.calls.append(("flush", ()))
            self.parked = True
            uc.reg_write(A.UC_ARM_REG_PC, PARK)
            uc.emu_stop()
        else:
            super()._code(uc, addr, size, _)

    def draw_at(self, sp):
        """One full draw (Canon's GUI calling sl_draw) with the stack at sp; returns lines."""
        from unicorn import UcError
        A, mu = self.A, self.mu
        calls, self.calls = self.calls, []
        mu.mem_write(sp, struct.pack("<II", FULL[2], FULL[3]))
        for r, v in zip(self.R, (WIN, USER) + FULL[:2]):
            mu.reg_write(r, v)
        mu.reg_write(A.UC_ARM_REG_SP, sp)
        mu.reg_write(A.UC_ARM_REG_LR, STOP)
        for k, r in enumerate(self.SAVED):
            mu.reg_write(r, 0xCA4A0000 + k)
        reads = self.rom_reads
        try:
            mu.emu_start(self.draw, STOP, count=400_000)
        except UcError as e:
            raise AssertionError("draw faulted at 0x%X: %s" % (mu.reg_read(A.UC_ARM_REG_PC), e))
        assert not self.bad, "confinement violated: %s" % self.bad[:4]
        assert mu.reg_read(A.UC_ARM_REG_PC) == STOP and mu.reg_read(A.UC_ARM_REG_SP) == sp, \
            "draw did not return cleanly"
        assert [mu.reg_read(r) for r in self.SAVED] == [0xCA4A0000 + k for k in range(8)], \
            "draw did not preserve r4-r11"
        assert self.rom_reads == reads, "a draw read the ROM"
        text = [c for c in self.calls if c[0] == "text"]
        assert self.calls[:2] == [("box", (WIN,) + FULL + (USER,)), ("font", (0xC,))], self.calls[:2]
        assert [c[1][:4] for c in text] == [(WIN, T.CTX, 0x14, 0x14 + 0x32 * i) for i in range(3)], \
            "text positions: %r" % [c[1][:4] for c in text]
        self.shown.append(text)
        self.calls = calls
        return [c[1][4].decode("ascii") for c in text]

    def key(self, code, param):
        """A raw MPU key message through Canon's dispatcher, then the patched case 7, with every
        flush drawn. Returns the frames drawn while handling it."""
        from unicorn import UcError
        A, mu = self.A, self.mu
        m = mpu_post(self.img, code, param)
        assert m == (7, code, param), "key 0x%02X,0x%02X reached the task as %r" % (code, param, m)
        del self.calls[:]
        fp, mp = STACK_TOP - 0x200, STACK_TOP - 0x300
        sp = fp - 0x40
        mu.mem_write(mp, struct.pack("<III", 7, code, param))
        mu.mem_write(fp - 0x10, struct.pack("<I", mp))
        mu.reg_write(A.UC_ARM_REG_R11, fp)
        mu.reg_write(A.UC_ARM_REG_SP, sp)
        mu.reg_write(A.UC_ARM_REG_LR, STOP)
        for k, r in enumerate(self.SAVED[:-1]):
            mu.reg_write(r, 0xCA4A0000 + k)
        frames, pc = [], self.msg7
        for _ in range(4 * BURST):
            self.parked = False
            try:
                mu.emu_start(pc, RELAY_END, count=60_000_000)
            except UcError as e:
                raise AssertionError("key handling faulted at 0x%X: %s" % (mu.reg_read(A.UC_ARM_REG_PC), e))
            assert not self.bad, "confinement violated: %s" % self.bad[:4]
            if not self.parked:
                break
            assert mu.reg_read(A.UC_ARM_REG_PC) == PARK, "flush intercept did not park"
            ctx = mu.context_save()
            csp, lr = mu.reg_read(A.UC_ARM_REG_SP), mu.reg_read(A.UC_ARM_REG_LR)
            frames.append(self.draw_at(csp - 0x80))      # Canon's flush frame stand-in
            mu.context_restore(ctx)
            for r in self.R[1:] + [A.UC_ARM_REG_R12]:      # stub return: clobber, r0 = 0
                mu.reg_write(r, 0xDEAD0000 | r)
            mu.reg_write(self.R[0], 0)
            mu.reg_write(A.UC_ARM_REG_CPSR, mu.reg_read(A.UC_ARM_REG_CPSR) ^ 0xF0000000)
            pc = lr
        else:
            raise AssertionError("more flushes than any key can cause")
        assert mu.reg_read(A.UC_ARM_REG_PC) == RELAY_END, "case 7 did not reach Canon's loop"
        assert mu.reg_read(A.UC_ARM_REG_R11) == fp and mu.reg_read(A.UC_ARM_REG_SP) == sp, \
            "case 7 did not keep the task frame"
        assert [mu.reg_read(r) for r in self.SAVED[:-1]] == [0xCA4A0000 + k for k in range(7)], \
            "case 7 did not preserve r4-r10"
        gui = [c for c in self.calls if c[0] in ("show", "flush")]
        assert gui == [("show", (WIN,)), ("flush", ())] * len(frames), "show/flush pairing: %r" % gui[:4]
        self.frames += frames
        return frames


class Run:
    """Drives one emulated session and checks it against the page model."""

    def __init__(self, img, rom, name, ent):
        self.emu, self.rom, self.name = CapEmu(img, rom, *ent), rom, name
        self.mode, self.next, self.passes = MODE0, 0, 0

    def expect(self, key, want, what):
        got = self.emu.key(*key)
        assert got == want, "ROM %s, %s: shown %r, expected %r" % (self.name, what, got[:2], want[:2])
        return got

    def ctl(self):
        return control(self.rom, self.next, self.passes, self.mode)

    def start(self, first):
        e = self.emu
        got = e.draw_at(STACK_TOP - 0x104)                 # main task, before the handshake
        assert got == PRE and e.rom_reads == 0, "ROM %s, first draw %r, %d ROM reads" % (
            self.name, got, e.rom_reads)
        self.expect(first, [self.ctl()], "first key")
        assert e.rom_reads == BL_SIZE and not e.paces, \
            "ROM %s: first key made %d ROM reads, %d paces" % (self.name, e.rom_reads, len(e.paces))

    def dial_mode(self, key):
        """Dial on the control page: each detent one mode, wrapping."""
        n = key[1] if key[1] < 0x80 else key[1] - 0x100
        self.mode = (self.mode + n) % NMODES
        self.expect(key, [self.ctl()], "mode dial %02X" % key[1])

    def burst(self, post=None):
        """SET in an automatic MODE. post = (k, m): m messages arrive during the k-th page's pace
        (k from 1), so the burst must end after k pages. A message already waiting, or an
        unrecognisable queue, means no page at all."""
        e, r0, p0, f0 = self.emu, self.emu.rom_reads, len(self.emu.paces), len(self.emu.frames)
        start = self.next
        n = 0 if e.waiting() else min(BURST, NPAGES - start)
        if post:
            assert 1 <= post[0] <= n, "post outside the burst"
            n, e.post_at = post[0], {p0 + post[0]: post[1]}
        want = [D.page_lines(self.rom, p) for p in range(start, start + n)]
        self.next += n
        if self.next == NPAGES:
            self.next, self.passes = 0, self.passes + 1
        got = e.key(*SET)
        assert got[:-1] == want, "ROM %s, burst at %04X: first bad frame %r" % (
            self.name, start, next(((g, w) for g, w in zip(got, want) if g != w), (len(got), n)))
        assert got[-1] == self.ctl(), "ROM %s: control page after a burst %r" % (self.name, got[-1])
        assert e.paces[p0:] == [delay(self.mode)] * n, "ROM %s: paces %r" % (self.name, e.paces[p0:p0 + 3])
        assert e.rom_reads - r0 == PB * n, "ROM %s: %d ROM reads for %d pages" % (self.name, e.rom_reads - r0, n)
        assert not e.post_at, "the burst ended before the page that receives the message"
        return e.frames[f0:]

    def full_pass(self):
        frames = []
        while True:
            frames += self.burst()
            if self.next == 0:
                return frames


def exercise(img, rom, name, ent, step=False, first=CW, queue=False, full=True):
    """All emulated checks of one ROM. Returns the drawn frames of the automatic pass and the
    number of interrupted bursts of the queue checks (0 when not run)."""
    r = Run(img, rom, name, ent)
    r.start(first)
    for k in [CW] * 4 + [CCW] * 4 + [(0xAA, 0x03), (0xAA, 0xFD), (0xA9, 0x01), CCW]:
        r.dial_mode(k)
    frames = r.full_pass()
    data = [f for f in frames if not f[0].startswith("CRC ")]
    assert len(data) == NPAGES, "ROM %s: %d data frames in a pass" % (name, len(data))
    asm = D.Assembler()
    for f in frames:
        asm.add(f)
    out, fails = D.finish(asm, zlib.crc32(rom), name.startswith("F"), log=lambda *a: None)
    assert out == rom and not fails, "ROM %s: decode failed: %s" % (name, fails)
    if step:
        stepping(r)
    nb = queue_checks(r, full) if queue else 0
    r.emu.check_insns()
    font = T.Font(r.emu.img)
    for text in r.emu.shown:
        for _, (_, _, x, _, s, *_r) in text:
            assert len(s) <= T.COLS and all(ch in font.glyph for ch in s), "unrenderable %r" % s
            assert x + sum(font.bitmap(ch)[0] for ch in s) <= T.BOX_W, "overflows: %r" % s
    return frames, nb


def stepping(r):
    """STEP mode: SET and the dial walk single pages; both ends return to the control page."""
    pg = lambda p: [D.page_lines(r.rom, p)]
    for k in [CW] * 4:
        r.dial_mode(k)
    assert r.mode == 0
    p0 = len(r.emu.paces)
    r.expect(SET, pg(0), "STEP SET 0")
    r.expect(SET, pg(1), "STEP SET 1")
    r.expect(CW, pg(2), "STEP dial +1")
    r.expect(CCW, pg(1), "STEP dial -1")
    r.expect((0xAA, 0x03), pg(4), "STEP dial +3, one redraw")
    r.expect(SET, pg(5), "STEP SET after dial")
    r.expect((0xAA, 0xFA), [r.ctl()], "STEP dial -6 past page 0")
    r.expect(SET, pg(0), "STEP SET from control restarts at NEXT 0")
    r.expect(CCW, [control(r.rom, 0, r.passes, 0)], "STEP dial -1 from page 0")
    for k in [CCW] * 4:
        r.dial_mode(k)                                   # back to MODE 5
    for _ in range(NPAGES // BURST):
        r.burst()
    assert r.next == (NPAGES // BURST) * BURST
    for k in [CW] * 4:
        r.dial_mode(k)
    r.expect(SET, pg(r.next), "STEP SET near the end")
    for p in range(r.next + 1, NPAGES):
        r.expect(CW, pg(p), "STEP to the last page")
    r.next = 0
    r.expect(CW, [r.ctl()], "STEP past the last page")
    assert len(r.emu.paces) - p0 == (NPAGES // BURST) * BURST, "STEP mode paced"


def queue_checks(r, full=True):
    """R-61: a message waiting in the message task's queue ends a burst after the page in
    progress; an unusable queue fails safe (no page) without touching STEP mode. With full, the
    pages drawn here, which end in a pass of randomly interrupted bursts, must decode
    byte-exact. Starts on the control page with NEXT 0. Returns the number of bursts."""
    e, f0, nb = r.emu, len(r.emu.frames), 0
    data = lambda fs: [f for f in fs if not f[0].startswith("CRC ")]
    assert r.next == 0 and e.qword(6) == 0
    while r.mode:
        r.dial_mode(CW)
    e.mu.mem_write(MSGQ_VAR, struct.pack("<I", 0))
    r.expect(SET, [D.page_lines(r.rom, 0)], "STEP SET with no queue object")
    r.expect(CCW, [control(r.rom, 0, r.passes, 0)], "STEP back to the control page")
    e.mu.mem_write(MSGQ_VAR, struct.pack("<I", QOBJ))
    while r.mode != MODE0:
        r.dial_mode(CW)
    for k in (1, 0x40):                                   # one key during page k
        r.burst(post=(k, 1))
        assert e.qword(6) == 1, "the burst consumed the waiting message"
        e.receive()
    p = len(e.frames)
    r.burst(post=(5, 3))                                  # SET, SET, power switch on page 5
    for what in ("SET", "SET"):
        e.receive()
        assert r.burst() == [r.ctl()], "a SET waiting behind others showed a page"
    e.receive()                                           # TERMINATE reaches case 5 next
    assert e.qword(6) == 0 and len(data(e.frames[p:])) == 5, "pages drawn after the power switch"
    r.burst(post=(3, 1))                                  # a dial during a burst
    e.receive()
    r.dial_mode(CW)
    r.dial_mode(CCW)
    for name, q in (("null", 0), ("unaligned", QOBJ + 2), ("below RAM", 0xFFC),
                    ("window", BL_BASE), ("at sysMemTop", RAM_TOP - 0x20)):
        e.mu.mem_write(MSGQ_VAR, struct.pack("<I", q))
        assert e.waiting() and r.burst() == [r.ctl()], "queue %s: a page was shown" % name
    e.mu.mem_write(MSGQ_VAR, struct.pack("<I", QOBJ))
    e.qword(0, 5)
    assert r.burst() == [r.ctl()], "queue object of another type: a page was shown"
    e.qword(0, 4)
    if not full:
        return 0
    rnd = random.Random(61)
    while True:                                           # interrupted bursts to the pass end
        r.burst(post=(rnd.randint(1, min(BURST, NPAGES - r.next)), 1))
        e.receive()
        nb += 1
        if r.next == 0:
            break
    asm = D.Assembler()
    for f in e.frames[f0:]:
        asm.add(f)
    out, fails = D.finish(asm, zlib.crc32(r.rom), r.name.startswith("F"), log=lambda *a: None)
    assert out == r.rom and not fails, "interrupted bursts: decode failed: %s" % fails
    return nb


def check_pace(img, pace_at):
    """Run the real pace loop: n iterations (n = 0 as one), no memory access, clean return."""
    from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
    e = Emu(img, confine=(SL_BASE, LOAD + len(img)))
    n_ins, mem = [0], []
    e.mu.hook_add(UC_HOOK_CODE, lambda *a: n_ins.__setitem__(0, n_ins[0] + 1), begin=pace_at, end=pace_at + 0x10)
    e.mu.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, lambda uc, acc, a, *r: mem.append(a))
    for n, iters in ((0, 1), (1, 1), (2, 2), (1000, 1000)):
        n_ins[0], mem[:] = 0, []
        e.call(pace_at, n)
        assert n_ins[0] == 2 * iters + 1, "pace(%d): %d instructions" % (n, n_ins[0])
        assert not mem, "pace touched memory: %r" % mem[:3]


def entries(img, syms):
    draw, msg7 = struct.unpack_from("<II", img, SL_BASE - LOAD)
    paces = [v for k, (v, t) in syms.items() if k == "pace" or k.startswith("pace.")]
    assert len(paces) == 1, "pace() not found once in the ELF symbols"
    return draw, msg7, paces[0]


def verify(img, dec, syms, cases=None, step=True, full=True):
    known = {CW: [0x80D], CCW: [0x80B], SET: [0x812]}
    assert canon_relay(dec, list(known)) == list(known.values()), "control: Canon's relay disagrees"
    draw, msg7, pace_at = ent = entries(img, syms)
    assert u32(img, CB_POOL - LOAD) == draw and u32(img, MSG7_JT - LOAD) == msg7, \
        "flasher words do not point at the blob's entries"
    check_pace(img, pace_at)
    for i, (name, rom) in enumerate(cases or roms()):
        _, nb = exercise(img, rom, name, ent, step=step and i == 0,
                         first=SET if name.startswith("B") else CW, queue=i == 0, full=full)
        print("  ROM %-20s %d pages + control == model; decoded byte-exact%s%s" % (
            name, NPAGES, "; STEP mode OK" if step and i == 0 else "",
            "; queue: bursts end on a waiting message, waiting SETs show no page, 6 unusable"
            " queues stop bursts but not STEP; %d interrupted bursts decoded byte-exact" % nb
            if i == 0 and full else ""))


# ---- negative controls ----

MUTANTS = [
    ("reads the 0xFFFF0000 mirror", "#define BL_BASE  0xF87F0000u", "#define BL_BASE  0xFFFF0000u"),
    ("stores into the window", "return ((const volatile unsigned char *)BL_BASE)[o & (BL_SIZE - 1)];",
     "return ((volatile unsigned char *)BL_BASE)[o & (BL_SIZE - 1)] = 0;"),
    ("reads before the first key", "    if (!done) {                                      /* nothing read yet */",
     "    if (!done) { used = rom8(0);"),
    ("draw reads the ROM", "        p = sl_hex(p, cur[i], 2);", "        p = sl_hex(p, rom8(cur_off + i), 2);"),
    ("CRC-16 polynomial", "(c << 1) ^ 0x1021", "(c << 1) ^ 0x8005"),
    ("offset not in the CRC-16", "    c = crc16(c, cur_off >> 8);\n", ""),
    ("last page not clamped", "cur_off = p + 1 < NPAGES ? p * PB : LAST_OFF;", "cur_off = p * PB;"),
    ("pace count not 2^(MODE+16)", "        pace(1u << (mode + 16));", "        pace(mode);"),
    ("burst runs past the pass end", "        if (!next_pg)\n            break;", ""),
    ("mode dial ignored", "            mode = mode + 1 < NMODES ? mode + 1 : 0;", "            ;"),
    ("byte order in a line", "for (i = 9 * l; i < 9 * l + 9; i++)", "for (i = 9 * l + 8; i + 1 > 9 * l; i--)"),
    # R-61: the burst must look at the message queue before every page, and only in auto mode.
    ("queue ignored (as 7369929)", "        if (mode && pending())\n", "        if (0 && mode && pending())\n"),
    ("queue checked after a page", "        if (mode && pending())\n            break;                        "
     "/* a key or the power switch is waiting */\n", ""),
    ("STEP depends on the queue", "if (mode && pending())", "if (pending())"),
    ("queue type not checked", " || q[0] != 4)", ")"),
    ("queue capacity read as count", "return q[6];", "return q[7];"),
    ("queue pointer not bounded", "(unsigned)q - 0x1000u >= RAM_TOP - 0x1000u - 0x20u || ", ""),
]
MUTANTS_AFTER = {"queue checked after a page": ("        if (!next_pg)\n            break;",
                                                "        if (!next_pg || pending())\n            break;")}


def build(src_text, out):
    """Build a blob from bootcap.c text with build_bootcap.sh's flags; returns the ELF path."""
    flags = ("-march=armv5t -marm -mfloat-abi=soft -std=c99 -Os -ffreestanding -nostdlib -Wall "
             "-Wextra -Werror -fno-builtin -fno-stack-protector -fno-common -fno-pic").split()
    for f in ("sl_text.c", "sl_input.c", "sl_text.h", "sl_input.h", "sl_menu.h", "link_input.ld"):
        shutil.copy(os.path.join(SRC, f), out)
    open(os.path.join(out, "bootcap.c"), "w", newline="\n").write(src_text)
    objs = []
    for f, extra in (("sl_text", []), ("sl_input", []), ("bootcap", ["-fno-ipa-ra"])):
        subprocess.run(["arm-none-eabi-gcc"] + flags + extra + ["-c", f + ".c", "-o", f + ".o"],
                       cwd=out, check=True, capture_output=True)
        objs.append(f + ".o")
    subprocess.run(["arm-none-eabi-ld", "-T", "link_input.ld"] + objs + ["-o", "bootcap.elf"],
                   cwd=out, check=True, capture_output=True)
    return os.path.join(out, "bootcap.elf")


def controls(enc, dec):
    src = open(os.path.join(SRC, "bootcap.c"), newline="").read()
    one = [roms()[0]]
    tmp = tempfile.mkdtemp(prefix="bootcap_mut_")
    try:
        ref = elf_blob(build(src, tmp))[1]
        assert ref == elf_blob(os.path.join(HERE, "..", "build", "bootcap", "bootcap.elf"))[1], \
            "control build differs from build_bootcap.sh's blob"
        cases = []
        for name, old, new in MUTANTS:
            assert src.count(old) == 1, "mutant %s: pattern found %d times" % (name, src.count(old))
            text = src.replace(old, new)
            if name in MUTANTS_AFTER:
                a, b = MUTANTS_AFTER[name]
                assert text.count(a) == 1, "mutant %s: second pattern found %d times" % (name, text.count(a))
                text = text.replace(a, b)
            cases.append((name, text, None))
        cases += [("case-7 hook not patched", src, lambda img, t: struct.pack_into("<I", img, MSG7_JT - LOAD, RELAY)),
                  ("Canon's draw callback kept", src, lambda img, t: struct.pack_into("<I", img, CB_POOL - LOAD, 0x8019F0))]
        for name, text, mutate in cases:
            d = tempfile.mkdtemp(dir=tmp)
            base, blob, syms = elf_blob(build(text, d))
            try:
                verify(image(enc, dec, blob, mutate)[1], dec, syms, one, step=False, full=False)
            except AssertionError as e:
                print("  control %-30s rejected: %s" % (name, str(e)[:70]))
                continue
            sys.exit("FAIL control %s: verify accepted a bad build" % name)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return len(cases)


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if a != "--quick"]
    quick = "--quick" in sys.argv
    if len(args) not in (3, 4):
        sys.exit(__doc__)
    enc, dec = (open(p, "rb").read() for p in args[:2])
    base, blob, syms = elf_blob(args[2])
    assert base == SL_BASE, "blob not linked at 0x%X" % SL_BASE
    window_fact(dec)
    bad = bytearray(dec)
    struct.pack_into("<I", bad, 0x8029F8 - LOAD, 0xE281187E)
    try:
        window_fact(bad)
        sys.exit("FAIL control: window fact accepted a moved digest window")
    except AssertionError:
        pass
    print("fact OK: Canon's type-5 handler digests (0xF87F0000, 0x10000); moved-window control rejected")
    out, img, ks = image(enc, dec, blob)
    assert SL_BASE - LOAD + len(blob) <= len(enc), "blob ends beyond Canon's own FIR extent"
    n = cfw_fir.selfcheck(out, img, dec, ks, allowed=[(CB_POOL, CB_POOL + 4), (MSG7_JT, MSG7_JT + 4)])
    print("self-check OK: %d flasher bytes changed (words 0x%X, 0x%X only); FIR check -> error"
          " dialog path" % (n, CB_POOL, MSG7_JT))
    verify(img, dec, syms, roms()[:1] if quick else None)
    if not quick:
        nc = controls(enc, dec)
        print("controls: %d/%d mutated builds rejected" % (nc, nc))
    print("blob   %d B  sha256 %s" % (len(blob), hashlib.sha256(blob).hexdigest()))
    if len(args) == 4:
        open(args[3], "wb").write(out)
        print("wrote  %s  %d B  sha256 %s" % (args[3], len(out), hashlib.sha256(out).hexdigest()))
    print("RESULT: PASS (offline only; synthetic ROMs; no camera evidence)")
