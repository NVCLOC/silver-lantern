#!/usr/bin/env python3
"""verify_native_gui.py -- normal-operation GUI services on the EOS 30D 1.0.6.

Companion to tools/verify_native_display.py (which covers the *flasher* GUI).  This tool
re-derives, from Canon's MAIN_FIRMWARE (normal-boot application), the display-context,
palette and ownership facts that docs/handover/NATIVE_GUI_NORMAL.md relies on, and exercises
the real code under Unicorn:

  structural (Capstone, real image)
    S1  GCTX check: magic *0x5C18, lock ctx+0x14, taskIdSelf-free (it only validates/locks)
    S2  gui_redraw: sets *GUI_WIN/*GUI_TASK, clip_set/clip_restore, indirect callback
        ldr pc,[win+0x20], clears both globals to 7
    S3  box_fill: *GUI_TASK/*GUI_WIN guard, ctx from *0x5C34, window-origin translation,
        BL low_box_fill
    S4  fast fill: half-stride, ctx+0x10 buffer, mla row addressing, palette copy,
        colour&0xF table index
    S5  clip_set / clip_restore: ctx clip fields +0x1C..+0x28, bounds ctx+8/+0xC
    S6  low_box_fill: GUI_FLAG *0x5C2C, clip_intersect
    S7  palette: SetYUVPaletteToDisplayDevice / SetRGBPaletteToDisplayDevice copy 0x40 B
        and reference the 16-entry tables 0x1B908 (YUV) / 0x1B948 (RGB)
    S8  negative control: the GCTX check is not a guarded draw primitive

  emulated (Unicorn, real firmware code)
    E1  gui_redraw dispatch: window-local callback coordinates, clip set for the callback,
        clip restored and GUI_WIN/GUI_TASK cleared to 7 on return
    E2  context loss: the same box_fill that worked inside the callback returns 0xD with no
        low fill after it (and does work again when the globals are restored)
    E3  box_fill: window-local -> absolute translation, and refusal on a wrong task/window
    E4  clip_intersect: inside/partial/outside, with a mutation control
    E5  fast fill: row pitch stride>>1, even=low/odd=high nibble, rect placement
    E6  fast fill: odd-edge nibble read-modify-write
    E7  fast fill: the 16-entry table is indexed by colour&0xF (index 5 vs 3 differ)
    E8  fast fill: writing past the buffer faults on a guard page; in-bounds does not
    E9  SetRGBPaletteToDisplayDevice: real RGB -> YUV conversion (black/white/red/green/blue)
    E10 SetYUVPaletteToDisplayDevice: real YUV -> RGB projection back to the RGB table

Every positive has a mutation control (S*) or a paired negative (E*).  Exit status is
non-zero if a check fails or a control is accepted.  Missing capstone/unicorn is a hard
failure, not a skip.

Usage: python3 tools/verify_native_gui.py [<item1_MAIN_FIRMWARE.bin>]
Needs unicorn 2.x and capstone 5.x.  GPLv2.  Part of Silver Lantern.
"""
from __future__ import annotations

import os
import struct
import sys

ROM = 0xFF810000

# GUI globals in normal-operation low RAM (literal-pool values in MAIN_FIRMWARE).
GUI_MAGIC   = 0x00005C18   # *GUI_MAGIC = expected ctx[0] magic
GUI_FLAG    = 0x00005C2C   # *GUI_FLAG  = subsample/halving flag (low_box_fill)
GUI_CTX_PTR = 0x00005C34   # *GUI_CTX_PTR = current graphics context pointer
GUI_WIN     = 0x00005C58   # *GUI_WIN  = window being drawn (7 when idle)
GUI_TASK    = 0x00005C5C   # *GUI_TASK = GUI task id (7 when idle)
GUI_COLOR_MAGIC = 0x00005C78

# Function addresses (normal-operation MAIN_FIRMWARE, ROM base 0xFF810000).
TASK_ID_SELF   = 0xFFB1794C
LOCK_ACQUIRE   = 0xFFB16944
LOCK_RELEASE   = 0xFFB16B44
MEMCPY         = 0xFFB4CA08
GCTX_CHECK     = 0xFF92923C
GCTX_RELEASE   = 0xFF929288
DIMS_VALIDATE  = 0xFF929298
CLIP_SET       = 0xFF928A3C
CLIP_RESTORE   = 0xFF928AE0
CLIP_INTERSECT = 0xFF929654
LOW_BOX_FILL   = 0xFF926070
FAST_FILL      = 0xFF926CB0
PAL_COPY       = 0xFFA11E7C
BOX_FILL       = 0xFF9303A4
GUI_REDRAW     = 0xFF9309BC
YUV_PAL_SET    = 0xFFA1173C
RGB_PAL_SET    = 0xFFA119B0
COLOR_BUILD    = 0xFFA112F8
LOG_PRINT      = 0xFFB1F4C0

YUV_TABLE = 0x0001B908   # 16 x 4 B {flag,Y,U,V} working palette
RGB_TABLE = 0x0001B948   # 16 x 4 B {flag,R,G,B}
DEVICE_PRESENT = 0x00008A8C

