#!/usr/bin/env python3
"""verify_native_display.py -- offline checks for 30D 1.0.6 native display RE.

Strengthened verification for docs/handover/NATIVE_DISPLAY.md. Runs:
  1. Structural disassembly checks against the real decrypted 1.0.6 FIR image.
  2. Emulated rendering checks with synthetic GUI contexts and guarded buffers:
     actual rectangle clipping, coordinate translation, packed-pixel addressing
     and stride semantics, plus mutation-based negative controls.
  3. Hard failure when emulator dependencies are missing.

No firmware modifications, no camera access, no network.

Usage:
  python3 tools/verify_native_display.py [<30d00106.dec>]

Default image path: artifacts/recovered_scratchpad/fw_dl/30d106.dec
"""
from __future__ import annotations

import hashlib
import os
import struct
import sys
import traceback

DEC_DEFAULT = os.path.join("artifacts", "recovered_scratchpad", "fw_dl", "30d106.dec")
BASE = 0x800000
IMG_LIMIT = 0x120000  # map enough of flasher image for scanned functions

# GUI globals (flasher low-memory addresses, literal-pool values).
GUI_MAGIC       = 0x00002C10  # *GUI_MAGIC = expected ctx[0] magic
GUI_CTX_MAIN    = 0x00002C14  # *GUI_CTX_MAIN compared by 88A274 post-draw path
GUI_FLAG        = 0x00002C24  # *GUI_FLAG = subsample/halving flag
GUI_CTX_PTR     = 0x00002C2C  # *GUI_CTX_PTR = current graphics context pointer
GUI_WIN         = 0x00002C50  # *GUI_WIN = current window being drawn
GUI_TASK        = 0x00002C54  # *GUI_TASK = GUI task id
GUI_COLOR_MAGIC = 0x00002C70  # *GUI_COLOR_MAGIC checked by 0x88CCE4

# Function addresses (file offset 0 == 0x800000).
TASK_ID_SELF   = 0x008C26B4
GCTX_CHECK     = 0x0088A1CC
GCTX_RELEASE   = 0x0088A218
DIMS_VALIDATE  = 0x0088A228
FILL_DISPATCH  = 0x0088A274
CLIP_INTERSECT = 0x0088A5E4
CLIP_SET       = 0x008899CC
CLIP_RESTORE   = 0x00889A70
LOW_BOX_FILL   = 0x00887000
FAST_FILL_NIB  = 0x00887C40
FILL_F38       = 0x00887F38
FILL_8254      = 0x00888254
FILL_A3A4      = 0x0088A3A4
BOX_FILL       = 0x0088BD24
TEXT_DRAW      = 0x0088BDB0
GUI_REDRAW     = 0x0088C33C
WIN_CREATE     = 0x0088B6B8
COLOR_RESOLVE  = 0x0088CCE4
POST_DRAW      = 0x0088E8C0
TABLE_E868     = 0x0088E868
LOCK_FFD4      = 0x0088FFD4
UNLOCK_FFF0    = 0x0088FFF0
MOD_8D9A00     = 0x008D9A00
MEMSET_8F46F8  = 0x008F46F8
MEMCPY_8F4778  = 0x008F4778
LOCK_ACQUIRE   = 0x008C16AC
LOCK_RELEASE   = 0x008C18AC

GUARDED = [
    (0x0088BD24, "box_fill"),
    (0x0088BDB0, "text_draw"),
    (0x0088BE84, "prim_be84"),
    (0x0088BF20, "prim_bf20"),
    (0x0088BFCC, "prim_bfcc_bitmap"),
    (0x0088C208, "prim_c208"),
]

FORBIDDEN = {
    "ldrd", "strd", "mcr", "mrc", "mcr2", "mrc2", "svc", "swi", "cdp", "ldc", "stc",
}

# Synthetic memory layout for emulation.
LOW_RAM_BASE = 0x00000000
LOW_RAM_SIZE = 0x00100000  # 1MB: globals + GUI ctx + small structs
STACK_BASE   = 0x001E0000
STACK_SIZE   = 0x00020000
STOP_ADDR    = 0x00F00000

# Pixel buffer region: mapped area surrounded by unmapped guard pages.
BUF_GUARD_BEFORE = 0x00200000
BUF_MAP_BASE     = 0x00201000
BUF_MAP_SIZE     = 0x00004000  # 16KB mapped
BUF_GUARD_AFTER  = 0x00205000
BUF_GUARD_SIZE   = 0x00001000


class CheckFailure(AssertionError):
    pass


def load_image(path):
    data = open(path, "rb").read()
    if len(data) < 0x100000:
        raise CheckFailure(f"image too small: {path}")
    return data


def u32(img, addr):
    off = addr - BASE
    if off < 0 or off + 4 > len(img):
        raise ValueError(f"addr out of range: 0x{addr:08X}")
    return struct.unpack_from("<I", img, off)[0]


def disassemble(img, addr, n=64):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM

    md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
    off = addr - BASE
    return list(md.disasm(img[off:off + n * 4], addr))


def function_has_guard(img, addr, max_ins=48):
    """Check for canonical GUI draw guard: taskIdSelf()==*GUI_TASK and *GUI_WIN == win.

    Most guarded primitives return 0xD on guard failure; some return early without
    setting 0xD (observed: 0x88C208). The guard itself is the task+window check.
    """
    ins = disassemble(img, addr, max_ins)
    saw_task = saw_win = saw_task_self = False
    for i in ins:
        if i.mnemonic == "bl":
            try:
                tgt = int(i.op_str.lstrip("#"), 16)
                if tgt == TASK_ID_SELF:
                    saw_task_self = True
            except Exception:
                pass
        if i.mnemonic.startswith("ldr") and "[pc" in i.op_str:
            try:
                part = i.op_str.split("#")[-1].rstrip("]")
                neg = part.startswith("-")
                imm = int(part.lstrip("-"), 0)
                tgt = i.address + 8 + (-imm if neg else imm)
                if BASE <= tgt < BASE + len(img):
                    v = u32(img, tgt)
                    if v == GUI_TASK:
                        saw_task = True
                    if v == GUI_WIN:
                        saw_win = True
            except Exception:
                pass
    return saw_task_self and saw_task and saw_win


# ---------------------------------------------------------------------------
# Structural checks
# ---------------------------------------------------------------------------

def check_guarded_primitives(img):
    for addr, name in GUARDED:
        ok = function_has_guard(img, addr)
        print(f"  [{'OK' if ok else 'FAIL'}] 0x{addr:08X} {name}: guard={ok}")
        if not ok:
            raise CheckFailure(f"guard missing: {name} @ 0x{addr:08X}")


def check_negative_guard(img):
    ok = function_has_guard(img, GCTX_CHECK)
    print(f"  [OK] negative: 0x{GCTX_CHECK:08X} GCTX_CHECK guard={ok} (must be False)")
    if ok:
        raise CheckFailure("negative control failed: GCTX_CHECK wrongly looks guarded")


def check_box_calls_low(img):
    ins = disassemble(img, BOX_FILL, 40)
    bls = []
    for i in ins:
        if i.mnemonic == "bl":
            try:
                bls.append(int(i.op_str.lstrip("#"), 16))
            except Exception:
                pass
    print(f"  [OK] box_fill BL targets: {[hex(x) for x in bls]}")
    if TASK_ID_SELF not in bls:
        raise CheckFailure("box_fill must call taskIdSelf")
    if LOW_BOX_FILL not in bls:
        raise CheckFailure("box_fill must call low_box_fill 0x887000")


