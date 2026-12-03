#!/usr/bin/env python3
"""bootprobe_fir.py -- package and verify the read-only 30D bootloader fact probe.

The probe (payload/text/bootprobe.c, built by build_bootprobe.sh) is a client of the
hardware-verified SL text and SL input glue, packaged exactly like the SL input FIR
(sl_input_fir.place: the dialog draw-callback word and the message-task case-7 word, nothing
else). On the camera it reads only [0xF87F0000, 0xF8800000), the 64 KB Canon's own flasher
digests before it would rewrite the bootloader (0x8029D4), and shows the bootloader facts that
route B depends on in pages stepped with the Quick Control Dial. Method, page map and safety
case: docs/BOOTLOADER_PROBE_30D.md.

Usage:
  bootprobe_fir.py <30d00106.fir> <30d00106 decrypted> <bootprobe.bin> [<out 30D00107.FIR>]

Offline verification (aborts on any failure; there is no 30D bootloader image, so every ROM
used here is synthetic and says nothing about the camera):
  * cfw_fir.selfcheck: round trip, checksum, ModelID, flasher differs only in the two words,
    emulated FIR check takes the error (dialog) path;
  * control: Canon's own case-7 relay (0x806420) posts the GUI events read in its disassembly;
  * for five synthetic 64 KB ROMs the blob, run in Unicorn with the ROM mapped read-only at
    0xF87F0000 and nothing else mapped above RAM, reads nothing before the first key (the
    first draw precedes Canon's MPU handshake), then shows on every page exactly the lines of
    an independent host model (CRC-32 also equals zlib's); pages are reached through Canon's
    real MPU dispatcher and case 7, with wrap-around, multi-detent and SET/Main Dial cases;
  * hand-written facts of ROM A (marker offsets 0x2B/0x40, load base 0x800000, negative-offset
    ldr, both string bases) appear where a reader of the photos would look for them;
  * confinement: code only in the blob, Canon's case 7 and the stubbed GUI primitives; writes
    only the stack and the blob; no forbidden instruction; every glyph exists and fits;
  * negative controls: ten mutated builds must each be rejected.
GPLv2. Part of Silver Lantern.
"""
import hashlib, random, struct, sys, os, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cfw_fir
from cfw_fir import LOAD, u32
import sl_text_fir as T
from sl_text_fir import CB_POOL, SL_BASE, WIN, CTX, USER, FULL, STACK_TOP, STOP
from sl_input_fir import MSG7_JT, RELAY, RELAY_END, Emu, canon_relay, mpu_post, place

BL_BASE, BL_SIZE, MIRROR = 0xF87F0000, 0x10000, 0xFFFF0000
NEEDLES = (b"AUTOEXEC.BIN", b"EOS_DEVELOP", b"BOOTDISK", b".FIR")
KEYS = (0x00800000, 0x00810000, 0xF0000004, 0xF8000000, 0xF8000004)
PAGES = 5 + 3 * len(NEEDLES) + 3 * len(KEYS)
PRE = [b"00 F87F0000-F87FFFFF", b"SET OR DIAL: READ ROM", b"PROBE 1 PAGES %02X" % PAGES]
CW, CCW = (0xAA, 0x01), (0xAA, 0xFF)          # Quick Control Dial, one detent [EXEC] SL input


def window_fact(dec):
    """[RE] The probe's window is the one Canon's own flasher reads: the type-5 item handler
    0x8029D4 (called from the item driver at 0x8045E4) passes 0xF8000000 + 0x7F0000 and length
    0x10000 to its digest routine 0x801D28 before deciding to rewrite the bootloader."""
    bl = lambda at, to: 0xEB000000 | (((to - at - 8) >> 2) & 0xFFFFFF)
    w = lambda a: u32(dec, a - LOAD)
    assert w(0x8045E4) == bl(0x8045E4, 0x8029D4), "type-5 handler call moved"
    assert [w(a) for a in range(0x8029F4, 0x802A04, 4)] == [
        0xE3A0133E, 0xE281187F, 0xE3A02801, bl(0x802A00, 0x801D28)], \
        "Canon's bootloader digest window is not (0xF87F0000, 0x10000)"


# ---- independent host model of the page map (docs/BOOTLOADER_PROBE_30D.md section 4) ----