LOW_RAM_BASE, LOW_RAM_SIZE = 0x00000000, 0x00200000
RET = 0x001FF000

CTX = 0x00100000
FB  = 0x01000000          # separate mapping so a guard page can follow it
WIN = 0x00120000
CB  = 0x00130000
SCRATCH = 0x00140000

# Packed LCD geometry of the normal-operation GUI context [RE]/[EMU].
LCD_W, LCD_H, LCD_STRIDE = 320, 240, 320

FORBIDDEN = {"ldrd", "strd", "mcr", "mrc", "mcr2", "mrc2", "svc", "swi", "cdp", "ldc", "stc"}


class CheckFailure(AssertionError):
    pass


# --------------------------------------------------------------------------- image helpers

def u32(img, addr):
    off = addr - ROM
    if off < 0 or off + 4 > len(img):
        raise CheckFailure(f"address outside image: 0x{addr:08X}")
    return struct.unpack_from("<I", img, off)[0]


def disassemble(img, addr, n=64):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
    md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
    off = addr - ROM
    return list(md.disasm(img[off:off + n * 4], addr))


def bl_target(i):
    if i.mnemonic != "bl":
        return None
    try:
        return int(i.op_str.lstrip("#"), 16)
    except ValueError:
        return None


def pc_literal(i):
    """Return the address of a PC-relative literal loaded by this instruction."""
    if not i.mnemonic.startswith("ldr") or "[pc" not in i.op_str:
        return None
    try:
        part = i.op_str.split("#")[-1].rstrip("]")
        neg = part.startswith("-")
        imm = int(part.lstrip("-"), 0)
        return i.address + 8 + (-imm if neg else imm)
    except Exception:
        return None


def literals(img, addr, n=80):
    vals = []
    for i in disassemble(img, addr, n):
        t = pc_literal(i)
        if t is not None and ROM <= t < ROM + len(img):
            vals.append(u32(img, t))
    return vals


def bls(img, addr, n=120):
    out = []
    for i in disassemble(img, addr, n):
        t = bl_target(i)
        if t is not None:
            out.append(t)
    return out


def source_has(img, addr, n, text):
    for i in disassemble(img, addr, n):
        if (i.mnemonic + " " + i.op_str).replace(" ", "") == text.replace(" ", ""):
            return True
    return False


def cstring(img, addr, limit=96):
    off = addr - ROM
    if off < 0 or off >= len(img):
        return None
    end = img.find(b"\0", off, off + limit)
    if end < 0:
        return None
    try:
        return img[off:end].decode("latin1")
    except Exception:
        return None


# --------------------------------------------------------------------------- structural checks

def s1_gctx(img):
    if GUI_MAGIC not in literals(img, GCTX_CHECK, 30):
        raise CheckFailure("GCTX_CHECK does not reference the GUI magic global 0x5C18")
    if not source_has(img, GCTX_CHECK, 20, "ldr r0, [lr, #0x14]"):
        raise CheckFailure("GCTX_CHECK does not load the ctx lock at +0x14")
    if LOCK_ACQUIRE not in bls(img, GCTX_CHECK, 20):
        raise CheckFailure("GCTX_CHECK does not acquire the ctx lock")


def s2_gui_redraw(img):
    got = bls(img, GUI_REDRAW, 90)
    for need, name in ((TASK_ID_SELF, "taskIdSelf"), (CLIP_SET, "clip_set"),
                       (CLIP_RESTORE, "clip_restore")):
        if need not in got:
            raise CheckFailure(f"gui_redraw does not call {name}")
    if not source_has(img, GUI_REDRAW, 90, "ldr pc, [r7, #0x20]"):
        raise CheckFailure("gui_redraw has no indirect callback at win+0x20")
    lits = literals(img, GUI_REDRAW, 90)
    if GUI_WIN not in lits or GUI_TASK not in lits:
        raise CheckFailure("gui_redraw does not reference both GUI_WIN and GUI_TASK")
    if not source_has(img, GUI_REDRAW, 90, "mov r3, #7"):
        raise CheckFailure("gui_redraw does not clear the context globals to 7")


def s3_box_fill(img):
    lits = literals(img, BOX_FILL, 30)
    for need, name in ((GUI_WIN, "GUI_WIN"), (GUI_TASK, "GUI_TASK"), (GUI_CTX_PTR, "GUI_CTX_PTR")):
        if need not in lits:
            raise CheckFailure(f"box_fill does not reference {name}")
    got = bls(img, BOX_FILL, 30)
    if TASK_ID_SELF not in got or LOW_BOX_FILL not in got:
        raise CheckFailure("box_fill must call taskIdSelf and low_box_fill")
    if not source_has(img, BOX_FILL, 30, "add r1, r4, #0x10"):
        raise CheckFailure("box_fill does not translate by the window origin")