def check_gui_redraw_clip(img):
    ins = disassemble(img, GUI_REDRAW, 80)
    bls = []
    for i in ins:
        if i.mnemonic == "bl":
            try:
                bls.append(int(i.op_str.lstrip("#"), 16))
            except Exception:
                pass
    print(f"  [OK] gui_redraw BL targets include: {[hex(x) for x in bls[:8]]}")
    if CLIP_SET not in bls:
        raise CheckFailure("gui_redraw must call clip_set")
    if CLIP_RESTORE not in bls:
        raise CheckFailure("gui_redraw must call clip_restore")
    has_indirect = any(
        i.mnemonic == "ldr" and i.op_str.replace(" ", "") == "pc,[r7,#0x20]" for i in ins
    )
    if not has_indirect:
        raise CheckFailure("gui_redraw must call callback via ldr pc,[r7,#0x20]")
    print("  [OK] gui_redraw has indirect callback dispatch")


def check_clip_set_restores(img):
    ins_set = disassemble(img, CLIP_SET, 60)
    ins_res = disassemble(img, CLIP_RESTORE, 30)
    set_stores = [i.op_str for i in ins_set if i.mnemonic == "str"]
    res_stores = [i.op_str for i in ins_res if i.mnemonic == "str"]
    print(f"  [OK] clip_set stores: {set_stores[-4:]}")
    print(f"  [OK] clip_restore stores: {res_stores}")
    if not any("#0x1c" in s.lower() for s in set_stores):
        raise CheckFailure("clip_set must store clipX")
    if not (any("#0x1c" in s for s in res_stores) and any("#0x28" in s for s in res_stores)):
        raise CheckFailure("clip_restore must reset clip")


def check_ctx_magic(img):
    ins = disassemble(img, GCTX_CHECK, 30)
    found_magic = False
    for i in ins:
        if i.mnemonic.startswith("ldr") and "[pc" in i.op_str:
            try:
                part = i.op_str.split("#")[-1].rstrip("]")
                neg = part.startswith("-")
                imm = int(part.lstrip("-"), 0)
                tgt = i.address + 8 + (-imm if neg else imm)
                if BASE <= tgt < BASE + len(img) and u32(img, tgt) == GUI_MAGIC:
                    found_magic = True
            except Exception:
                pass
    print(f"  [OK] gctx_check references GUI_MAGIC *0x{GUI_MAGIC:08X}: {found_magic}")
    if not found_magic:
        raise CheckFailure("gctx_check must compare against GUI_MAGIC")


def check_window_create_stores(img):
    ins = disassemble(img, WIN_CREATE, 60)
    stores = [i.op_str.replace(" ", "") for i in ins if i.mnemonic == "str"]
    need = ["[r4,#0x20]", "[r4,#0x24]", "[r4,#0x10]", "[r4,#0x14]", "[r4,#0x18]", "[r4,#0x1c]"]
    missing = [n for n in need if not any(n in s for s in stores)]
    print(f"  [OK] window_create stores present: {not missing}")
    if missing:
        raise CheckFailure(f"window_create missing stores: {missing}")


def check_no_forbidden_in_guarded(img):
    for addr, name in GUARDED:
        ins = disassemble(img, addr, 120)
        for i in ins:
            if i.mnemonic in FORBIDDEN:
                raise CheckFailure(f"forbidden {i.mnemonic} at 0x{i.address:X} in {name}")
            if i.mnemonic == "pop" and "pc" in i.op_str:
                break
    print(f"  [OK] no forbidden instructions in {len(GUARDED)} guarded primitives")


def check_bitmap_dispatch(img):
    ins = disassemble(img, 0x0088BFCC, 80)
    bls = []
    for i in ins:
        if i.mnemonic == "bl":
            try:
                bls.append(int(i.op_str.lstrip("#"), 16))
            except Exception:
                pass
    print(f"  [OK] prim_bfcc_bitmap BL targets: {[hex(x) for x in bls]}")
    if 0x00889C14 not in bls or 0x00889D70 not in bls:
        raise CheckFailure("bitmap prim must call 0x889C14 and 0x889D70")


def check_low_box_fill_structure(img):
    ins = disassemble(img, LOW_BOX_FILL, 80)
    saw_flag_lit = saw_buf = False
    bls = []
    for i in ins:
        if i.mnemonic.startswith("ldr") and "[pc" in i.op_str:
            try:
                part = i.op_str.split("#")[-1].rstrip("]")
                neg = part.startswith("-")
                imm = int(part.lstrip("-"), 0)
                tgt = i.address + 8 + (-imm if neg else imm)
                if BASE <= tgt < BASE + len(img) and u32(img, tgt) == GUI_FLAG:
                    saw_flag_lit = True
            except Exception:
                pass
        if i.mnemonic == "ldr" and "#0x10" in i.op_str:
            saw_buf = True
        if i.mnemonic == "bl":
            try:
                bls.append(int(i.op_str.lstrip("#"), 16))
            except Exception:
                pass
    print(f"  [OK] low_box_fill: GUI_FLAG={saw_flag_lit} ctx+0x10={saw_buf} bls={[hex(x) for x in bls]}")
    if not saw_flag_lit:
        raise CheckFailure("low_box_fill must reference GUI_FLAG *0x2C24")
    if not saw_buf:
        raise CheckFailure("low_box_fill must reference ctx+0x10 buffer")
    if CLIP_INTERSECT not in bls:
        raise CheckFailure("low_box_fill must call clip_intersect")


def check_fill_dispatch_structure(img):
    ins = disassemble(img, FILL_DISPATCH, 120)
    bls = []
    saw_type2 = saw_sub1 = False
    for i in ins:
        if i.mnemonic == "cmp" and "#2" in i.op_str:
            saw_type2 = True
        if i.mnemonic == "cmp" and "#1" in i.op_str:
            saw_sub1 = True
        if i.mnemonic == "bl":
            try:
                bls.append(int(i.op_str.lstrip("#"), 16))
            except Exception:
                pass
    print(f"  [OK] fill_dispatch: type2={saw_type2} sub1={saw_sub1} bls={[hex(x) for x in bls[:8]]}")
    for need, name in [(FAST_FILL_NIB, "fast_fill_nibble"), (FILL_F38, "fill_f38"),
                       (FILL_8254, "fill_8254"), (FILL_A3A4, "fill_a3a4")]:
        if need not in bls:
            raise CheckFailure(f"fill_dispatch must call {name}")
    if not saw_type2 or not saw_sub1:
        raise CheckFailure("fill_dispatch must check color type==2 subtype==1")