def ldr_lit(w, i):
    """Literal offset loaded by `ldr rX, [pc, #+-imm12]` at offset i, else None."""
    if (w & 0x0F7F0000) != 0x051F0000 or w >> 28 == 0xF:
        return None
    return i + 8 + (w & 0xFFF) if w & (1 << 23) else i + 8 - (w & 0xFFF)


def dp_imm(w):
    """Immediate operand of a data-processing instruction, else None."""
    if (w & 0x0E000000) != 0x02000000 or w >> 28 == 0xF:
        return None
    r, i = (w >> 7) & 0x1E, w & 0xFF
    return ((i >> r) | (i << (32 - r))) & 0xFFFFFFFF


def model(rom):
    """The probe's 32 pages for a 64 KB ROM, each a list of three lines (bytes)."""
    assert len(rom) == BL_SIZE
    W = struct.unpack("<%dI" % (BL_SIZE // 4), rom)
    hx = lambda v, d: b"-" * d if v is None else b"%0*X" % (d, v)
    cap = lambda n: min(n, 0xFF)

    def find_ldr(lit):
        if lit is None:
            return None
        return next((i for i in range(max(0, lit - 0x1007), min(lit + 0xFF7, BL_SIZE - 4) + 1)
                     if i % 4 == 0 and ldr_lit(W[i // 4], i) == lit), None)

    def window(use):
        if use is None:
            return [[b"----"] * 3] * 2
        s = min(max(use - 0x10, 0), BL_SIZE - 0x30)
        return [[b"%04X %08X %08X" % (o, W[o // 4], W[o // 4 + 1])
                 for o in range(s + 0x18 * p, s + 0x18 * p + 0x18, 8)] for p in (0, 1)]

    used = lambda b: len(b) - b.count(0xFF)
    pages = [[b"00 F87F0000-F87FFFFF", b"CRC %08X USED %05X" % (zlib.crc32(rom), used(rom)),
              b"PROBE 1 PAGES %02X" % PAGES]]
    sect = [used(rom[k * 0x2000:(k + 1) * 0x2000]) for k in range(8)]
    pages.append([b"01 USED PER 2000 BLOCK", b"%04X %04X %04X %04X" % tuple(sect[:4]),
                  b"%04X %04X %04X %04X" % tuple(sect[4:])])
    pages += [[b"%04X %08X %08X" % (o, W[o // 4], W[o // 4 + 1])
               for o in range(0x18 * p, 0x18 * p + 0x18, 8)] for p in range(3)]
    for n in NEEDLES:
        hits, o = [], rom.find(n)
        while o >= 0:
            hits.append(o)
            o = rom.find(n, o + 1)
        refs = [i for i in range(0, BL_SIZE, 4) if hits and W[i // 4] in (BL_BASE + hits[0], MIRROR + hits[0])]
        ldr = find_ldr(refs[0] if refs else None)
        pages.append([b"%02X %s" % (len(pages), n),
                      b"AT %s N%02X R%02X" % (hx(hits[0] if hits else None, 4), cap(len(hits)), cap(len(refs))),
                      b"REF %s LDR %s" % (hx(W[refs[0] // 4] if refs else None, 8), hx(ldr, 4))])
        pages += window(ldr)
    for k in KEYS:
        lit = [i for i in range(0, BL_SIZE, 4) if W[i // 4] == k]
        imm = [i for i in range(0, BL_SIZE, 4) if dp_imm(W[i // 4]) == k]
        uses = [u for u in (find_ldr(lit[0] if lit else None), imm[0] if imm else None) if u is not None]
        use = min(uses) if uses else None
        pages.append([b"%02X KEY %08X" % (len(pages), k),
                      b"W%02X %s I%02X %s" % (cap(len(lit)), hx(lit[0] if lit else None, 4),
                                              cap(len(imm)), hx(imm[0] if imm else None, 4)),
                      b"USE %s" % hx(use, 4)])
        pages += window(use)
    assert len(pages) == PAGES
    return pages


# ---- synthetic bootloader images (no 30D bootloader exists in any held file) ----

def rom_a():
    """Sibling-shaped, fully synthetic: vectors, the four strings, a marker check, an
    AUTOEXEC load, a negative-offset .FIR reference under the flash base, the flag reader and
    the main firmware's flag idiom. Returns (rom, hand-written expected lines)."""
    r = bytearray(b"\xff" * BL_SIZE)
    put = lambda o, *ws: struct.pack_into("<%dI" % len(ws), r, o, *ws)
    put(0x00, *[0xE59FF018] * 8)                                 # ldr pc, [pc, #0x18]
    put(0x20, *[0xFFFF0040 + 4 * i for i in range(8)])
    for o, s in ((0x8A00, b"AUTOEXEC.BIN\0"), (0x8A10, b"EOS_DEVELOP\0"),
                 (0x8A20, b"BOOTDISK\0"), (0x8A30, b"30D00107.FIR\0")):
        r[o:o + len(s)] = s
    put(0x1000, 0xE59F10F8, 0xE284002B, 0xE3A0200B, 0xEB000000,   # ldr r1,=EOS_DEVELOP; add r0,r4,#0x2B
        0xE59F10EC, 0xE2840040, 0xE3A02008)                      # ldr r1,=BOOTDISK;    add r0,r4,#0x40
    put(0x1100, 0xFFFF8A10, 0xFFFF8A20)
    put(0x2000, 0xE59F00F8, 0xE3A01502, 0xEB000000, 0xE1A0F001)  # ldr r0,=AUTOEXEC; mov r1,#0x800000
    put(0x2100, 0xFFFF8A00)
    put(0x3000, 0xF87F8A38)                                      # ".FIR" under the flash base
    put(0x3100, 0xE51F0108, 0xE3A01502)                          # ldr r0,[pc,#-0x108]
    put(0x4000, 0xE59F00F8, 0xE5900000, 0xE3700001)              # ldr r0,=0xF8000004; ldr; cmn #1
    put(0x4100, 0xF8000004)
    put(0x5000, 0xE3A0624F, 0xE2866302, 0xE3A0033E)              # mov #0xF0000004; add #0x8000000; mov #0xF8000000
    want = {0x08: [b"08 EOS_DEVELOP", b"AT 8A10 N01 R01", b"REF FFFF8A10 LDR 1000"],
            0x09: [b"0FF0 FFFFFFFF FFFFFFFF", b"0FF8 FFFFFFFF FFFFFFFF", b"1000 E59F10F8 E284002B"],
            0x0B: [b"0B BOOTDISK", b"AT 8A20 N01 R01", b"REF FFFF8A20 LDR 1010"],
            0x0C: [b"1000 E59F10F8 E284002B", b"1008 E3A0200B EB000000", b"1010 E59F10EC E2840040"],
            0x05: [b"05 AUTOEXEC.BIN", b"AT 8A00 N01 R01", b"REF FFFF8A00 LDR 2000"],
            0x06: [b"1FF0 FFFFFFFF FFFFFFFF", b"1FF8 FFFFFFFF FFFFFFFF", b"2000 E59F00F8 E3A01502"],
            0x0E: [b"0E .FIR", b"AT 8A38 N01 R01", b"REF F87F8A38 LDR 3100"],
            0x11: [b"11 KEY 00800000", b"W00 ---- I02 2004", b"USE 2004"],
            0x14: [b"14 KEY 00810000", b"W00 ---- I00 ----", b"USE ----"],
            0x15: [b"----"] * 3,
            0x17: [b"17 KEY F0000004", b"W00 ---- I01 5000", b"USE 5000"],
            0x1A: [b"1A KEY F8000000", b"W00 ---- I01 5008", b"USE 5008"],
            0x1D: [b"1D KEY F8000004", b"W01 4100 I00 ----", b"USE 4000"],
            0x02: [b"0000 E59FF018 E59FF018"] + [b"%04X E59FF018 E59FF018" % o for o in (8, 0x10)],
            0x04: [b"0030 FFFF0050 FFFF0054", b"0038 FFFF0058 FFFF005C", b"0040 FFFFFFFF FFFFFFFF"]}
    return bytes(r), want


def rom_d():
    """Edges: a string ending exactly at 0x10000, a truncated one, a reference with no ldr in
    reach, uses at both ends (window clamps), a 0x10000 'used' count elsewhere (rom_e)."""
    r = bytearray(b"\xff" * BL_SIZE)
    r[0xFFF0:] = b"EOS_DEVE" + b"BOOTDISK"
    struct.pack_into("<II", r, 0, 0xFFFFFFF8, 0xFFFFFFFF)        # BOOTDISK via the mirror, no ldr
    struct.pack_into("<I", r, 8, 0xE3A00881)                     # mov r0, #0x810000
    struct.pack_into("<I", r, 0xFFE0, 0xE3A01502)                # mov r1, #0x800000
    want = {0x08: [b"08 EOS_DEVELOP", b"AT ---- N00 R00", b"REF -------- LDR ----"],
            0x0B: [b"0B BOOTDISK", b"AT FFF8 N01 R01", b"REF FFFFFFF8 LDR ----"],
            0x12: [b"FFD0 FFFFFFFF FFFFFFFF", b"FFD8 FFFFFFFF FFFFFFFF", b"FFE0 E3A01502 FFFFFFFF"],
            0x15: [b"0000 FFFFFFF8 FFFFFFFF", b"0008 E3A00881 FFFFFFFF", b"0010 FFFFFFFF FFFFFFFF"]}
    return bytes(r), want


def roms():
    rnd = random.Random(30)
    a, d = rom_a(), rom_d()
    return [("A sibling-shaped", a[0], a[1]),
            ("B erased", b"\xff" * BL_SIZE, {0: [b"00 F87F0000-F87FFFFF", b"CRC %08X USED 00000"
                                                % zlib.crc32(b"\xff" * BL_SIZE), b"PROBE 1 PAGES 20"]}),
            ("C random", bytes(rnd.getrandbits(8) for _ in range(BL_SIZE)), {}),
            ("D edges", d[0], d[1]),
            ("E 16384 x .FIR", b".FIR" * (BL_SIZE // 4), {0x0E: [b"0E .FIR", b"AT 0000 NFF R00",
                                                               b"REF -------- LDR ----"]})]


# ---- emulation of the packaged blob ----

class ProbeEmu(Emu):
    """sl_input_fir.Emu with the ROM mapped read-only at 0xF87F0000. Nothing else is mapped
    above Canon's RAM, so a read of the 0xFFFF0000 mirror, MMIO or other flash faults."""

    def __init__(self, img, rom):
        from unicorn import UC_PROT_READ, UC_HOOK_MEM_READ
        super().__init__(img, confine=(SL_BASE, LOAD + len(img)))
        self.mu.mem_map(BL_BASE, BL_SIZE, UC_PROT_READ)
        self.mu.mem_write(BL_BASE, rom)
        self.rom_reads = 0
        self.mu.hook_add(UC_HOOK_MEM_READ, lambda *a: setattr(self, "rom_reads", self.rom_reads + 1),
                         begin=BL_BASE, end=BL_BASE + BL_SIZE - 1)

    def msg(self, entry, code, param):
        """Emu.msg with a budget for the first event's 64 KB scan."""
        A, mu = self.A, self.mu
        del self.calls[:]
        fp, m = STACK_TOP - 0x200, STACK_TOP - 0x300
        sp = fp - 0x40
        mu.mem_write(m, struct.pack("<III", 7, code, param))
        mu.mem_write(fp - 0x10, struct.pack("<I", m))
        mu.reg_write(A.UC_ARM_REG_R11, fp)
        mu.reg_write(A.UC_ARM_REG_SP, sp)
        mu.reg_write(A.UC_ARM_REG_LR, STOP)
        for k, r in enumerate(self.SAVED[:-1]):
            mu.reg_write(r, 0xCA4A0000 + k)
        mu.emu_start(entry, RELAY_END, count=60_000_000)
        assert not self.bad, "confinement violated: %s" % self.bad[:4]
        assert mu.reg_read(A.UC_ARM_REG_PC) == RELAY_END, "case 7 did not reach Canon's loop"
        assert mu.reg_read(A.UC_ARM_REG_R11) == fp and mu.reg_read(A.UC_ARM_REG_SP) == sp, \
            "case 7 did not keep the task frame"
        assert [mu.reg_read(r) for r in self.SAVED[:-1]] == [0xCA4A0000 + k for k in range(7)], \
            "case 7 did not preserve r4-r10"
        return list(self.calls)

    def lines(self):
        """One full draw; returns the three lines."""
        from unicorn import UcError
        A, mu = self.A, self.mu
        del self.calls[:]
        sp = STACK_TOP - 0x104
        mu.mem_write(sp, struct.pack("<II", FULL[2], FULL[3]))
        for r, v in zip(self.R, (WIN, USER) + FULL[:2]):
            mu.reg_write(r, v)
        mu.reg_write(A.UC_ARM_REG_SP, sp)
        mu.reg_write(A.UC_ARM_REG_LR, STOP)
        for k, r in enumerate(self.SAVED):
            mu.reg_write(r, 0xCA4A0000 + k)
        try:
            mu.emu_start(self.draw, STOP, count=200_000)
        except UcError as e:
            raise AssertionError("draw faulted at 0x%X: %s" % (mu.reg_read(A.UC_ARM_REG_PC), e))
        assert not self.bad, "confinement violated: %s" % self.bad[:4]
        assert mu.reg_read(A.UC_ARM_REG_PC) == STOP and mu.reg_read(A.UC_ARM_REG_SP) == sp, \
            "draw did not return cleanly"
        assert [mu.reg_read(r) for r in self.SAVED] == [0xCA4A0000 + k for k in range(8)], \
            "draw did not preserve r4-r11"
        text = [c for c in self.calls if c[0] == "text"]
        assert self.calls[:2] == [("box", (WIN,) + FULL + (USER,)), ("font", (0xC,))], self.calls[:2]
        assert [c[1][:4] for c in text] == [(WIN, CTX, 0x14, 0x14 + 0x32 * i) for i in range(3)], \
            "text positions: %r" % [c[1][:4] for c in text]
        self.shown.append(text)
        return [c[1][4] for c in text]

    def key(self, code, param):
        """A raw MPU key message through Canon's dispatcher, then the patched case 7."""
        from unicorn import UcError
        m = mpu_post(self.img, code, param)
        assert m == (7, code, param), "key 0x%02X,0x%02X reached the task as %r" % (code, param, m)
        try:
            calls = self.msg(self.msg7, code, param)
        except UcError as e:
            raise AssertionError("key handling faulted: %s" % e)
        assert calls[:2] == [("show", (WIN,)), ("flush", ())], "key 0x%02X: %r" % (code, calls[:3])


def verify(img, dec, cases=None):
    """All emulated checks for a built image; returns the page-0 text calls of ROM A."""
    known = {CW: [0x80D], CCW: [0x80B], (0xAA, 0x03): [0x80D] * 3, (0xAA, 0xFE): [0x80B] * 2,
             (0xA9, 0x01): [0x80D], (0xA6, 0x00): [0x812]}
    got = canon_relay(dec, list(known))
    assert got == list(known.values()), "control: Canon's relay disagrees with the RE: %r" % got
    draw, msg7 = struct.unpack_from("<II", img, SL_BASE - LOAD)
    assert u32(img, CB_POOL - LOAD) == draw and u32(img, MSG7_JT - LOAD) == msg7, \
        "flasher words do not point at the blob's entries"
    font, first = T.Font(img), None
    for name, rom, want in cases or roms():
        pages = model(rom)
        for p, lines in want.items():
            assert pages[p] == lines, "model, ROM %s page %02X: %r != hand %r" % (name, p, pages[p], lines)
        emu = ProbeEmu(img, rom)
        emu.draw, emu.msg7, emu.shown = draw, msg7, []
        got = emu.lines()
        assert got == PRE and emu.rom_reads == 0, \
            "ROM %s, first draw: %r, %d ROM reads before any key" % (name, got, emu.rom_reads)
        first_key = (0xA6, 0x00) if name.startswith("B") else CW   # any event starts the read
        seq = [(first_key, 0)] + [(CW, p) for p in range(1, PAGES)] + [(CW, 0), (CCW, PAGES - 1),
               ((0xAA, 0x03), 2), ((0xAA, 0xFE), 0), ((0xA6, 0x00), 0), ((0xA9, 0x01), 1)]
        for k, p in seq:
            emu.key(*k)
            got = emu.lines()
            assert got == pages[p], "ROM %s, after key %02X,%02X: shown %r, page %02X is %r" % (
                name, k[0], k[1], got, p, pages[p])
        assert emu.rom_reads > 0, "ROM %s: no ROM read counted (hook control)" % name
        emu.check_insns()
        for text in emu.shown:
            for _, (_, _, x, _, s, *_r) in text:
                assert len(s) <= T.COLS and all(ch in font.glyph for ch in s), "unrenderable %r" % s
                assert x + sum(font.bitmap(ch)[0] for ch in s) <= T.BOX_W, "overflows: %r" % s
        first = first or emu.shown[0]
        print("  ROM %-18s %d pages == host model; navigation, confinement, glyphs OK" % (name, PAGES))
    return first


# ---- packaging and negative controls ----

def image(enc, dec, blob, mutate=None):
    img, ks = cfw_fir.load(enc, dec)
    tail = bytearray(place(img, blob))
    if mutate:
        mutate(img, tail)
    return cfw_fir.finish(img, ks, bytes(tail))


def swap(old, new):
    """Mutator: replace one unique word-aligned run of words (space-separated hex) in the blob."""
    le = lambda ws: b"".join(bytes.fromhex(w)[::-1] for w in ws.split())
    o, n = le(old), le(new)

    def m(img, tail):
        hits = [i for i in range(0, len(tail) - 3, 4) if tail[i:i + len(o)] == o]
        assert len(hits) == 1, "pattern %s found %d times" % (old, len(hits))
        tail[hits[0]:hits[0] + len(n)] = n
    return m


def controls(enc, dec, blob):
    """Each mutated build must be rejected by verify() on ROM A alone."""
    one = [roms()[0]]
    mutants = [
        ("reads the 0xFFFF0000 mirror", swap("e281533e e285587f", "e2415801 e1a05005")),
        ("stores into the ROM window", swap("e5d50000 e200c0ff", "e5c50000 e200c0ff")),
        ("CRC polynomial 0x04C11DB7", swap("edb88320", "04c11db7")),
        ("ldr U bit ignored", swap("1083300e 0043300e", "e083300e e1a00000")),
        ("mirror base not tried for refs", swap("e24cc801", "e1a0c00e")),
        ("immediate rotation not doubled", swap("e1a013a3 e201101e", "e1a01423 e201101e")),
        ("dial DOWN ignored", swap("e3500001 1a000005", "e3500000 1a000005")),
        ("scan never runs", swap("ebfffee9", "e1a00000")),
        ("case-7 hook not patched", lambda img, t: struct.pack_into("<I", img, MSG7_JT - LOAD, RELAY)),
        ("Canon's draw callback kept", lambda img, t: struct.pack_into("<I", img, CB_POOL - LOAD, 0x8019F0)),
    ]
    for name, m in mutants:
        try:
            verify(image(enc, dec, blob, m)[1], dec, one)
        except AssertionError as e:
            print("  control %-32s rejected: %s" % (name, str(e)[:60]))
            continue
        sys.exit("FAIL control %s: verify accepted a bad build" % name)
    return len(mutants)


if __name__ == "__main__":
    if len(sys.argv) not in (4, 5):
        sys.exit(__doc__)
    enc, dec, blob = (open(p, "rb").read() for p in sys.argv[1:4])
    window_fact(dec)
    bad = bytearray(dec)
    struct.pack_into("<I", bad, 0x8029F8 - LOAD, 0xE281187E)         # control: 0xF87E0000
    try:
        window_fact(bad)
        sys.exit("FAIL control: window fact accepted a moved digest window")
    except AssertionError:
        pass
    print("fact OK: Canon's type-5 handler digests (0xF87F0000, 0x10000); moved-window control rejected")
    img, ks = cfw_fir.load(enc, dec)
    assert SL_BASE - LOAD + len(blob) <= len(enc), "blob ends beyond Canon's own FIR extent"
    out, img, ks = cfw_fir.finish(img, ks, place(img, blob))
    n = cfw_fir.selfcheck(out, img, dec, ks, allowed=[(CB_POOL, CB_POOL + 4), (MSG7_JT, MSG7_JT + 4)])
    print("self-check OK: %d flasher bytes changed (words 0x%X, 0x%X only); FIR check -> error"
          " dialog path" % (n, CB_POOL, MSG7_JT))
    text = verify(img, dec)
    nc = controls(enc, dec, blob)
    print("controls: %d/%d mutated builds rejected" % (nc, nc))
    print("blob   %d B  sha256 %s" % (len(blob), hashlib.sha256(blob).hexdigest()))
    if len(sys.argv) == 5:
        open(sys.argv[4], "wb").write(out)
        print("wrote  %s  %d B  sha256 %s" % (sys.argv[4], len(out), hashlib.sha256(out).hexdigest()))
    print("RESULT: PASS (offline only; synthetic ROMs; no camera evidence)")
