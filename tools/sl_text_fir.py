#!/usr/bin/env python3
"""sl_text_fir.py -- package Silver Lantern's text blob (payload/text) into a write-free FIR.

Same container as cfw_fir.py (the cfw-display-baseline): Canon's 1.0.6 flasher kept byte-exact
plus a deliberately failing data index, so the flasher takes its own error path and opens its
560x200 dialog box. The one flasher change is the box's draw-callback pointer (literal word
0x801C60, loaded at 0x801C10 and passed to window-create 0x88B6B8): it points at sl_draw in our
blob, appended after the data index at SL_BASE. The box then shows text that Silver Lantern
composes at run time. Canon's dialog strings are left untouched. See docs/SL_TEXT.md.

Usage: sl_text_fir.py <30d00106.fir> <30d00106 decrypted> <sl_text.bin> <out 30D00107.FIR>

Offline verification (runs on every build; aborts on any failure):
  * cfw_fir.selfcheck: round-trip, checksum, ModelID, flasher differs only in the 4-byte
    callback word, emulated FIR check takes the error (dialog) path;
  * control: Canon's own callback 0x8019F0 run in Unicorn against stubbed GUI primitives
    yields Canon's three strings at Canon's positions (validates the harness);
  * ours: the patched callback makes the *same* primitive calls (args, positions, font,
    window) with run-time text; a second draw shows a changed counter; r4-r11 and sp are
    preserved while the stubs clobber r1-r3/ip/flags as real code may; the code stays inside
    the blob + 3 Canon entry points and writes only its stack and its own variables;
  * every glyph exists in the flasher font, every line fits the box; a PNG preview of the box
    is rendered from the flasher's own font bitmaps.
GPLv2. Part of Silver Lantern.
"""
import hashlib, struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cfw_fir import LOAD, u32, load, finish, selfcheck

CB_POOL, CANON_CB = 0x801C60, 0x8019F0   # dialog draw-callback literal [RE]
SL_BASE = 0x904A00                       # payload/text/link.ld
WIN_VAR, CTX_VAR = 0x1C20, 0x1C24        # globals Canon's callback reads [RE]
PRIMS = {0x88BD24: ("box", 6), 0x874DE0: ("font", 1), 0x88BDB0: ("text", 8)}
FONT_RES = 0x8419B0                      # 'FNT' HCanonGothic, the flasher's only font [RE]
COLS, BOX_W, BOX_H = 23, 0x230, 0xC8
FORBIDDEN = {"ldrd", "strd", "mcr", "mrc", "mcr2", "mrc2", "svc", "swi", "cdp", "ldc", "stc"}

# Fake handles: the stubs only need distinct, recognisable values.
WIN, CTX, USER, FONT_H = 0x51000, 0x52000, 0x53000, 0x54000
STACK_TOP, STOP = 0xE0000, 0xF0000
FULL = (0, 0, BOX_W, BOX_H)


def place(img, blob):
    """Patch the callback word and return the tail (padding + blob) to append after the index."""
    data_off = u32(img, 0x28)
    assert u32(img, CB_POOL - LOAD) == CANON_CB, "dialog callback literal moved"
    refs = [o for o in range(0x30, data_off, 4) if u32(img, o) == CANON_CB]
    assert refs == [CB_POOL - LOAD], "callback 0x8019F0 referenced elsewhere: %s" % refs
    pad = SL_BASE - LOAD - (data_off + 0x18)
    assert 0 <= pad < 0x100, "SL_BASE does not follow the data index"
    struct.pack_into("<I", img, CB_POOL - LOAD, SL_BASE)
    return bytes(pad) + blob