def check_fast_fill_nibble_structure(img):
    ins = disassemble(img, FAST_FILL_NIB, 200)
    saw_half_stride = saw_buf = saw_mla = saw_memset = saw_table = False
    for i in ins:
        s = i.mnemonic + " " + i.op_str
        if i.mnemonic in ("lsr", "asr") and "#1" in i.op_str:
            saw_half_stride = True
        if i.mnemonic == "ldr" and "#0x10" in i.op_str:
            saw_buf = True
        if i.mnemonic == "mla":
            saw_mla = True
        if i.mnemonic == "bl":
            try:
                tgt = int(i.op_str.lstrip("#"), 16)
                if tgt == MEMSET_8F46F8:
                    saw_memset = True
                if tgt == TABLE_E868:
                    saw_table = True
            except Exception:
                pass
    print(f"  [OK] fast_fill_nibble: half_stride={saw_half_stride} buf={saw_buf} mla={saw_mla} memset={saw_memset} table={saw_table}")
    if not (saw_half_stride and saw_buf and saw_mla):
        raise CheckFailure("fast_fill_nibble missing packed-pixel addressing markers")
    if not saw_memset or not saw_table:
        raise CheckFailure("fast_fill_nibble missing expected helper calls")

# ---------------------------------------------------------------------------
# Emulation infrastructure
# ---------------------------------------------------------------------------

def require_unicorn():
    try:
        import unicorn  # noqa: F401
        from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_UNMAPPED, UC_HOOK_MEM_PROT
        from unicorn.arm_const import (
            UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
            UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7,
            UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11,
            UC_ARM_REG_R12, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC,
            UC_CPU_ARM_946,
        )
    except Exception as e:
        raise CheckFailure(
            "missing emulator dependency (unicorn): %s. "
            "Install unicorn to run emulated rendering checks." % e
        )
    return {
        'Uc': Uc, 'UC_ARCH_ARM': UC_ARCH_ARM, 'UC_MODE_ARM': UC_MODE_ARM,
        'UC_HOOK_CODE': UC_HOOK_CODE, 'UC_HOOK_MEM_UNMAPPED': UC_HOOK_MEM_UNMAPPED,
        'UC_HOOK_MEM_PROT': UC_HOOK_MEM_PROT,
        'UC_ARM_REG_R0': UC_ARM_REG_R0, 'UC_ARM_REG_R1': UC_ARM_REG_R1,
        'UC_ARM_REG_R2': UC_ARM_REG_R2, 'UC_ARM_REG_R3': UC_ARM_REG_R3,
        'UC_ARM_REG_SP': UC_ARM_REG_SP, 'UC_ARM_REG_LR': UC_ARM_REG_LR,
        'UC_ARM_REG_PC': UC_ARM_REG_PC, 'UC_CPU_ARM_946': UC_CPU_ARM_946,
    }


class EmuHarness:
    def __init__(self, img, U):
        self.img = img
        self.U = U
        self.mu = U['Uc'](U['UC_ARCH_ARM'], U['UC_MODE_ARM'])
        self.mu.ctl_set_cpu_model(U['UC_CPU_ARM_946'])
        self.mu.mem_map(LOW_RAM_BASE, LOW_RAM_SIZE)
        self.mu.mem_map(STACK_BASE, STACK_SIZE)
        map_size = (max(len(img), IMG_LIMIT) + 0xFFF) & ~0xFFF
        map_size = min(map_size, 0x200000)
        self.mu.mem_map(BASE, map_size)
        self.mu.mem_write(BASE, bytes(img[:map_size]))
        self.mu.mem_map(BUF_MAP_BASE, BUF_MAP_SIZE)
        self.executed = set()
        self.stubbed = {}
        self.mem_faults = []
        self.stubbed_handlers = {}
        self.last_error = None
        self._install_hooks()

    def _install_hooks(self):
        U = self.U
        mu = self.mu

        def on_code(uc, addr, size, _):
            if BASE <= addr < BASE + IMG_LIMIT:
                self.executed.add(addr)
            handler = self.stubbed_handlers.get(addr)
            if handler is not None:
                self.stubbed[addr] = self.stubbed.get(addr, 0) + 1
                handler(uc)
                return

        def on_unmapped(uc, access, addr, size, value, _):
            self.mem_faults.append(('unmapped', access, addr, size, value))
            uc.emu_stop()
            return False

        def on_prot(uc, access, addr, size, value, _):
            self.mem_faults.append(('prot', access, addr, size, value))
            uc.emu_stop()
            return False

        mu.hook_add(U['UC_HOOK_CODE'], on_code)
        mu.hook_add(U['UC_HOOK_MEM_UNMAPPED'], on_unmapped)
        mu.hook_add(U['UC_HOOK_MEM_PROT'], on_prot)

    def stub(self, addr, fn):
        self.stubbed_handlers[addr] = fn

    def stub_ret(self, addr, r0=0):
        U = self.U
        def handler(uc):
            uc.reg_write(U['UC_ARM_REG_R0'], r0)
            uc.reg_write(U['UC_ARM_REG_PC'], uc.reg_read(U['UC_ARM_REG_LR']))
        self.stub(addr, handler)

    def stub_memset(self):
        U = self.U
        def handler(uc):
            dst = uc.reg_read(U['UC_ARM_REG_R0'])
            val = uc.reg_read(U['UC_ARM_REG_R1']) & 0xFF
            n = uc.reg_read(U['UC_ARM_REG_R2'])
            if n:
                uc.mem_write(dst, bytes([val]) * n)
            uc.reg_write(U['UC_ARM_REG_R0'], dst)
            uc.reg_write(U['UC_ARM_REG_PC'], uc.reg_read(U['UC_ARM_REG_LR']))
        self.stub(MEMSET_8F46F8, handler)

    def stub_memcpy(self):
        U = self.U
        def handler(uc):
            dst = uc.reg_read(U['UC_ARM_REG_R0'])
            src = uc.reg_read(U['UC_ARM_REG_R1'])
            n = uc.reg_read(U['UC_ARM_REG_R2'])
            if n:
                data = bytes(uc.mem_read(src, n))
                uc.mem_write(dst, data)
            uc.reg_write(U['UC_ARM_REG_R0'], dst)
            uc.reg_write(U['UC_ARM_REG_PC'], uc.reg_read(U['UC_ARM_REG_LR']))
        self.stub(MEMCPY_8F4778, handler)

    def stub_locks(self):
        self.stub_ret(LOCK_ACQUIRE, 0)
        self.stub_ret(LOCK_RELEASE, 0)
        self.stub_ret(LOCK_FFD4, 0)
        self.stub_ret(UNLOCK_FFF0, 0)

    def stub_post_draw(self):
        self.stub_ret(POST_DRAW, 0)

    def stub_task_self(self, tid):
        U = self.U
        def handler(uc):
            uc.reg_write(U['UC_ARM_REG_R0'], tid)
            uc.reg_write(U['UC_ARM_REG_PC'], uc.reg_read(U['UC_ARM_REG_LR']))
        self.stub(TASK_ID_SELF, handler)

    def stub_table_e868(self, fill=0x00):
        """Stub 88E868: real table is in low RAM 0x91E8 (not in image).
        table[color_nibble*4] byte0: 0 or 0xFF => normal solid; other => special
        per-nibble transparency. fill=0x00 exercises normal solid pixel writes.
        Stub is explicitly tracked (not real executed code).
        """
        U = self.U
        def handler(uc):
            dst = uc.reg_read(U['UC_ARM_REG_R0'])
            uc.mem_write(dst, bytes([fill]) * 0x40)
            uc.reg_write(U['UC_ARM_REG_R0'], 0)
            uc.reg_write(U['UC_ARM_REG_PC'], uc.reg_read(U['UC_ARM_REG_LR']))
        self.stub(TABLE_E868, handler)

    def write_u32(self, addr, val):
        self.mu.mem_write(addr, struct.pack('<I', val & 0xFFFFFFFF))

    def read_u32(self, addr):
        return struct.unpack('<I', bytes(self.mu.mem_read(addr, 4)))[0]

    def read_buf(self, addr, n):
        return bytes(self.mu.mem_read(addr, n))

    def write_buf(self, addr, data):
        self.mu.mem_write(addr, bytes(data))

    def call(self, addr, r0=0, r1=0, r2=0, r3=0, stack_words=None, timeout=2_000_000):
        U = self.U
        sp = STACK_BASE + STACK_SIZE // 2
        sp -= 0x200
        if stack_words:
            for i, w in enumerate(stack_words):
                self.write_u32(sp + i * 4, w)
        self.mu.reg_write(U['UC_ARM_REG_SP'], sp)
        self.mu.reg_write(U['UC_ARM_REG_R0'], r0 & 0xFFFFFFFF)
        self.mu.reg_write(U['UC_ARM_REG_R1'], r1 & 0xFFFFFFFF)
        self.mu.reg_write(U['UC_ARM_REG_R2'], r2 & 0xFFFFFFFF)
        self.mu.reg_write(U['UC_ARM_REG_R3'], r3 & 0xFFFFFFFF)
        self.mu.reg_write(U['UC_ARM_REG_LR'], STOP_ADDR)
        self.mu.emu_start(addr, STOP_ADDR, count=timeout)
        return self.mu.reg_read(U['UC_ARM_REG_R0'])