def s4_fast_fill(img):
    if PAL_COPY not in bls(img, FAST_FILL, 160):
        raise CheckFailure("fast fill does not copy the 16-entry palette")
    if not source_has(img, FAST_FILL, 40, "and r3, sl, #0xf"):
        raise CheckFailure("fast fill does not use colour&0xF as the palette index")
    if not source_has(img, FAST_FILL, 60, "ldrb r2, [r4, r3, lsl #2]"):
        raise CheckFailure("fast fill does not read the palette entry at index*4")
    for text, what in (("ldr r1, [r0, #4]", "ctx stride"),
                       ("ldr r3, [r0, #0x10]", "ctx buffer"),
                       ("lsr r8, r1, #1", "half stride"),
                       ("mla r0, r8, r0, r3", "row addressing")):
        if not source_has(img, FAST_FILL, 160, text):
            raise CheckFailure(f"fast fill missing {what}")


def s5_clip(img):
    set_stores = [i.op_str.replace(" ", "") for i in disassemble(img, CLIP_SET, 40) if i.mnemonic == "str"]
    for off in ("#0x1c", "#0x20", "#0x24", "#0x28"):
        if not any(off in s for s in set_stores):
            raise CheckFailure(f"clip_set does not store {off}")
    res_stores = [i.op_str.replace(" ", "") for i in disassemble(img, CLIP_RESTORE, 20) if i.mnemonic == "str"]
    for off in ("#0x1c", "#0x20", "#0x24", "#0x28"):
        if not any(off in s for s in res_stores):
            raise CheckFailure(f"clip_restore does not reset {off}")
    if not source_has(img, CLIP_SET, 30, "ldr r2, [r5, #8]") or \
            not source_has(img, CLIP_SET, 30, "ldr r1, [r5, #0xc]"):
        raise CheckFailure("clip_set does not clamp to the ctx width/height")


def s6_low_box(img):
    if GUI_FLAG not in literals(img, LOW_BOX_FILL, 20):
        raise CheckFailure("low_box_fill does not reference GUI_FLAG 0x5C2C")
    if CLIP_INTERSECT not in bls(img, LOW_BOX_FILL, 80):
        raise CheckFailure("low_box_fill does not clip through clip_intersect")


def s7_palette(img):
    for fn, table, name in ((YUV_PAL_SET, YUV_TABLE, "YUV"), (RGB_PAL_SET, RGB_TABLE, "RGB")):
        got = bls(img, fn, 40)
        if MEMCPY not in got:
            raise CheckFailure(f"Set{name}PaletteToDisplayDevice does not copy 0x40 bytes")
        if not source_has(img, fn, 20, "mov r2, #0x40"):
            raise CheckFailure(f"Set{name}PaletteToDisplayDevice does not use a 64-byte palette")
        if table not in literals(img, fn, 60):
            raise CheckFailure(f"Set{name}PaletteToDisplayDevice does not reference 0x{table:05X}")
    strings = []
    for a in range(YUV_PAL_SET - 0x400, RGB_PAL_SET + 0x200, 4):
        s = cstring(img, a)
        if s and "BmpDDev" in s:
            strings.append(s)
    if not any("SetYUVPalette" in s for s in strings):
        raise CheckFailure("SetYUVPaletteToDisplayDevice string not found")
    if not any("SetRGBPalette" in s for s in strings):
        raise CheckFailure("SetRGBPaletteToDisplayDevice string not found")


def s8_negative(img):
    lits = literals(img, GCTX_CHECK, 30)
    if GUI_WIN in lits or GUI_TASK in lits:
        raise CheckFailure("GCTX_CHECK wrongly looks like a guarded primitive")


def s9_forbidden(img):
    for addr, name in ((GCTX_CHECK, "gctx_check"), (BOX_FILL, "box_fill"),
                       (FAST_FILL, "fast_fill"), (GUI_REDRAW, "gui_redraw")):
        for i in disassemble(img, addr, 160):
            if i.mnemonic in FORBIDDEN:
                raise CheckFailure(f"forbidden {i.mnemonic} in {name} at 0x{i.address:08X}")


STRUCTURAL = [("S1", "GCTX check: magic/lock", s1_gctx),
              ("S2", "gui_redraw sets/clears context, clips, dispatches", s2_gui_redraw),
              ("S3", "box_fill guard + origin translation", s3_box_fill),
              ("S4", "fast fill packed addressing + palette index", s4_fast_fill),
              ("S5", "clip_set/clip_restore ctx fields", s5_clip),
              ("S6", "low_box_fill flag + clip", s6_low_box),
              ("S7", "YUV/RGB palette setters, 16 x 4 B", s7_palette),
              ("S8", "negative: GCTX is not guarded", s8_negative),
              ("S9", "no forbidden instructions", s9_forbidden)]


# --------------------------------------------------------------------------- emulation