def callback(img, cb, draws, confine=None, patch=None):
    """Run draw callback `cb` once per (x, y, w, h) in `draws`, in one Unicorn instance, with
    Canon's GUI primitives stubbed. Returns a list (one per draw) of recorded primitive calls.
    `confine` = (lo, hi): fail if code leaves [lo, hi) other than into a primitive, or writes
    outside the stack and [lo, hi). `patch`: {addr: bytes} written before running (tests)."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE
    from unicorn import arm_const as A
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
    R = [getattr(A, "UC_ARM_REG_R%d" % i) for i in range(4)]
    SAVED = [getattr(A, "UC_ARM_REG_R%d" % i) for i in range(4, 12)]   # AAPCS/APCS callee-saved
    UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC = A.UC_ARM_REG_SP, A.UC_ARM_REG_LR, A.UC_ARM_REG_PC
    mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    mu.ctl_set_cpu_model(A.UC_CPU_ARM_946)    # the camera's ARM946E-S core
    mu.mem_map(0, 0x100000)
    mu.mem_map(LOAD, (len(img) + 0xFFFF) & ~0xFFFF)
    mu.mem_write(LOAD, bytes(img))
    mu.mem_write(WIN_VAR, struct.pack("<II", WIN, CTX))
    for a, b in (patch or {}).items():
        mu.mem_write(a, b)
    calls, bad, seen = [], [], set()

    def cstr(a):
        s = bytes(mu.mem_read(a, 64))
        return s[:s.index(0)] if 0 in s else s

    def on_code(uc, addr, size, _):
        if addr in PRIMS:
            name, n = PRIMS[addr]
            sp = uc.reg_read(UC_ARM_REG_SP)
            args = [uc.reg_read(r) for r in R][:n]
            args += list(struct.unpack("<%dI" % (n - len(args)), uc.mem_read(sp, 4 * (n - len(args))))) if n > 4 else []
            if name == "text":
                args[4] = cstr(args[4])
            calls.append((name, tuple(args)))
            for r in R[1:] + [A.UC_ARM_REG_R12]:   # clobber what real Canon code may clobber
                uc.reg_write(r, 0xDEAD0000 | r)
            uc.reg_write(A.UC_ARM_REG_CPSR, uc.reg_read(A.UC_ARM_REG_CPSR) ^ 0xF0000000)
            uc.reg_write(R[0], FONT_H if name == "font" else 0)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        elif confine:
            if confine[0] <= addr < confine[1]:
                seen.add(addr)
            elif addr != STOP:
                bad.append("exec 0x%X" % addr)
                uc.emu_stop()

    def on_write(uc, access, addr, size, value, _):
        if not (STACK_TOP - 0x1000 <= addr < STACK_TOP or confine[0] <= addr < confine[1]):
            bad.append("write 0x%X" % addr)
            uc.emu_stop()

    mu.hook_add(UC_HOOK_CODE, on_code)
    if confine:
        mu.hook_add(UC_HOOK_MEM_WRITE, on_write)
    out = []
    for x, y, w, h in draws:
        del calls[:]
        sp = STACK_TOP - 0x104                 # old-APCS caller: sp only 4-byte aligned
        mu.mem_write(sp, struct.pack("<II", w, h))
        for r, v in zip(R, (WIN, USER, x, y)):
            mu.reg_write(r, v)
        mu.reg_write(UC_ARM_REG_SP, sp)
        mu.reg_write(UC_ARM_REG_LR, STOP)
        for k, r in enumerate(SAVED):
            mu.reg_write(r, 0xCA4A0000 + k)
        mu.emu_start(cb, STOP, count=200_000)
        assert not bad, "confinement violated: %s" % bad[:4]
        assert mu.reg_read(UC_ARM_REG_PC) == STOP, "callback did not return"
        assert mu.reg_read(UC_ARM_REG_SP) == sp, "callback did not restore sp"
        assert [mu.reg_read(r) for r in SAVED] == [0xCA4A0000 + k for k in range(8)], \
            "callback did not preserve r4-r11"
        out.append(list(calls))
    if confine:   # static check of every instruction actually executed in the blob
        md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
        for a in sorted(seen):
            i = next(md.disasm(bytes(img[a - LOAD:a - LOAD + 4]), a))
            assert i.mnemonic not in FORBIDDEN, "forbidden %s at 0x%X" % (i.mnemonic, a)
    return out


def expected_calls(x, y, w, h, lines):
    """The primitive calls Canon's callback makes for one draw, with `lines` as its text."""
    return [("box", (WIN, x, y, w, h, USER)), ("font", (0xC,))] + [
        ("text", (WIN, CTX, (x + 0x14) & 0xFFFFFFFF, (y + 0x14 + 0x32 * i) & 0xFFFFFFFF, s, FONT_H, 0, 0))
        for i, s in enumerate(lines)]


class Font:
    """The flasher's HCanonGothic: u32 code table at +0x24 (0x1A20 B), u32 offset table after
    it, then 70-byte glyph records (u16 w, h, advance, 4 B pad; 20 rows x 3 B, MSB first) [RE]."""
    def __init__(self, img):
        b = FONT_RES - LOAD
        assert img[b:b + 4] == b"FNT\0"
        n = u32(img, b + 0xC) // 4
        codes = struct.unpack_from("<%dI" % n, img, b + 0x24)
        offs = struct.unpack_from("<%dI" % n, img, b + 0x24 + 4 * n)
        base = b + 0x24 + 8 * n
        self.img, self.glyph = img, {c: base + o for c, o in zip(codes, offs)}

    def bitmap(self, ch):
        g = self.glyph[ch]
        w, h, adv = struct.unpack_from("<HHH", self.img, g)
        rows = [int.from_bytes(self.img[g + 10 + 3 * r:g + 13 + 3 * r], "big") for r in range(h)]
        return adv, [[(row >> (23 - c)) & 1 for c in range(w)] for row in rows]