def make_synthetic_ctx(h, width, height, stride, buf_base, clip=None):
    ctx_addr = 0x00010000
    if clip is None:
        clip = (0, 0, width, height)
    h.write_u32(ctx_addr + 0x00, 0)
    h.write_u32(ctx_addr + 0x04, stride)
    h.write_u32(ctx_addr + 0x08, width)
    h.write_u32(ctx_addr + 0x0C, height)
    h.write_u32(ctx_addr + 0x10, buf_base)
    h.write_u32(ctx_addr + 0x14, 0x00020000)
    h.write_u32(ctx_addr + 0x18, 0)
    h.write_u32(ctx_addr + 0x1C, clip[0])
    h.write_u32(ctx_addr + 0x20, clip[1])
    h.write_u32(ctx_addr + 0x24, clip[2])
    h.write_u32(ctx_addr + 0x28, clip[3])
    return ctx_addr


def setup_gui_globals(h, ctx_addr, gui_task=0x1111, gui_win=0x2222, gui_flag=0):
    magic = 0xA5A50001
    h.write_u32(GUI_MAGIC, magic)
    h.write_u32(ctx_addr + 0x00, magic)
    h.write_u32(GUI_CTX_PTR, ctx_addr)
    h.write_u32(GUI_CTX_MAIN, ctx_addr)
    h.write_u32(GUI_WIN, gui_win)
    h.write_u32(GUI_TASK, gui_task)
    h.write_u32(GUI_FLAG, gui_flag)
    h.write_u32(GUI_COLOR_MAGIC, 0xC010C001)
    return magic


def setup_window(h, win_addr, x, y, w, ht, cb=0, user=0):
    h.write_u32(win_addr + 0x10, x)
    h.write_u32(win_addr + 0x14, y)
    h.write_u32(win_addr + 0x18, w)
    h.write_u32(win_addr + 0x1C, ht)
    h.write_u32(win_addr + 0x20, cb)
    h.write_u32(win_addr + 0x24, user)
    return win_addr


def make_color_obj(h, addr, color_byte):
    """Color object for 88CCE4. See 88A274/887000 resolved layout."""
    h.write_u32(addr + 0x00, h.read_u32(GUI_COLOR_MAGIC))
    h.write_u32(addr + 0x04, 0)
    h.write_u32(addr + 0x08, 0)
    h.write_u32(addr + 0x0C, 0)
    h.write_u32(addr + 0x10, 2)
    h.write_u32(addr + 0x14, 1)
    h.write_u32(addr + 0x18, color_byte & 0xFF)
    return addr


def fill_guarded_buffer(h, size, fill=0xAA):
    h.write_buf(BUF_MAP_BASE, bytes([fill]) * size)
    return BUF_MAP_BASE


# ---------------------------------------------------------------------------
# Emulation tests
# ---------------------------------------------------------------------------

def emu_check_clip_intersect(img):
    """Actual rectangle clipping via real 0x88A5E4 execution."""
    U = require_unicorn()
    h = EmuHarness(img, U)
    ctx = make_synthetic_ctx(h, 100, 50, 100, BUF_MAP_BASE, clip=(10, 5, 30, 20))
    setup_gui_globals(h, ctx)
    # Put x,y,w,h in low RAM as in/out cells.
    X, Y, W, H = 0x00030000, 0x00030004, 0x00030008, 0x0003000C

    def run_clip(x, y, w, ht):
        h.write_u32(X, x & 0xFFFFFFFF)
        h.write_u32(Y, y & 0xFFFFFFFF)
        h.write_u32(W, w & 0xFFFFFFFF)
        h.write_u32(H, ht & 0xFFFFFFFF)
        # clip_intersect(ctx, &x, &y, &w, &h_on_stack)
        r0 = h.call(CLIP_INTERSECT, r0=ctx, r1=X, r2=Y, r3=W, stack_words=[H])
        return r0, h.read_u32(X), h.read_u32(Y), h.read_u32(W), h.read_u32(H)

    # Positive: fully inside clip -> unchanged, returns 0
    r0, x, y, w, ht = run_clip(12, 6, 5, 4)
    print(f"  [OK] clip inside: r0={r0} ({x},{y},{w},{ht})")
    if (r0, x, y, w, ht) != (0, 12, 6, 5, 4):
        raise CheckFailure(f"inside clip wrong: {(r0,x,y,w,ht)}")

    # Partial left/top clip
    r0, x, y, w, ht = run_clip(5, 2, 20, 10)
    print(f"  [OK] clip partial: r0={r0} ({x},{y},{w},{ht})")
    # clip rect is (10,5,30,20) -> right=40,bottom=25
    # x clamped to 10, w reduced by 5 -> 15; y clamped to 5, h reduced by 3 -> 7
    if (r0, x, y, w, ht) != (0, 10, 5, 15, 7):
        raise CheckFailure(f"partial clip wrong: {(r0,x,y,w,ht)}")

    # Partial right/bottom clip
    r0, x, y, w, ht = run_clip(35, 20, 20, 20)
    print(f"  [OK] clip right/bottom: r0={r0} ({x},{y},{w},{ht})")
    # x=35,w=20 -> right edge 55 > 40, w becomes 5; y=20,h=20 -> bottom 40 > 25, h becomes 5
    if (r0, x, y, w, ht) != (0, 35, 20, 5, 5):
        raise CheckFailure(f"right/bottom clip wrong: {(r0,x,y,w,ht)}")

    # Fully outside right -> return 1
    r0, x, y, w, ht = run_clip(50, 10, 5, 5)
    print(f"  [OK] clip outside-right: r0={r0}")
    if r0 != 1:
        raise CheckFailure(f"outside-right should return 1, got {r0}")

    # Fully outside left
    r0, x, y, w, ht = run_clip(0, 10, 5, 5)
    print(f"  [OK] clip outside-left: r0={r0}")
    if r0 != 1:
        raise CheckFailure(f"outside-left should return 1, got {r0}")

    # Fully outside bottom
    r0, x, y, w, ht = run_clip(12, 30, 5, 5)
    print(f"  [OK] clip outside-bottom: r0={r0}")
    if r0 != 1:
        raise CheckFailure(f"outside-bottom should return 1, got {r0}")

    # Mutation/negative control: same rect but with larger clip should NOT clip.
    h.write_u32(ctx + 0x1C, 0); h.write_u32(ctx + 0x20, 0)
    h.write_u32(ctx + 0x24, 100); h.write_u32(ctx + 0x28, 50)
    r0, x, y, w, ht = run_clip(5, 2, 20, 10)
    print(f"  [OK] clip mutation control (wide clip): r0={r0} ({x},{y},{w},{ht})")
    if (r0, x, y, w, ht) != (0, 5, 2, 20, 10):
        raise CheckFailure(f"wide-clip mutation control failed: {(r0,x,y,w,ht)}")

    # Verify real code executed, not just our stubs.
    if CLIP_INTERSECT not in h.executed:
        raise CheckFailure("clip_intersect was not executed (stubbed?)")
    print(f"  [OK] executed real clip_intersect code, stubbed_calls={len(h.stubbed)}")