class Machine:
    def __init__(self, img, guard_after_fb=False):
        from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
        from unicorn.arm_const import UC_CPU_ARM_946
        self.u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        self.u.ctl_set_cpu_model(UC_CPU_ARM_946)
        self.u.mem_map(LOW_RAM_BASE, LOW_RAM_SIZE)   # includes the stack at the top
        size = (max(len(img), 0x400000) + 0xFFF) & ~0xFFF
        self.u.mem_map(ROM, size)
        self.u.mem_write(ROM, img)
        # A guard page follows the framebuffer mapping: one page in the fault test,
        # 64 KB (well past the 38 400 B LCD) for the ordinary checks.
        self.fb_size = 0x1000 if guard_after_fb else 0x10000
        self.u.mem_map(FB, self.fb_size)
        self.stubs = {}
        self.seen = []
        self.executed = set()
        self._install()

    def _install(self):
        from unicorn import UC_HOOK_CODE
        from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_R0

        def hook(uc, addr, size, _):
            self.executed.add(addr)
            if addr == RET:
                uc.emu_stop()
                return
            f = self.stubs.get(addr)
            if f is not None:
                self.seen.append(addr)
                r = f(self)
                uc.reg_write(UC_ARM_REG_R0, (r if r is not None else 0) & 0xFFFFFFFF)
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        self.u.hook_add(UC_HOOK_CODE, hook)

    def wr(self, addr, val):
        self.u.mem_write(addr, struct.pack("<I", val & 0xFFFFFFFF))

    def rd(self, addr):
        return struct.unpack("<I", self.u.mem_read(addr, 4))[0]

    def call(self, entry, args=(), stack=(), count=200000):
        from unicorn import UC_ARCH_ARM
        from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3
        from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_LR
        sp = 0x001F0000    # inside LOW_RAM, below RET
        for i, v in enumerate(stack):
            self.wr(sp + i * 4, v)
        for r, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
            self.u.reg_write(r, v & 0xFFFFFFFF)
        self.u.reg_write(UC_ARM_REG_SP, sp)
        self.u.reg_write(UC_ARM_REG_LR, RET)
        self.u.emu_start(entry, 0, count=count)
        return self.u.reg_read(UC_ARM_REG_R0)


def base_machine(img, **kw):
    """Machine with the normal-operation GUI globals, a 320x240 4bpp context and window."""
    m = Machine(img, **kw)
    m.u.mem_write(FB, b"\x00" * m.fb_size)
    m.wr(GUI_MAGIC, 0x12345678)
    m.wr(GUI_FLAG, 0)
    m.wr(GUI_CTX_PTR, CTX)
    m.wr(CTX, 0x12345678)
    m.wr(CTX + 4, LCD_STRIDE)
    m.wr(CTX + 8, LCD_W)
    m.wr(CTX + 0xC, LCD_H)
    m.wr(CTX + 0x10, FB)
    m.wr(CTX + 0x14, 0)
    m.wr(CTX + 0x1C, 0)
    m.wr(CTX + 0x20, 0)
    m.wr(CTX + 0x24, LCD_W)
    m.wr(CTX + 0x28, LCD_H)
    m.wr(WIN + 0x10, 20)
    m.wr(WIN + 0x14, 10)
    m.wr(WIN + 0x18, 100)
    m.wr(WIN + 0x1C, 80)
    m.wr(WIN + 0x20, CB)
    m.wr(WIN + 0x24, 0xDEAD)
    # a real return instruction at the callback address
    m.wr(CB, 0xE12FFF1E)  # bx lr
    m.stubs[TASK_ID_SELF] = lambda mm: 0x99
    m.stubs[LOCK_ACQUIRE] = lambda mm: 0
    m.stubs[LOCK_RELEASE] = lambda mm: 0
    for i in range(16):
        m.u.mem_write(YUV_TABLE + i * 4, b"\x01\x00\x00\x00")
    return m


def e1_redraw(img):
    m = base_machine(img)
    seen = []
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_SP

    def cb(uc, addr, size, _):
        sp = uc.reg_read(UC_ARM_REG_SP)
        seen.append((uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1),
                     uc.reg_read(UC_ARM_REG_R2), uc.reg_read(UC_ARM_REG_R3),
                     m.rd(sp), m.rd(sp + 4), [m.rd(CTX + k) for k in (0x1C, 0x20, 0x24, 0x28)],
                     m.rd(GUI_WIN), m.rd(GUI_TASK)))
    m.u.hook_add(UC_HOOK_CODE, cb, begin=CB, end=CB)
    r = m.call(GUI_REDRAW, (WIN, 30, 20, 50), (15,))
    if not seen:
        raise CheckFailure("gui_redraw did not invoke the window callback")
    win, user, x, y, w, h, clip, cur_win, cur_task = seen[0]
    if (win, user, x, y, w, h) != (WIN, 0xDEAD, 10, 10, 50, 15):
        raise CheckFailure(f"callback args not window-local: {(win, user, x, y, w, h)}")
    if clip != [30, 20, 50, 15]:
        raise CheckFailure(f"callback clip is not the redraw rect: {clip}")
    if cur_win != WIN or cur_task != 0x99:
        raise CheckFailure(f"gui_redraw did not publish the draw context: {cur_win:#x},{cur_task:#x}")
    if m.rd(GUI_WIN) != 7 or m.rd(GUI_TASK) != 7:
        raise CheckFailure("gui_redraw did not clear GUI_WIN/GUI_TASK to 7 after the callback")
    if [m.rd(CTX + k) for k in (0x1C, 0x20, 0x24, 0x28)] != [0, 0, LCD_W, LCD_H]:
        raise CheckFailure("gui_redraw did not restore the full clip")
    if r != 0:
        raise CheckFailure(f"gui_redraw returned {r:#x}")