def preview(img, text_calls, path):
    """Render the box interior (560x200) as the flasher's font would draw these calls."""
    from PIL import Image
    font, im = Font(img), Image.new("L", (BOX_W, BOX_H), 255)
    for _, (_, _, x, y, s, *_r) in text_calls:
        for ch in s:
            adv, bm = font.bitmap(ch)
            for r, row in enumerate(bm):
                for c, on in enumerate(row):
                    if on and x + c < BOX_W and y + r < BOX_H:
                        im.putpixel((x + c, y + r), 0)
            x += adv
    im.save(path)


def verify(img, dec):
    """All emulated/offline checks for a built image. Returns the full-draw text lines."""
    canon = callback(dec, CANON_CB, [FULL])[0]
    assert canon == expected_calls(*FULL, [b"Error with update file.", b"Please check the file",
                                           b"on CF card."]), "control: harness misreads Canon's callback"

    cb = u32(img, CB_POOL - LOAD)
    lo, hi = SL_BASE, len(img) + LOAD
    part = (0x10, 0x20, 0x40, 0x30)
    ver = bytes(img[0x10:0x17]).split(b"\0")[0]
    model = b"ID %08X V %s" % (u32(img, 0), ver)
    runs = callback(img, cb, [FULL, FULL, part], confine=(lo, hi))
    for k, (draw, d) in enumerate(zip(runs, [FULL, FULL, part])):
        want = [b"SILVER LANTERN", model, b"N%02X %03X,%03X %03Xx%03X" % ((k + 1,) + d)]
        assert draw == expected_calls(*d, want), "draw %d: %r" % (k, draw)

    # Fault injection on a copy: point line 0 at a long string with non-printable bytes.
    s0 = SL_BASE + bytes(img[SL_BASE - LOAD:]).index(b"SILVER LANTERN\0")
    pool = [a for a in range(SL_BASE, hi, 4) if u32(img, a - LOAD) == s0]
    assert len(pool) == 1, "line-0 literal not unique"
    evil = b"\x01ABCDEFGHIJ\xffKLMNOPQRSTUVWXYZ0123456789\0"
    got = callback(img, cb, [FULL], confine=(lo, hi), patch={pool[0]: struct.pack("<I", 0x8000),
                                                             0x8000: evil})[0]
    assert got[2][1][4] == b"?ABCDEFGHIJ?KLMNOPQRSTU", "sanitizer: %r" % (got[2][1][4],)

    font = Font(img)
    text = [c for c in runs[0] if c[0] == "text"]
    for _, (_, _, x, _, s, *_r) in text:
        assert len(s) <= COLS and all(ch in font.glyph for ch in s), "unrenderable %r" % s
        assert x + sum(font.bitmap(ch)[0] for ch in s) <= BOX_W, "line overflows the box: %r" % s
    return text


if __name__ == "__main__":
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    enc, dec, blob = (open(p, "rb").read() for p in sys.argv[1:4])
    img, ks = load(enc, dec)
    assert SL_BASE - LOAD + len(blob) <= len(enc), "blob ends beyond Canon's own FIR extent"
    out, img, ks = finish(img, ks, place(img, blob))
    n = selfcheck(out, img, dec, ks, allowed=[(CB_POOL, CB_POOL + 4)])
    text = verify(img, dec)
    open(sys.argv[4], "wb").write(out)
    preview(img, text, sys.argv[4] + ".preview.png")
    print("blob   %d B  sha256 %s" % (len(blob), hashlib.sha256(blob).hexdigest()))
    print("wrote  %s  %d B  sha256 %s" % (sys.argv[4], len(out), hashlib.sha256(out).hexdigest()))
    print("self-check OK: %d flasher bytes changed (callback word 0x%X -> 0x%X only);"
          " FIR check -> error dialog path" % (n, CB_POOL, SL_BASE))
    print("emulation OK: Canon control matches; SL callback = Canon's call pattern with run-time"
          " text; counter advances; confined; sanitizer cuts/replaces; glyphs+width fit")
    for _, (_, _, x, y, s, *_r) in text:
        print("  (%3d,%3d) %s" % (x, y, s.decode()))