def emu_check_coord_translation(img):
    """Coordinate translation via real 0x88BD24 with stubbed low fill."""
    U = require_unicorn()
    h = EmuHarness(img, U)
    ctx = make_synthetic_ctx(h, 200, 100, 200, BUF_MAP_BASE)
    gui_task = 0x1111
    gui_win = 0x00030000
    setup_gui_globals(h, ctx, gui_task=gui_task, gui_win=gui_win)
    setup_window(h, gui_win, x=20, y=10, w=100, ht=50)
    h.stub_task_self(gui_task)

    captured = {}
    def low_fill_stub(uc):
        captured['r0_ctx'] = uc.reg_read(U['UC_ARM_REG_R0'])
        captured['r1_x'] = uc.reg_read(U['UC_ARM_REG_R1'])
        captured['r2_y'] = uc.reg_read(U['UC_ARM_REG_R2'])
        captured['r3_w'] = uc.reg_read(U['UC_ARM_REG_R3'])
        sp = uc.reg_read(U['UC_ARM_REG_SP'])
        captured['stack_h'] = struct.unpack('<I', bytes(uc.mem_read(sp, 4)))[0]
        captured['stack_color'] = struct.unpack('<I', bytes(uc.mem_read(sp + 4, 4)))[0]
        uc.reg_write(U['UC_ARM_REG_R0'], 0)
        uc.reg_write(U['UC_ARM_REG_PC'], uc.reg_read(U['UC_ARM_REG_LR']))
    h.stub(LOW_BOX_FILL, low_fill_stub)

    # Call box_fill(win, x=3, y=4, w=10, h=8, color=0x55) with window origin (20,10)
    # Expect translated x=23, y=14.
    r0 = h.call(BOX_FILL, r0=gui_win, r1=3, r2=4, r3=10, stack_words=[8, 0x55])
    print(f"  [OK] box_fill translated: {captured}")
    if not captured:
        raise CheckFailure("low_box_fill was not reached")
    if captured['r1_x'] != 23 or captured['r2_y'] != 14:
        raise CheckFailure(f"translation wrong: got ({captured['r1_x']},{captured['r2_y']}), expected (23,14)")
    if captured['r3_w'] != 10 or captured['stack_h'] != 8:
        raise CheckFailure("w/h changed unexpectedly")
    if captured['r0_ctx'] != ctx:
        raise CheckFailure(f"ctx wrong: 0x{captured['r0_ctx']:X}")
    if BOX_FILL not in h.executed:
        raise CheckFailure("box_fill real code not executed")
    if h.stubbed.get(LOW_BOX_FILL, 0) != 1:
        raise CheckFailure("low_box_fill stub not called exactly once")
    print(f"  [OK] real box_fill executed; low_box_fill stubbed (distinguished)")

    # Mutation/negative: wrong window origin should produce different translation.
    setup_window(h, gui_win, x=0, y=0, w=100, ht=50)
    captured.clear()
    h.call(BOX_FILL, r0=gui_win, r1=3, r2=4, r3=10, stack_words=[8, 0x55])
    if captured['r1_x'] != 3 or captured['r2_y'] != 4:
        raise CheckFailure(f"mutation control failed: {captured}")
    print(f"  [OK] translation mutation control passed")


def emu_check_packed_pixel_stride(img):
    """Packed-pixel addressing and stride semantics via real 0x887C40."""
    U = require_unicorn()
    h = EmuHarness(img, U)
    h.stub_table_e868(fill=0x00)
    h.stub_memset()
    h.stub_locks()

    # ctx+4 stride field = 8; 887C40 uses half_stride = stride>>1 = 4 bytes/row.
    stride = 8
    width, height = 8, 4
    row_bytes = stride >> 1
    buf_size = row_bytes * height
    fill_guarded_buffer(h, buf_size, fill=0x00)
    ctx = make_synthetic_ctx(h, width, height, stride, BUF_MAP_BASE)
    setup_gui_globals(h, ctx)

    # fast_fill_nibble(ctx, x=2, y=1, w=4, h=2, color=0xAB)
    # base = buf + (x>>1) + y*half_stride = buf + 1 + 4 = buf+5
    h.call(FAST_FILL_NIB, r0=ctx, r1=2, r2=1, r3=4, stack_words=[2, 0xAB])
    buf = h.read_buf(BUF_MAP_BASE, buf_size)
    print(f"  [OK] packed fill buf: {buf.hex()}")

    expected = bytearray(buf_size)
    expected[1 * row_bytes + 1] = 0xAB
    expected[1 * row_bytes + 2] = 0xAB
    expected[2 * row_bytes + 1] = 0xAB
    expected[2 * row_bytes + 2] = 0xAB
    if bytes(buf) != bytes(expected):
        raise CheckFailure(f"packed fill mismatch:\n  got {buf.hex()}\n  exp {bytes(expected).hex()}")
    if FAST_FILL_NIB not in h.executed:
        raise CheckFailure("fast_fill_nibble real code not executed")
    print(f"  [OK] stride/packed addressing verified; real code executed, stubs={list(h.stubbed.keys())}")


def emu_check_packed_pixel_odd_edge(img):
    """Odd-x nibble edge handling via real 0x887C40."""
    U = require_unicorn()
    h = EmuHarness(img, U)
    h.stub_table_e868(fill=0x00)
    h.stub_memset()
    h.stub_locks()

    stride = 8  # half_stride = 4 bytes/row
    width, height = 8, 2
    row_bytes = stride >> 1
    buf_size = row_bytes * height
    fill_guarded_buffer(h, buf_size, fill=0x11)
    ctx = make_synthetic_ctx(h, width, height, stride, BUF_MAP_BASE)
    setup_gui_globals(h, ctx)

    # x=1 (odd), y=0, w=1, h=2, color=0x3A
    # Odd-left edge writes high nibble of color: lr=color&0xF0=0x30.
    # byte = (byte & 0x0F) | 0x30 = 0x31, preserving low nibble.
    h.call(FAST_FILL_NIB, r0=ctx, r1=1, r2=0, r3=1, stack_words=[2, 0x3A])
    buf = bytearray(h.read_buf(BUF_MAP_BASE, buf_size))
    print(f"  [OK] odd-edge buf: {bytes(buf).hex()}")
    exp = bytearray([0x11]) * buf_size
    exp[0 * row_bytes + 0] = 0x31
    exp[1 * row_bytes + 0] = 0x31
    if buf != exp:
        raise CheckFailure(f"odd-edge mismatch:\n  got {bytes(buf).hex()}\n  exp {bytes(exp).hex()}")
    print(f"  [OK] odd-left nibble RMW verified")