def e2_context_loss(img):
    m = base_machine(img)
    calls = []
    m.stubs[LOW_BOX_FILL] = lambda mm: (calls.append(mm.rd(WIN)), 0)[1]
    # inside the callback contract: globals set
    m.wr(GUI_WIN, WIN)
    m.wr(GUI_TASK, 0x99)
    if m.call(BOX_FILL, (WIN, 3, 4, 10), (20, 0xCC)) != 0 or len(calls) != 1:
        raise CheckFailure("box_fill did not draw while the context was current")
    # after gui_redraw returns, the globals are 7: the same call must refuse
    m.wr(GUI_WIN, 7)
    m.wr(GUI_TASK, 7)
    before = len(calls)
    if m.call(BOX_FILL, (WIN, 3, 4, 10), (20, 0xCC)) != 0xD or len(calls) != before:
        raise CheckFailure("box_fill drew after the draw context was lost")
    # control: restoring the context makes the identical call work again
    m.wr(GUI_WIN, WIN)
    m.wr(GUI_TASK, 0x99)
    if m.call(BOX_FILL, (WIN, 3, 4, 10), (20, 0xCC)) != 0 or len(calls) != before + 1:
        raise CheckFailure("context-loss control did not restore drawing")


def e3_box_translation(img):
    m = base_machine(img)
    got = []
    # record real arguments in a wrapper
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_SP
    def low(mm):
        sp = mm.u.reg_read(UC_ARM_REG_SP)
        got.append((mm.u.reg_read(UC_ARM_REG_R0), mm.u.reg_read(UC_ARM_REG_R1),
                    mm.u.reg_read(UC_ARM_REG_R2), mm.u.reg_read(UC_ARM_REG_R3),
                    mm.rd(sp), mm.rd(sp + 4)))
        return 0
    m.stubs[LOW_BOX_FILL] = low
    m.wr(GUI_WIN, WIN)
    m.wr(GUI_TASK, 0x99)
    if m.call(BOX_FILL, (WIN, 3, 4, 10), (20, 0xCC)) != 0 or len(got) != 1:
        raise CheckFailure("box_fill refused a valid context")
    ctx, x, y, w, h, color = got[0]
    if (ctx, x, y, w, h, color) != (CTX, 23, 14, 10, 20, 0xCC):
        raise CheckFailure(f"box_fill did not translate to absolute coords: {got[0]}")
    # wrong task and wrong window each refuse without reaching the low fill
    m.wr(GUI_TASK, 0x77)
    if m.call(BOX_FILL, (WIN, 3, 4, 10), (20, 0xCC)) != 0xD or len(got) != 1:
        raise CheckFailure("box_fill ignored a wrong GUI task")
    m.wr(GUI_TASK, 0x99)
    m.wr(GUI_WIN, 0x1234)
    if m.call(BOX_FILL, (WIN, 3, 4, 10), (20, 0xCC)) != 0xD or len(got) != 1:
        raise CheckFailure("box_fill ignored a wrong current window")


def _clip(m, rect, clip):
    m.wr(CTX + 0x1C, clip[0]); m.wr(CTX + 0x20, clip[1])
    m.wr(CTX + 0x24, clip[2]); m.wr(CTX + 0x28, clip[3])
    for i, v in enumerate(rect):
        m.wr(SCRATCH + i * 4, v)
    r = m.call(CLIP_INTERSECT, (CTX, SCRATCH, SCRATCH + 4, SCRATCH + 8), (SCRATCH + 12,))
    return r, [m.rd(SCRATCH + i * 4) for i in range(4)]


def e4_clip_intersect(img):
    m = base_machine(img)
    clip = (0, 0, 100, 50)
    cases = [((10, 10, 20, 20), 0, [10, 10, 20, 20]),
             ((-10, 10, 20, 20), 0, [0, 10, 10, 20]),
             ((90, 40, 20, 20), 0, [90, 40, 10, 10]),
             ((200, 0, 10, 10), 1, [200, 0, 10, 10])]
    for rect, want_r, want_rect in cases:
        r, got = _clip(m, rect, clip)
        if r != want_r or got != want_rect:
            raise CheckFailure(f"clip_intersect {rect}: got {r},{got} want {want_r},{want_rect}")
    # mutation control: a wider clip changes the same partial rect
    r, got = _clip(m, (90, 40, 20, 20), (0, 0, 200, 100))
    if r != 0 or got != [90, 40, 20, 20]:
        raise CheckFailure("clip mutation control did not widen the intersection")


