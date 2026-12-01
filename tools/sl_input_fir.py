#!/usr/bin/env python3
"""sl_input_fir.py -- package Silver Lantern's input blob (payload/text, build_input.sh) into a
write-free FIR: the SL text container (sl_text_fir.py) plus one more flasher word.

Flasher changes (two literal words, nothing else):
  * 0x801C60 dialog draw callback 0x8019F0 -> sl_draw   (as sl_text_fir.py)
  * 0x80156C MPU key callback     0x805D7C -> sl_key    (registered at 0x801318 via 0x8B9CE0,
    called by the MPU dispatcher 0x8B99B8 for message classes 0xA0..0xBF as cb(code, param, 0))
The blob starts with the two target words (link_input.ld). sl_key calls Canon's 0x805D7C first,
so Canon's message flow is unchanged, then decodes, then invalidates + flushes the dialog.

Usage: sl_input_fir.py <30d00106.fir> <30d00106 decrypted> <sl_input.bin> <out 30D00107.FIR>

Offline verification (aborts on any failure):
  * cfw_fir.selfcheck: round trip, checksum, ModelID, flasher differs only in the two words,
    emulated FIR check takes the error (dialog) path;
  * oracle control: Canon's own message-7 relay (0x806420, message task) run in Unicorn yields
    the GUI events read in the disassembly (dial sign, counts, SET, ignored codes);
  * decode == oracle: for every param of 0xA6/0xA9/0xAA and edge params of all other codes
    0xA0..0xBF, the decoded UP/DOWN/SET counts on the LCD equal Canon's 0x80B/0x80D/0x812 counts;
    no code produces BACK while SL_KEY_MENU is unassigned;
  * each key call makes exactly: Canon's key callback (same args), show(dialog), flush; then a
    draw makes Canon's draw call pattern with the expected text; r4-r11/sp preserved; code
    confined to the blob + 6 Canon entry points; writes only stack + blob; no forbidden insns.
GPLv2. Part of Silver Lantern.
"""
import hashlib, struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cfw_fir import LOAD, u32, load, finish, selfcheck
import sl_text_fir as T
from sl_text_fir import CB_POOL, CANON_CB, SL_BASE, WIN, CTX, USER, FONT_H, FULL, FORBIDDEN

KEY_POOL, CANON_KEY = 0x80156C, 0x805D7C       # MPU key callback literal [RE]
SHOW, FLUSH = 0x88BAB0, 0x88F6D0               # window show/invalidate, GUI update [RE]
PRIMS = {**T.PRIMS, CANON_KEY: ("key", 3), SHOW: ("show", 1), FLUSH: ("flush", 0)}
STACK_TOP, STOP = T.STACK_TOP, T.STOP
EV = {0x80B: "U", 0x80D: "D", 0x812: "S"}      # Canon GUI events -> SL_BTN UP/DOWN/SET
RELAY, RELAY_END, GUI_POST, TIMESTAMP = 0x806420, 0x806544, 0x870084, 0x8C9964


def place(img, blob):
    """Patch both callback words; return the tail (padding + blob) to append after the index."""
    draw, key = struct.unpack_from("<II", blob)
    for a in (draw, key):
        assert SL_BASE + 8 <= a < SL_BASE + len(blob) and a % 4 == 0, "bad vector 0x%X" % a
    assert u32(img, KEY_POOL - LOAD) == CANON_KEY, "key callback literal moved"
    refs = [o for o in range(0x30, u32(img, 0x28), 4) if u32(img, o) == CANON_KEY]
    assert refs == [KEY_POOL - LOAD], "key callback 0x805D7C referenced elsewhere: %s" % refs
    tail = T.place(img, blob)                     # checks the draw literal, appends at SL_BASE
    struct.pack_into("<I", img, CB_POOL - LOAD, draw)
    struct.pack_into("<I", img, KEY_POOL - LOAD, key)
    return tail


class Emu:
    """One Unicorn instance holding the image, so state persists across key and draw calls.
    Canon entry points in PRIMS are stubs that record their arguments and clobber r1-r3/ip/flags.
    With `confine` = (lo, hi), code may only run in [lo, hi) or a stub and may only write the
    stack and [lo, hi)."""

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
            uc.reg_write(self.R[0], FONT_H if name == "font" else 0)
            uc.reg_write(A.UC_ARM_REG_PC, uc.reg_read(A.UC_ARM_REG_LR))
        elif self.confine:
            if self.confine[0] <= addr < self.confine[1]:
                self.seen.add(addr)
            elif addr != STOP:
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

    draw, key = struct.unpack_from("<II", img, SL_BASE - LOAD)
    assert u32(img, CB_POOL - LOAD) == draw and u32(img, KEY_POOL - LOAD) == key, "pointers"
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
        calls = emu.call(key, code, param, 0)
        assert calls == [("key", (code, param, 0)), ("show", (WIN,)), ("flush", ())], \
            "key 0x%02X,0x%02X: %r" % (code, param, calls)
        n += 1
        txt, _ = lines()
        now = counters(txt[1])
        want = {k: (prev[k] + sum(EV[e] == k for e in events)) & 0xFF for k in "UDS"}
        want["B"] = prev["B"]
        assert now == want, "key 0x%02X,0x%02X: decoded %r, Canon %r" % (code, param, now, events)
        assert txt[0] == b"KEYS M%02X RAW %02X%02X" % (n & 0xFF, code, param), txt[0]
        prev = now
    emu.check_insns()

    # A short sequence on a fresh instance: the full lines, as the operator will read them.
    emu = Emu(img, confine=(SL_BASE, LOAD + len(img)))
    for code, param in ((0xA9, 0x01), (0xA9, 0xFF), (0xAA, 0x02), (0xA6, 0x00)):
        emu.call(key, code, param, 0)
    txt, text = lines()
    assert txt == [b"KEYS M04 RAW A600", b"U01 D03 S01 B00", b"LAST SET N01"], txt
    font = T.Font(img)
    for _, (_, _, x, _, s, *_r) in text:
        assert len(s) <= T.COLS and all(ch in font.glyph for ch in s), "unrenderable %r" % s
        assert x + sum(font.bitmap(ch)[0] for ch in s) <= T.BOX_W, "line overflows: %r" % s
    return text, len(cases)


if __name__ == "__main__":
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    enc, dec, blob = (open(p, "rb").read() for p in sys.argv[1:4])
    img, ks = load(enc, dec)
    assert SL_BASE - LOAD + len(blob) <= len(enc), "blob ends beyond Canon's own FIR extent"
    out, img, ks = finish(img, ks, place(img, blob))
    n = selfcheck(out, img, dec, ks, allowed=[(CB_POOL, CB_POOL + 4), (KEY_POOL, KEY_POOL + 4)])
    text, ncases = verify(img, dec)
    open(sys.argv[4], "wb").write(out)
    T.preview(img, text, sys.argv[4] + ".preview.png")
    print("blob   %d B  sha256 %s" % (len(blob), hashlib.sha256(blob).hexdigest()))
    print("wrote  %s  %d B  sha256 %s" % (sys.argv[4], len(out), hashlib.sha256(out).hexdigest()))
    print("self-check OK: %d flasher bytes changed (words 0x%X, 0x%X only); FIR check -> error"
          " dialog path" % (n, CB_POOL, KEY_POOL))
    print("emulation OK: Canon relay oracle matches the RE; decode == Canon relay for %d key"
          " messages; key call = forward + show + flush; confined; glyphs fit" % ncases)
    for _, (_, _, x, y, s, *_r) in text:
        print("  (%3d,%3d) %s" % (x, y, s.decode()))