def emu_check_stride_semantics(img):
    """Stride field: row address uses half_stride = stride>>1."""
    U = require_unicorn()
    h = EmuHarness(img, U)
    h.stub_table_e868(fill=0x00)
    h.stub_memset()
    h.stub_locks()

    # width=4 pixels (2 bytes), stride field=16 => half_stride=8 bytes/row.
    # This proves row pitch comes from stride>>1, not pixel width.
    stride = 16
    width, height = 4, 3
    row_bytes = stride >> 1
    buf_size = row_bytes * height
    fill_guarded_buffer(h, buf_size, fill=0x00)
    ctx = make_synthetic_ctx(h, width, height, stride, BUF_MAP_BASE)
    setup_gui_globals(h, ctx)

    h.call(FAST_FILL_NIB, r0=ctx, r1=0, r2=2, r3=2, stack_words=[1, 0x55])
    buf = bytes(h.read_buf(BUF_MAP_BASE, buf_size))
    exp = bytearray(buf_size)
    exp[2 * row_bytes + 0] = 0x55
    if buf != bytes(exp):
        raise CheckFailure(f"stride semantics mismatch:\n  got {buf.hex()}\n  exp {bytes(exp).hex()}")
    print(f"  [OK] stride semantics: row uses stride>>1, not width")


def emu_check_guarded_buffer_overflow(img):
    """Guarded buffer: out-of-bounds write must hit unmapped guard page (negative)."""
    U = require_unicorn()
    h = EmuHarness(img, U)
    h.stub_table_e868(fill=0x00)
    h.stub_memset()
    h.stub_locks()

    # stride field=4 => half_stride=2 bytes/row. 8 rows fit in 16 bytes.
    stride = 4
    width, height = 4, 8
    row_bytes = stride >> 1
    buf_size = row_bytes * height
    buf_base = BUF_MAP_BASE + BUF_MAP_SIZE - buf_size
    h.write_buf(buf_base, bytes([0x00]) * buf_size)
    ctx = make_synthetic_ctx(h, width, height, stride, buf_base)
    setup_gui_globals(h, ctx)

    # In-bounds: y=0,h=1,w=2 writes 1 byte at buf_base.
    h.call(FAST_FILL_NIB, r0=ctx, r1=0, r2=0, r3=2, stack_words=[1, 0x77])
    if h.mem_faults:
        raise CheckFailure(f"unexpected fault on in-bounds fill: {h.mem_faults}")
    print(f"  [OK] in-bounds fill no fault")

    # Overflow: y=7,h=2 => second row at buf_base + 8*2 = buf_base+16 = guard page.
    h2 = EmuHarness(img, U)
    h2.stub_table_e868(fill=0x00)
    h2.stub_memset()
    h2.stub_locks()
    h2.write_buf(buf_base, bytes([0x00]) * buf_size)
    ctx2 = make_synthetic_ctx(h2, width, height, stride, buf_base)
    setup_gui_globals(h2, ctx2)
    faulted = False
    try:
        h2.call(FAST_FILL_NIB, r0=ctx2, r1=0, r2=7, r3=2, stack_words=[2, 0x66])
    except Exception:
        faulted = True
    if not faulted and not h2.mem_faults:
        raise CheckFailure("overflow write did not hit guard page (negative control failed)")
    print(f"  [OK] guarded buffer caught overflow: faults={len(h2.mem_faults)} faulted={faulted}")


def emu_check_low_box_fill_clipping_and_translation(img):
    """Actual clipping through real 0x887000+0x88A274+0x887C40."""
    U = require_unicorn()
    h = EmuHarness(img, U)
    h.stub_locks()
    h.stub_post_draw()
    h.stub_table_e868(fill=0x00)
    h.stub_memset()
    h.stub_memcpy()

    stride = 16  # half_stride=8 bytes/row
    width, height = 16, 8
    row_bytes = stride >> 1
    buf_size = row_bytes * height
    fill_guarded_buffer(h, buf_size, fill=0x00)
    ctx = make_synthetic_ctx(h, width, height, stride, BUF_MAP_BASE, clip=(2, 1, 8, 4))
    setup_gui_globals(h, ctx)

    color_addr = 0x00040000
    make_color_obj(h, color_addr, 0xCC)

    h.call(LOW_BOX_FILL, r0=ctx, r1=0, r2=0, r3=16, stack_words=[8, color_addr])
    buf = bytes(h.read_buf(BUF_MAP_BASE, buf_size))

    exp = bytearray(buf_size)
    for row in range(1, 5):
        for b in range(1, 5):
            exp[row * row_bytes + b] = 0xCC
    if buf != bytes(exp):
        raise CheckFailure(f"clipped fill mismatch:\n  got {buf.hex()}\n  exp {bytes(exp).hex()}")

    real_exec = {LOW_BOX_FILL, FILL_DISPATCH, FAST_FILL_NIB, CLIP_INTERSECT, GCTX_CHECK, DIMS_VALIDATE, COLOR_RESOLVE}
    missing_exec = [hex(a) for a in sorted(real_exec) if a not in h.executed]
    if missing_exec:
        raise CheckFailure(f"expected real code executed, missing: {missing_exec}")
    stubbed_expected = {LOCK_ACQUIRE, LOCK_RELEASE, POST_DRAW, TABLE_E868}
    missing_stub = [hex(a) for a in sorted(stubbed_expected) if a not in h.stubbed]
    if missing_stub:
        raise CheckFailure(f"expected stubs called, missing: {missing_stub}")
    print(f"  [OK] real render path executed: {[hex(a) for a in sorted(real_exec)]}")
    print(f"  [OK] stubs distinguished: {[hex(a) for a in sorted(stubbed_expected)]}")

    for row in range(height):
        for col in range(row_bytes):
            in_clip = (1 <= row < 5) and (1 <= col < 5)
            if not in_clip and buf[row * row_bytes + col] != 0x00:
                raise CheckFailure(f"pixel outside clip written at row={row} col={col}")
    print(f"  [OK] pixels outside clip untouched (mutation control)")