def _fill(m, x, y, w, h, color):
    return m.call(FAST_FILL, (CTX, x, y, w), (h, color))


def e5_fill_geometry(img):
    m = base_machine(img)
    m.u.mem_write(FB, b"\x00" * 0x10000)
    m.u.mem_write(YUV_TABLE, b"\x01\x00\x00\x00" * 16)
    _fill(m, 2, 1, 4, 2, 0xA5)
    row = FB + (LCD_STRIDE >> 1) * 1
    if m.u.mem_read(row, 6) != bytes([0x00, 0xA5, 0xA5, 0x00, 0x00, 0x00]):
        raise CheckFailure("fast fill did not use buf+(x>>1)+y*(stride>>1)")
    if m.u.mem_read(row + (LCD_STRIDE >> 1), 4) != bytes([0x00, 0xA5, 0xA5, 0x00]):
        raise CheckFailure("fast fill did not fill the second row")
    if m.u.mem_read(FB, 4) != b"\x00" * 4:
        raise CheckFailure("fast fill wrote above the requested rectangle")
    # stride mutation: a different stride moves the row, proving stride>>1 is the pitch
    m.u.mem_write(FB, b"\x00" * 0x10000)
    m.wr(CTX + 4, 336)
    _fill(m, 2, 1, 4, 1, 0xA5)
    if m.u.mem_read(FB + 168, 4) != bytes([0x00, 0xA5, 0xA5, 0x00]):
        raise CheckFailure("fast fill row pitch is not stride>>1 (stride mutation)")
    if m.u.mem_read(FB + 160, 4) != b"\x00" * 4:
        raise CheckFailure("fast fill ignored the mutated stride")


def e6_fill_rmw(img):
    m = base_machine(img)
    m.u.mem_write(YUV_TABLE, b"\x01\x00\x00\x00" * 16)
    # even x: colour low nibble replaces the low nibble, high nibble preserved
    m.u.mem_write(FB, b"\x33" * 0x10000)
    _fill(m, 0, 0, 1, 1, 0xA5)
    got = m.u.mem_read(FB, 4)
    if got[0] != 0x35:
        raise CheckFailure(f"even-x write did not preserve the high nibble: {got.hex()}")
    if got[1] != 0x33:
        raise CheckFailure("even-x write touched the next byte")
    # odd x: colour high nibble replaces the high nibble, low nibble preserved
    m.u.mem_write(FB, b"\x01" * 0x10000)
    _fill(m, 1, 0, 1, 1, 0xA5)
    got = m.u.mem_read(FB, 4)
    if got[0] != 0xA1:
        raise CheckFailure(f"odd-x write did not preserve the low nibble: {got.hex()}")
    if got[1] != 0x01:
        raise CheckFailure("odd-x write touched the next byte")


def e7_palette_index(img):
    m = base_machine(img)
    # entry 5 solid, every other entry untouched/transparent
    for i in range(16):
        m.u.mem_write(YUV_TABLE + i * 4, b"\xFF\x00\x00\x00")
    m.u.mem_write(YUV_TABLE + 5 * 4, b"\x01\x00\x00\x00")
    m.u.mem_write(FB, b"\x00" * 0x10000)
    r5 = _fill(m, 2, 1, 4, 1, 0x55)
    m.u.mem_write(FB, b"\x00" * 0x10000)
    r3 = _fill(m, 2, 1, 4, 1, 0x33)
    if r5 == r3:
        raise CheckFailure("colour&0xF did not select a different table entry")
    # control: make index 3 solid and index 5 transparent; the roles swap
    m.u.mem_write(YUV_TABLE + 5 * 4, b"\xFF\x00\x00\x00")
    m.u.mem_write(YUV_TABLE + 3 * 4, b"\x01\x00\x00\x00")
    r5b = _fill(m, 2, 1, 4, 1, 0x55)
    r3b = _fill(m, 2, 1, 4, 1, 0x33)
    if r5b != r3 or r3b != r5:
        raise CheckFailure("palette-index control did not swap the table roles")


def e8_bounds_fault(img):
    m = base_machine(img, guard_after_fb=True)
    m.u.mem_write(YUV_TABLE, b"\x01\x00\x00\x00" * 16)
    _fill(m, 0, 0, 8, 1, 0xA5)  # in bounds: no fault
    faulted = False
    try:
        # inside the claimed context (y < ctx height) but past the 0x1000 mapping
        _fill(m, 0, 100, LCD_W, 1, 0xA5)
    except Exception:
        faulted = True
    if not faulted:
        raise CheckFailure("out-of-bounds fill did not fault on the guard page")
    # control: the same call on the ordinary 64 KB mapping stays inside
    m2 = base_machine(img)
    m2.u.mem_write(YUV_TABLE, b"\x01\x00\x00\x00" * 16)
    _fill(m2, 0, 100, LCD_W, 1, 0xA5)


def _pal_stubs(m):
    m.stubs[LOG_PRINT] = lambda mm: 0
    m.stubs[LOCK_ACQUIRE] = lambda mm: 0
    m.stubs[LOCK_RELEASE] = lambda mm: 0
    m.stubs[COLOR_BUILD] = lambda mm: 0
    m.wr(DEVICE_PRESENT, 0)