def emu_check_box_fill_translation_end_to_end(img):
    """Coordinate translation through real box_fill -> real low_box_fill path."""
    U = require_unicorn()
    h = EmuHarness(img, U)
    h.stub_locks()
    h.stub_post_draw()
    h.stub_table_e868(fill=0x00)
    h.stub_memset()
    h.stub_memcpy()
    h.stub_task_self(0x1111)

    stride = 16
    width, height = 16, 8
    row_bytes = stride >> 1
    buf_size = row_bytes * height
    fill_guarded_buffer(h, buf_size, fill=0x00)
    ctx = make_synthetic_ctx(h, width, height, stride, BUF_MAP_BASE, clip=(0, 0, 16, 8))
    gui_win = 0x00030000
    setup_gui_globals(h, ctx, gui_task=0x1111, gui_win=gui_win)
    setup_window(h, gui_win, x=4, y=2, w=12, ht=6)

    color_addr = 0x00040000
    make_color_obj(h, color_addr, 0x77)

    h.call(BOX_FILL, r0=gui_win, r1=0, r2=0, r3=2, stack_words=[2, color_addr])
    buf = bytes(h.read_buf(BUF_MAP_BASE, buf_size))

    exp = bytearray(buf_size)
    for row in range(2, 4):
        exp[row * row_bytes + 2] = 0x77
    if buf != bytes(exp):
        raise CheckFailure(f"translated box mismatch:\n  got {buf.hex()}\n  exp {bytes(exp).hex()}")
    if BOX_FILL not in h.executed or LOW_BOX_FILL not in h.executed:
        raise CheckFailure("expected box_fill and low_box_fill executed")
    print(f"  [OK] end-to-end translation: box_fill+low_box_fill+dispatch+fast_fill executed")

def emu_check_gui_flag_halving(img):
    """GUI_FLAG (*0x2C24) halves y/h in 887000 - real code behavior."""
    U = require_unicorn()
    h = EmuHarness(img, U)
    h.stub_locks()
    h.stub_post_draw()
    h.stub_table_e868(fill=0x00)
    h.stub_memset()
    h.stub_memcpy()

    stride = 16
    width, height = 16, 8
    row_bytes = stride >> 1
    buf_size = row_bytes * height
    fill_guarded_buffer(h, buf_size, fill=0x00)
    ctx = make_synthetic_ctx(h, width, height, stride, BUF_MAP_BASE, clip=(0, 0, 16, 8))
    setup_gui_globals(h, ctx, gui_flag=1)

    color_addr = 0x00040000
    make_color_obj(h, color_addr, 0x55)
    h.call(LOW_BOX_FILL, r0=ctx, r1=0, r2=4, r3=4, stack_words=[2, color_addr])
    buf = bytes(h.read_buf(BUF_MAP_BASE, buf_size))
    exp = bytearray(buf_size)
    for b in range(0, 2):
        exp[2 * row_bytes + b] = 0x55
    if buf != bytes(exp):
        raise CheckFailure(f"GUI_FLAG halving mismatch:\n  got {buf.hex()}\n  exp {bytes(exp).hex()}")
    print(f"  [OK] GUI_FLAG halves y/h in real 887000 execution")

    h2 = EmuHarness(img, U)
    h2.stub_locks(); h2.stub_post_draw(); h2.stub_table_e868(fill=0x00)
    h2.stub_memset(); h2.stub_memcpy()
    fill_guarded_buffer(h2, buf_size, fill=0x00)
    ctx2 = make_synthetic_ctx(h2, width, height, stride, BUF_MAP_BASE, clip=(0, 0, 16, 8))
    setup_gui_globals(h2, ctx2, gui_flag=0)
    color_addr2 = 0x00040000
    make_color_obj(h2, color_addr2, 0x55)
    h2.call(LOW_BOX_FILL, r0=ctx2, r1=0, r2=4, r3=4, stack_words=[2, color_addr2])
    buf2 = bytes(h2.read_buf(BUF_MAP_BASE, buf_size))
    exp2 = bytearray(buf_size)
    for row in range(4, 6):
        for b in range(0, 2):
            exp2[row * row_bytes + b] = 0x55
    if buf2 != bytes(exp2):
        raise CheckFailure(f"GUI_FLAG-clear mutation control failed:\n  got {buf2.hex()}\n  exp {bytes(exp2).hex()}")
    print(f"  [OK] GUI_FLAG mutation control: flag clear gives unhalved y/h")

def emu_check_mutation_wrong_stride(img):
    """Mutation control: wrong stride must produce different buffer layout."""
    U = require_unicorn()
    h = EmuHarness(img, U)
    h.stub_table_e868(fill=0x00)
    h.stub_memset()
    h.stub_locks()

    stride = 16
    wrong_stride = 8
    width, height = 8, 4
    row_bytes = stride >> 1
    buf_size = row_bytes * height
    fill_guarded_buffer(h, buf_size, fill=0x00)
    ctx = make_synthetic_ctx(h, width, height, wrong_stride, BUF_MAP_BASE)
    setup_gui_globals(h, ctx)
    h.call(FAST_FILL_NIB, r0=ctx, r1=0, r2=1, r3=2, stack_words=[1, 0x33])
    buf_wrong = bytes(h.read_buf(BUF_MAP_BASE, buf_size))

    h2 = EmuHarness(img, U)
    h2.stub_table_e868(fill=0x00); h2.stub_memset(); h2.stub_locks()
    fill_guarded_buffer(h2, buf_size, fill=0x00)
    ctx2 = make_synthetic_ctx(h2, width, height, stride, BUF_MAP_BASE)
    setup_gui_globals(h2, ctx2)
    h2.call(FAST_FILL_NIB, r0=ctx2, r1=0, r2=1, r3=2, stack_words=[1, 0x33])
    buf_right = bytes(h2.read_buf(BUF_MAP_BASE, buf_size))

    if buf_wrong == buf_right:
        raise CheckFailure("wrong stride produced identical output (mutation control failed)")
    exp = bytearray(buf_size)
    exp[1 * row_bytes + 0] = 0x33
    if buf_right != bytes(exp):
        raise CheckFailure(f"correct stride output wrong: {buf_right.hex()}")
    print(f"  [OK] stride mutation control: wrong stride differs from correct")

def emu_check_mutation_stub_not_real(img):
    """Distinguish executed rendering code from stubbed calls."""
    U = require_unicorn()
    h = EmuHarness(img, U)
    h.stub_locks()
    h.stub_post_draw()
    h.stub_table_e868(fill=0x00)
    h.stub_memset()
    h.stub_memcpy()

    stride = 8
    buf_size = stride * 4
    fill_guarded_buffer(h, buf_size, fill=0x00)
    ctx = make_synthetic_ctx(h, 8, 4, stride, BUF_MAP_BASE, clip=(0, 0, 8, 4))
    setup_gui_globals(h, ctx)
    color_addr = 0x00040000
    make_color_obj(h, color_addr, 0x44)
    h.call(LOW_BOX_FILL, r0=ctx, r1=0, r2=0, r3=2, stack_words=[1, color_addr])

    # Real code must have executed in the fill functions.
    real = [FAST_FILL_NIB, FILL_DISPATCH, LOW_BOX_FILL]
    for addr in real:
        if addr not in h.executed:
            raise CheckFailure(f"real function 0x{addr:X} not executed")
    # Stubs must be recorded as stubbed, not as executed firmware bodies.
    for addr in [TABLE_E868, LOCK_ACQUIRE, LOCK_RELEASE, POST_DRAW]:
        if addr not in h.stubbed:
            raise CheckFailure(f"stub 0x{addr:X} not recorded")
        # stub handler intercepts at entry; it may also appear in executed set because hook fires.
        # The key distinction: stubbed dict records it was intercepted.
    # If someone stubbed FAST_FILL_NIB, executed would not contain its body meaningfully.
    # We verify at least some non-entry PCs inside fast_fill_nibble executed.
    nib_body = [pc for pc in h.executed if FAST_FILL_NIB <= pc < FAST_FILL_NIB + 0x200]
    if len(nib_body) < 10:
        raise CheckFailure(f"fast_fill_nibble body under-executed: {len(nib_body)} PCs")
    print(f"  [OK] real executed PCs in fast_fill_nibble: {len(nib_body)}")
    print(f"  [OK] stubbed calls recorded: {sorted(hex(k) for k in h.stubbed)}")