def _rgb_to_yuv_emu(img, entries):
    m = base_machine(img)
    _pal_stubs(m)
    for i in range(16):
        r, g, b = entries[i] if i < len(entries) else (0, 0, 0)
        # RGB table entry layout: {flag, R, G, B}
        m.u.mem_write(RGB_TABLE + i * 4, bytes([0, r, g, b]))
    m.call(RGB_PAL_SET, (RGB_TABLE,))
    return [tuple(m.u.mem_read(YUV_TABLE + i * 4, 4)) for i in range(16)]


def e9_rgb_to_yuv(img):
    colours = [(0, 0, 0), (255, 255, 255), (255, 0, 0), (0, 255, 0), (0, 0, 255)]
    out = _rgb_to_yuv_emu(img, colours)
    # {flag, Y, U, V}; expected from the ITU-R BT.601 luma/chroma weights
    want = [(0, 0, 128, 128), (0, 255, 128, 128), (0, 76, 85, 255),
            (0, 150, 44, 21), (0, 29, 255, 108)]
    for i, (got, exp) in enumerate(zip(out, want)):
        if any(abs(got[k] - exp[k]) > 3 for k in range(4)):
            raise CheckFailure(f"RGB->YUV entry {i}: got {got}, expected ~{exp}")
    # control: swapping R and G inputs changes the conversion for red
    swapped = _rgb_to_yuv_emu(img, [(0, 0, 0), (255, 255, 255), (0, 255, 0)])
    if swapped[2] == out[2]:
        raise CheckFailure("RGB->YUV control: R/G swap produced the same YUV")


def e10_yuv_to_rgb(img):
    m = base_machine(img)
    _pal_stubs(m)
    entries = [(0, 0, 128, 128), (0, 255, 128, 128), (0, 76, 85, 255),
               (0, 150, 44, 21), (0, 29, 255, 108)]
    src = SCRATCH + 0x800
    for i in range(16):
        m.u.mem_write(src + i * 4, bytes(entries[i] if i < len(entries) else (0, 0, 128, 128)))
    m.call(YUV_PAL_SET, (src,))
    want = [(0, 0, 0, 0), (0, 255, 255, 255), (0, 254, 0, 0),
            (0, 0, 255, 1), (0, 0, 0, 255)]
    for i, exp in enumerate(want):
        got = tuple(m.u.mem_read(RGB_TABLE + i * 4, 4))
        if any(abs(got[k] - exp[k]) > 3 for k in range(4)):
            raise CheckFailure(f"YUV->RGB entry {i}: got {got}, expected ~{exp}")
    # control: a different U in the red entry changes the projected RGB
    m2 = base_machine(img)
    _pal_stubs(m2)
    m2.u.mem_write(src, bytes([0, 76, 85, 255]))
    m2.call(YUV_PAL_SET, (src,))
    red_a = tuple(m2.u.mem_read(RGB_TABLE + 0 * 4, 4))
    m2.u.mem_write(src, bytes([0, 76, 0, 255]))
    m2.call(YUV_PAL_SET, (src,))
    red_b = tuple(m2.u.mem_read(RGB_TABLE + 0 * 4, 4))
    if red_a == red_b:
        raise CheckFailure("YUV->RGB control: U change did not alter the projection")


EMULATED = [("E1", "gui_redraw dispatch/clip/lifetime", e1_redraw),
            ("E2", "context loss refuses later draws", e2_context_loss),
            ("E3", "box_fill translation and guards", e3_box_translation),
            ("E4", "clip_intersect positives + control", e4_clip_intersect),
            ("E5", "fast fill packed geometry/stride", e5_fill_geometry),
            ("E6", "fast fill odd-edge RMW", e6_fill_rmw),
            ("E7", "fast fill palette index", e7_palette_index),
            ("E8", "out-of-bounds faults, in-bounds does not", e8_bounds_fault),
            ("E9", "RGB palette -> YUV", e9_rgb_to_yuv),
            ("E10", "YUV palette -> RGB", e10_yuv_to_rgb)]


# --------------------------------------------------------------------------- controls

def patch(img, addr, fn):
    b = bytearray(img)
    off = addr - ROM
    struct.pack_into("<I", b, off, fn(struct.unpack_from("<I", b, off)[0]) & 0xFFFFFFFF)
    return bytes(b)


def expect_reject(name, fn, img):
    try:
        fn(img)
    except CheckFailure:
        return True
    print(f"      control NOT rejected: {name}")
    return False