def check_color_resolve_structure(img):
    """Resolve color encoding where evidence permits (structural RE)."""
    ins = disassemble(img, COLOR_RESOLVE, 60)
    saw_magic = False
    stores = []
    bls = []
    for i in ins:
        if i.mnemonic.startswith("ldr") and "[pc" in i.op_str:
            try:
                part = i.op_str.split("#")[-1].rstrip("]")
                neg = part.startswith("-")
                imm = int(part.lstrip("-"), 0)
                tgt = i.address + 8 + (-imm if neg else imm)
                if BASE <= tgt < BASE + len(img) and u32(img, tgt) == GUI_COLOR_MAGIC:
                    saw_magic = True
            except Exception:
                pass
        if i.mnemonic == "str":
            stores.append(i.op_str)
        if i.mnemonic == "bl":
            try:
                bls.append(int(i.op_str.lstrip("#"), 16))
            except Exception:
                pass
    print(f"  [OK] color_resolve refs GUI_COLOR_MAGIC=0x{GUI_COLOR_MAGIC:X}: {saw_magic}")
    print(f"  [OK] color_resolve stores: {stores}")
    print(f"  [OK] color_resolve bls: {[hex(x) for x in bls]}")
    if not saw_magic:
        raise CheckFailure("88CCE4 must reference GUI_COLOR_MAGIC *0x2C70")
    # 88CCE4 stores out[0]=color[0x10], out[4]=color[0x14], out[8]=&color[0x18]
    if not any("#8]" in s or "#0x8]" in s for s in stores):
        raise CheckFailure("88CCE4 must store resolved+8")
    if 0x0088C1F8 not in bls or 0x0088C200 not in bls:
        raise CheckFailure("88CCE4 must call C1F8/C200")


def emu_check_color_resolve_and_encoding(img):
    """Emulate 88CCE4: verify resolved struct feeds 88A274 solid-nibble path."""
    U = require_unicorn()
    h = EmuHarness(img, U)
    h.stub_locks()
    setup_gui_globals(h, make_synthetic_ctx(h, 16, 16, 16, BUF_MAP_BASE))

    color_addr = 0x00040000
    make_color_obj(h, color_addr, 0x5A)
    out_addr = 0x00040100
    for i in range(0, 0x20, 4):
        h.write_u32(out_addr + i, 0xDEADDEAD)

    r0 = h.call(COLOR_RESOLVE, r0=color_addr, r1=out_addr)
    if r0 != 0:
        raise CheckFailure(f"color_resolve returned 0x{r0:X}, expected 0")
    out0 = h.read_u32(out_addr + 0)   # color[0x10] = type = 2
    out4 = h.read_u32(out_addr + 4)   # color[0x14] = subtype = 1
    out8 = h.read_u32(out_addr + 8)   # &color[0x18]
    print(f"  [OK] color_resolve out: +0=0x{out0:X} +4=0x{out4:X} +8=0x{out8:X}")
    if (out0, out4) != (2, 1):
        raise CheckFailure(f"resolved type/subtype wrong: {(out0,out4)}")
    if out8 != color_addr + 0x18:
        raise CheckFailure(f"resolved data ptr wrong: 0x{out8:X}")
    color_byte = h.read_u32(out8) & 0xFF
    if color_byte != 0x5A:
        raise CheckFailure(f"color byte wrong: 0x{color_byte:X}")
    print(f"  [OK] color encoding: solid nibble byte 0x{color_byte:02X} at resolved+10 ptr")


def check_no_skip_on_missing_dep(img):
    """Static/behavioral guard: script must not silently skip emu checks."""
    # Behavioral: require_unicorn raises CheckFailure on missing dep.
    # We can't uninstall unicorn here, but we can assert the function exists
    # and that emu tests call it (by source inspection of this file).
    src_path = os.path.abspath(__file__)
    src = open(src_path, 'r', encoding='utf-8').read()
    bad = "[SK" + "IP] unicorn unavailable"
    if bad in src:
        raise CheckFailure("script contains SKIP-on-missing-unicorn path")
    if 'return\n\n    # Positive' in src:
        raise CheckFailure("suspicious early return in emu path")
    # Ensure require_unicorn is used.
    if src.count('require_unicorn()') < 5:
        raise CheckFailure("require_unicorn() not used enough; emu checks may skip")
    print(f"  [OK] no SKIP-on-missing-unicorn paths; require_unicorn used {src.count('require_unicorn()')} times")


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else DEC_DEFAULT
    if not os.path.isabs(path):
        if not os.path.exists(path):
            alt = os.path.join(os.path.dirname(os.path.dirname(__file__)), path)
            if os.path.exists(alt):
                path = alt
    print(f"image: {path}")
    img = load_image(path)
    print(f"size: {len(img)} sha256: {hashlib.sha256(img).hexdigest()}")

    checks = [
        ("guarded primitives", check_guarded_primitives),
        ("negative guard control", check_negative_guard),
        ("box calls low fill", check_box_calls_low),
        ("gui_redraw clip+callback", check_gui_redraw_clip),
        ("clip set/restore structure", check_clip_set_restores),
        ("gctx magic check", check_ctx_magic),
        ("window_create stores", check_window_create_stores),
        ("no forbidden insns in guarded", check_no_forbidden_in_guarded),
        ("bitmap prim dispatch", check_bitmap_dispatch),
        ("low_box_fill structure", check_low_box_fill_structure),
        ("fill_dispatch structure", check_fill_dispatch_structure),
        ("fast_fill_nibble structure", check_fast_fill_nibble_structure),
        ("color_resolve structure", check_color_resolve_structure),
        ("no skip on missing dep", check_no_skip_on_missing_dep),
        # Emulated: require_unicorn() fails hard if missing.
        ("emu clip_intersect actual clipping", emu_check_clip_intersect),
        ("emu box_fill coordinate translation", emu_check_coord_translation),
        ("emu packed-pixel stride semantics", emu_check_packed_pixel_stride),
        ("emu packed-pixel odd edge", emu_check_packed_pixel_odd_edge),
        ("emu stride semantics", emu_check_stride_semantics),
        ("emu guarded buffer overflow negative", emu_check_guarded_buffer_overflow),
        ("emu low_box_fill clip+translation", emu_check_low_box_fill_clipping_and_translation),
        ("emu box_fill end-to-end translation", emu_check_box_fill_translation_end_to_end),
        ("emu GUI_FLAG halving + mutation", emu_check_gui_flag_halving),
        ("emu stride mutation control", emu_check_mutation_wrong_stride),
        ("emu executed vs stubbed distinction", emu_check_mutation_stub_not_real),
        ("emu color_resolve + encoding", emu_check_color_resolve_and_encoding),
    ]

    failed = 0
    for name, fn in checks:
        print(f"\n== {name} ==")
        try:
            fn(img)
        except Exception as e:
            failed += 1
            print(f"  [FAIL] {e}")
            traceback.print_exc()
    if failed:
        print(f"\nFAILED: {failed}/{len(checks)} checks")
        return 1
    print(f"\nPASS: {len(checks)} checks")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