CONTROLS = [
    ("S1", "GUI magic literal moved", lambda i: patch(i, 0xFF929284, lambda w: w + 4), s1_gctx),
    ("S2", "callback dispatch offset 0x20 -> 0x24", lambda i: patch(i, 0xFF930AA8, lambda w: w ^ 4), s2_gui_redraw),
    ("S3", "box_fill window origin 20 -> 24", lambda i: patch(i, 0xFF9303F8, lambda w: w + 4), s3_box_fill),
    ("S4", "colour index mask 0xF -> 0x1F", lambda i: patch(i, 0xFF926CDC, lambda w: w ^ 0x10), s4_fast_fill),
    ("S5", "clip_set field 0x1C -> 0x18", lambda i: patch(i, 0xFF928AC0, lambda w: w - 4), s5_clip),
    ("S6", "GUI_FLAG literal moved", lambda i: patch(i, 0xFF9261D0, lambda w: w + 4), s6_low_box),
    ("S7", "palette copy size 0x40 -> 0x3C", lambda i: patch(i, 0xFFA11770, lambda w: w - 4), s7_palette),
    ("S9", "forbidden SVC injected into box_fill", lambda i: patch(i, 0xFF9303C0, lambda w: 0xEF000000), s9_forbidden),
]

def main():
    here = os.path.dirname(os.path.abspath(__file__))
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        here, "..", "artifacts", "recovered_scratchpad", "fw_dl", "30d106",
        "item1_MAIN_FIRMWARE.bin")
    if not os.path.exists(path):
        print("SKIP: MAIN_FIRMWARE.bin not present (git-ignored local artifact)")
        return 0
    img = open(path, "rb").read()
    if len(img) < 0x300000:
        print("FAIL: image too small to be the 30D MAIN_FIRMWARE")
        return 1
    try:
        import capstone  # noqa: F401
        import unicorn  # noqa: F401
    except Exception as e:
        print(f"FAIL: missing emulator dependency: {e}")
        return 1

    fails = 0
    print(f"image: {path} ({len(img)} B)")
    print("structural checks (Capstone, real MAIN_FIRMWARE)")
    for tag, name, fn in STRUCTURAL:
        try:
            fn(img)
            print(f"  {tag} ok    {name}")
        except CheckFailure as e:
            fails += 1
            print(f"  {tag} FAIL  {name}: {e}")

    print("emulated checks (Unicorn, real code)")
    for tag, name, fn in EMULATED:
        try:
            fn(img)
            print(f"  {tag} ok    {name}")
        except CheckFailure as e:
            fails += 1
            print(f"  {tag} FAIL  {name}: {e}")
        except Exception as e:
            fails += 1
            print(f"  {tag} FAIL  {name}: {type(e).__name__}: {e}")

    print("mutation controls (each must be rejected)")
    rejected = 0
    total = 0
    for tag, why, mutate, fn in CONTROLS:
        total += 1
        if expect_reject(why, fn, mutate(img)):
            rejected += 1
            print(f"  ctl {tag} rejected  {why}")
    # Behavioural controls: remove the behaviour and the corresponding positive must fail.
    def ctl_e2(_):
        # force both guard compares to equality; box_fill must then draw with no context
        p = patch(img, 0xFF9303C8, lambda w: 0xE1500000)   # cmp r0, r0
        p = patch(p, 0xFF9303DC, lambda w: 0xE1540004)     # cmp r4, r4
        m = base_machine(p)
        calls = []
        m.stubs[LOW_BOX_FILL] = lambda mm: (calls.append(1), 0)[1]
        m.wr(GUI_WIN, 7)
        m.wr(GUI_TASK, 7)
        if m.call(BOX_FILL, (WIN, 3, 4, 10), (20, 0xCC)) != 0xD or calls:
            raise CheckFailure("guards bypassed: the E2 positive would no longer hold")
    total += 1
    if expect_reject("E2 context loss ignored", ctl_e2, img):
        rejected += 1
        print("  ctl E2 rejected  guards bypassed -> draw succeeds")
    def ctl_e7(_):
        # a uniform table cannot distinguish colour indices, so the positive must fail
        m = base_machine(img)
        for i in range(16):
            m.u.mem_write(YUV_TABLE + i * 4, b"\x01\x00\x00\x00")
        a = _fill(m, 2, 1, 4, 1, 0x55)
        b = _fill(m, 2, 1, 4, 1, 0x33)
        if a == b:
            raise CheckFailure("uniform table: the E7 positive would no longer hold")
    total += 1
    if expect_reject("E7 palette-index control", ctl_e7, img):
        rejected += 1
        print("  ctl E7 rejected  uniform palette table")
    def ctl_e10(_):
        # force the YUV->RGB projection to read U=0x80 regardless of the table; the
        # E10 positive (different U must change the result) has to fail.
        p = patch(img, 0xFFA117A4, lambda w: 0xE3A0E080)   # mov lr, #0x80
        e10_yuv_to_rgb(p)
    total += 1
    if expect_reject("E10 YUV chroma control", ctl_e10, img):
        rejected += 1
        print("  ctl E10 rejected  YUV chroma ignored")

    ok = fails == 0 and rejected == total
    print("RESULT: %s (%d/%d checks, %d/%d controls rejected)" % (
        "PASS" if ok else "FAIL", len(STRUCTURAL) + len(EMULATED) - fails,
        len(STRUCTURAL) + len(EMULATED), rejected, total))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
