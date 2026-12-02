#!/usr/bin/env python3
"""Reconcile the route-B runtime with the EOS 30D bootloader's native loader contract (LC1-LC6).

The contract is what this body's bootloader hands over (docs/BOOTLOADER_ASSESSMENT_30D.md §5.3,
bootloader_check BL10-BL12): to the main firmware at 0xFF810000 on a stock boot, and to
AUTOEXEC.BIN at 0x00800000 in mode 6. The runtime is payload/autoload/entry.S plus
payload/runtime/boot.c: it replays a ROM block, copies .data, and enters a RAM clone of Canon's
usrInit. This tool runs both paths up to usrInit and compares the state each one leaves.

  LC1 stage-1 handoff   stage 1 leaves c1 = PU, I/D caches, ITCM and DTCM on (BL10, BL12); mode 6
                        enters the *built* AUTOEXEC.BIN at 0x00800000 with that state. Its jump
                        routine 0x10BBAC copies the vectors to 0, clears c1.V, invalidates the I- and
                        D-cache (no clean) and enters; V is set again only after a returning image
  LC2 Canon cold entry  0xFF810000 -> usrInit runs no protection-unit, cache or TCM operation, writes
                        exactly 0xC0400008 and 0xC0000010, sets sp = 0x1900, r0 = 2, and copies .data
                        with the DMA routine; the ROM block entry.S replays (0xFF81017C) has no caller,
                        and Canon's own restart (sysToMonitor) jumps to 0xFF810004, not to it
  LC3 PU never set up   Canon's main firmware turns the protection unit on only to restore a state
                        that mmuLibInit read from c1 at boot; vmEnable is reached only from
                        sysToMonitor with FALSE; cacheEnable writes c1 only while the PU is on.
                        Emulated: c1 = 0x78 at mmuLibInit leaves the PU and both caches off
  LC4 runtime vs ROM    the built image, run from LC1's entry state to its usrInit clone, against
                        LC2's state at ROM usrInit: every item MATCH; usrInit BY DESIGN (R-63
                        reconciled 2026-12-02: c1, start type and MMIO now match the ROM). The
                        IO reference is the flag-set handoff: mode 1's exit 0x101CA8, executed from
                        the image, then the cold path's two writes (review 2026-12-02, D5)
  LC5 cache coherence   the same run under a write-back cache rule model (RAM is cacheable and
                        bufferable, BL12): no instruction is fetched from a line written since its
                        last clean + write-buffer drain + I-cache invalidate, no dirty line is
                        invalidated, and the .data DMA target holds no D-cache line at the copy
  LC6 flag-set fallback with the bootflag set and no startup card, stage 1 runs mode 1 and then
                        jumps to 0xFF810000 (BL3): mode 1 makes no CP15 write, so the main firmware
                        gets the flag-clear boot's c1; its MMIO writes stay in the GPIO block
                        0xC0220000, and mode 6 adds none outside it
  LC7 CF interface      with stage 2's CF_POWER 0x101BE0 executed (not stubbed), every register
      handoff           stage 2 writes holds the same value at usrInit on the flag-set fallback
                        (mode 1 -> 0xFF810000 -> usrInit) and on route B (mode 6 -> the built
                        image -> its usrInit clone). Mode 6 enters the image with the card powered
                        ([0xC0220084] = 0x46, [0xC0220088] = 0x48); mode 1 powers it down at
                        0x101CA8 before Canon starts, so the image must do the same
  LC8 refusal signal    with a usrInit word that differs from 1.0.6, the image refuses before any
                        Canon code: one CF-lamp write (lit), then a branch-to-self with IRQ/FIQ
                        masked. The signal needs no timing (the caches stay on, so a busy-wait
                        blink would run at an unmeasured speed)

Static scans cover direct branches, literal pools and literal-based loads and stores; a pointer
formed any other way would be missed (stated in RESEARCH.md §4r). The emulation models CP15 as
registers only (no protection faults, caches or TCM), stubs the .data DMA routine (it waits on a DMA
interrupt) and maps MMIO as plain memory. LC5 is a rule model of the ARM946E-S c7 operations ([DOC]),
not a cache simulator; LC6 stubs the CF and FAT routines as bootloader_check does, so their own MMIO
is not seen; LC7 executes CF_POWER but still stubs the CF controller and FAT routines, so the ATA
controller block (0xC0203000) is not compared. Nothing here touches a camera, card, flash or NVRAM.

Usage (WSL):
    OUT=/tmp/sl_autoload bash payload/autoload/build.sh
    python3 -I tools/loader_contract_check.py IMAGE --main item1_MAIN_FIRMWARE.bin \\
        --payload /tmp/sl_autoload/sl_autoload.bin --symbols /tmp/sl_autoload/sl_autoload.syms
"""
import argparse
import hashlib
import os
import struct
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS)

import bootloader_check as blc  # noqa: E402
from unicorn import (Uc, UcError, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE,  # noqa: E402
                     UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE)
from unicorn.arm_const import (UC_ARM_REG_CPSR, UC_ARM_REG_FP, UC_ARM_REG_LR,  # noqa: E402
                               UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                               UC_ARM_REG_SP, UC_CPU_ARM_946)

MAIN_SHA256 = "0eb3bf7f0138d5f3398e1e4436b284537685efff2ac7549960da9402d88488e3"
MAIN = 0xFF810000
NOP = 0xE1A00000
RET = 0x00F00000

# c1 bits (ARM946E-S TRM, [DOC])
PU, DCACHE, ICACHE, VHIGH, DTCM_EN, ITCM_EN = 1, 1 << 2, 1 << 12, 1 << 13, 1 << 16, 1 << 18
C1_RESET = 0x78                                  # bits 3-6 read as one
HANDOFF_C1 = 0xC005107D                          # PU, D, I, DTCM, ITCM, bits 30-31; V = 0
OLD_ENTRY_C1 = 0x78                              # what entry.S wrote before the R-63 reconciliation

# Canon's cold path, main firmware 1.0.6
COLD, DMA_COPY, DMA_END, USRINIT, USRINIT_END = 0xFF810000, 0xFF8100BC, 0xFF810164, 0xFF810B6C, 0xFF810C64
WARM_BLOCK, WARM_END = 0xFF81017C, 0xFF810258    # the block entry.S transcribes (ends b usrInit)
DATA_SRC, DATA_DST, DATA_LEN = 0xFFB58FD0, 0x1900, 0xD5F0
BSS_START, BSS_END = 0xEEF0, 0x2CE70             # cleared by usrInit (0xFF810B88)
COLD_IO = [(0xC0400008, 0x00430005), (0xC0000010, 0xD9C50000)]
COLD_R0 = 0xC0000000                             # r0 = 2 at 0xFF810000 is overwritten at 0xFF810054/60
START_TYPE, BOOTLINE_INIT = 0x2AB20, 0xFF8105A8  # usrInit stores r0; the only reader tests bit 1
BOOTLINE_DEFAULT, BOOTLINE_KEEP, BOOT_LINE = 0xFF8105E4, 0xFF810608, 0x1000
STM_R0, STM_CALL, STM_TARGET, STM_JUMP = 0xFF810430, 0xFF810468, 0xFF810448, 0xFF810474
DMA_WFI = 0xFF810138                             # mcr p15, 0, r0, c15, c8, 2 (wait for interrupt)

# VxWorks mmuLib / cacheLib in the main firmware (names inferred from behaviour, RESEARCH.md §4r)
MMU_LIB_INIT, VM_ARCH_ENABLE, VM_ENABLE = 0xFFB56F5C, 0xFFB56E28, 0xFFB3E858
PU_ON, PU_OFF = 0xFFB3016C, 0xFFB30180
C1_READ, C1_RMW, C1_SHADOW_W = 0xFFB2D214, 0xFFB2D228, 0xFFB2D250
STATE_RESTORE, VM_ENABLE_ON = 0xFFB56BC8, 0xFFB56E90
CACHE_ENABLE, PU_GATE = 0xFFB58060, 0xFFB57B94
C1_READ_PTR, C1_RMW_PTR, CACHE_SHADOW, CACHE_DATA_ON = 0xE294, 0xE298, 0xEEBC, 0xECCC
PU_FLAG, VM_INFO, MMU_FUNCS, MMU_TABLE = 0x25334, 0xEA40, 0x26C00, 0xEDA0
C1_WRITERS = {0xFF810180: "clears", 0xFFB2D244: "operand", 0xFFB2D274: "operand", 0xFFB2FE84: "keeps",
              0xFFB2FF58: "keeps", 0xFFB30178: "sets", 0xFFB3018C: "clears"}

# The runtime (payload/runtime/rom30d.h)
STAGE2 = (blc.S2_RAM, blc.S2_BSS)
SYSMEMTOP, RESERVE = 0x180000, 0x2000
USRINIT_CHANGES = {0xFF810C0C: (0xE1A03000, 0xE2403A02), 0xFF810C60: (0xFF810A10, "sl_root")}
EXPECTED = {"entry": "MATCH", "mode": "MATCH", "startType": "MATCH", "stack": "MATCH", ".data copy": "MATCH",
            "c1": "MATCH", "TCM regions": "MATCH", "IO before usrInit": "MATCH", "usrInit": "BY DESIGN",
            "memory": "MATCH"}

# Stage 2's jump routine (enters a FIR or AUTOEXEC.BIN) and its cache/c1 helpers, 30D bootloader
JUMP, JUMP_CALLER, VEC_LIT = 0x10BBAC, 0x10135C, 0x10BC04
V_CLEAR, V_SET, I_INV, D_INV, CLEAN0, ENTER = 0x10BB78, 0x10BB90, 0x10BA4C, 0x10BA6C, 0x10BAD8, 0x10BBF8
JUMP_CALLS = {0x10BBCC: V_CLEAR, 0x10BBD0: I_INV, 0x10BBD4: D_INV, 0x10BBD8: CLEAN0, 0x10BBE0: ENTER,
              0x10BBE8: V_SET}
JUMP_WORDS = {0x10BB80: 0xE3C44A02, 0x10BB84: 0xEE014F10, 0x10BB98: 0xE3844A02, 0x10BB9C: 0xEE014F10,
              0x10BA54: 0xEE074F15, 0x10BA74: 0xEE074F16, 0x10BAE0: 0xEE074F3A, 0x10BBFC: 0xE1A0F001}
CF_GPIO_OFF = 0x101CA8                           # mode 1 ends here: [0xC0220084] = 0, [0xC0220088] = 0x40
GPIO_BLOCK = (0xC0220000, 0xC0221000)

# LC5: RAM region 5 is cacheable and bufferable (write-back), the ITCM at [0, 0x1000) is not (BL12)
LINE, CACHED_RAM = 32, (0x1000, 0x8000000)


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def mw(m, a):
    return u32(m, a - MAIN)


def ror(v, r):
    return ((v >> r) | (v << (32 - r))) & 0xFFFFFFFF if r else v


def imm(w):
    return ror(w & 0xFF, 2 * ((w >> 8) & 15))


def btarget(a, w):
    off = w & 0xFFFFFF
    off -= 0x1000000 if off & 0x800000 else 0
    return (a + 8 + 4 * off) & 0xFFFFFFFF


def is_branch(w):
    return (w >> 28) != 0xF and (w & 0x0E000000) == 0x0A000000


def rom_of(ram):
    """ROM address of a .data word's initial value."""
    return DATA_SRC + ram - DATA_DST


# ---------------------------------------------------------------------------------------
# Static scans of the main firmware
def refs(m, target):
    """(direct branches to target, literal words equal to target)."""
    br, lit = [], []
    for o in range(0, len(m) - 3, 4):
        w, a = u32(m, o), MAIN + o
        if is_branch(w) and btarget(a, w) == target:
            br.append(a)
        if w == target:
            lit.append(a)
    return br, lit


def refs_into(m, lo, hi):
    """Branches or literal words that point into [lo, hi), from outside it."""
    out = []
    for o in range(0, len(m) - 3, 4):
        w, a = u32(m, o), MAIN + o
        if lo <= a < hi:
            continue
        if (is_branch(w) and lo <= btarget(a, w) < hi) or lo <= w < hi:
            out.append(a)
    return out


def lit_loads(m, value):
    """[(address, rd)] of every `ldr rd, [pc, #+-imm]` whose literal is value."""
    out = []
    for o in range(0, len(m) - 3, 4):
        w = u32(m, o)
        if (w >> 28) != 0xF and (w & 0x0F7F0000) == 0x051F0000:
            off = w & 0xFFF
            lo = o + 8 + (off if w & (1 << 23) else -off)
            if 0 <= lo <= len(m) - 4 and u32(m, lo) == value:
                out.append((MAIN + o, (w >> 12) & 15))
    return out


def base_uses(m, a, reg, n=24):
    """[(address, 'ldr'|'str', offset, rd)] of word loads/stores based on reg after a, until reg is
    redefined or the straight line ends."""
    uses = []
    for i in range(1, n + 1):
        b = a + 4 * i
        w = mw(m, b)
        cond = w >> 28
        if cond == 0xF:
            break
        if (w & 0x0E400000) == 0x04000000 and ((w >> 16) & 15) == reg:       # ldr/str word, imm offset
            off = w & 0xFFF
            load, rd = bool(w & (1 << 20)), (w >> 12) & 15
            uses.append((b, "ldr" if load else "str", off if w & (1 << 23) else -off, rd))
            if load and rd == reg:
                break
            continue
        dp = (w & 0x0C000000) == 0 and (w & 0x0F0000F0) not in (0x00000090,)
        if dp and ((w >> 12) & 15) == reg and ((w >> 21) & 15) not in (8, 9, 10, 11):
            break
        if (w & 0x0C100000) == 0x04100000 and ((w >> 12) & 15) == reg:
            break
        if (w & 0x0F000000) == 0x0A000000 and cond == 0xE:                    # unconditional b
            break
        if w in (0xE1A0F00E, 0xE12FFF1E) or (w & 0x0FFF8000) == 0x08BD8000:   # return
            break
    return uses


def uses_of(m, value):
    return [(a, u) for a, rd in lit_loads(m, value) for u in base_uses(m, a, rd)]


def classify_c1(m, a):
    """What an `mcr p15, 0, rd, c1, c0, 0` at a can do to bit 0 (PU): sets / clears / keeps / operand."""
    rd = (mw(m, a) >> 12) & 15
    sets = clears = 0
    generic = False
    for i in range(1, 8):
        x = mw(m, a - 4 * i)
        if x == 0xEE110F10 | (rd << 12):                                        # mrc c1 -> rd: RMW base
            if sets & PU:
                return "sets"
            if generic:
                return "operand"
            return "clears" if clears & PU else "keeps"
        if (x & 0x0FFFF000) == 0x03A00000 | (rd << 12):                         # mov rd, #imm
            v = (imm(x) | sets) & ~clears
            return "sets" if v & PU else "clears"
        if (x & 0x0FFFF000) == 0x03800000 | (rd << 16) | (rd << 12):            # orr rd, rd, #imm
            sets |= imm(x)
        elif (x & 0x0FFFF000) == 0x03C00000 | (rd << 16) | (rd << 12):          # bic rd, rd, #imm
            clears |= imm(x)
        elif (x & 0x0C000000) == 0 and ((x >> 12) & 15) == rd and ((x >> 21) & 15) not in (8, 9, 10, 11):
            generic = True                                                      # rd from a register
        elif (x & 0x0C100000) == 0x04100000 and ((x >> 12) & 15) == rd:
            generic = True                                                      # rd loaded from memory
    return "sets" if sets & PU else "operand"


def c1_writers(m):
    return {MAIN + o: classify_c1(m, MAIN + o) for o in range(0, len(m) - 3, 4)
            if (u32(m, o) & 0xFFFF0FFF) == 0xEE010F10}


def cp15_ops(m, lo, hi):
    return [a for a in range(lo, hi, 4) if (mw(m, a) >> 28) == 0xE and (mw(m, a) & 0x0F000F10) == 0x0E000F10]


# ---------------------------------------------------------------------------------------
# LC5: write-back cache bookkeeping (ARM946E-S c7 semantics, [DOC]; Canon's bootloader uses the same
# operations, 0x10BA4C-0x10BAE8). The loader's jump routine invalidates both caches, so it starts empty.
class Coherence:
    def __init__(self):
        self.present, self.dirty, self.undrained, self.istale = set(), set(), set(), set()
        self.violations, self.fetched, self.cleaned, self.iinv, self.dma_checked = [], set(), 0, 0, []

    @staticmethod
    def line(a):
        return a & ~(LINE - 1)

    @staticmethod
    def cached(a):
        return CACHED_RAM[0] <= a < CACHED_RAM[1]

    def bad(self, what):
        if len(self.violations) < 8:
            self.violations.append(what)

    def access(self, a, n, write):
        for x in range(self.line(a), a + n, LINE):
            if self.cached(x):
                self.present.add(x)
                if write:
                    self.dirty.add(x)
                    self.istale.add(x)

    def fetch(self, a):
        x = self.line(a)
        if not self.cached(x):
            return
        self.fetched.add(x)
        if x in self.dirty:
            self.bad("fetch 0x%X: line written, not cleaned to memory" % a)
        elif x in self.undrained:
            self.bad("fetch 0x%X: line cleaned, write buffer not drained" % a)
        if x in self.istale:
            self.bad("fetch 0x%X: line written since the last I-cache invalidate" % a)

    def c7(self, crm, op2, v):
        x = self.line(v)
        if (crm, op2) in ((10, 1), (14, 1)):                         # clean (and invalidate) D line
            if x in self.dirty:
                self.dirty.discard(x)
                self.undrained.add(x)
                self.cleaned += 1
            if crm == 14:
                self.present.discard(x)
        elif (crm, op2) == (6, 1):                                   # invalidate D line
            if x in self.dirty:
                self.bad("D line 0x%X invalidated while dirty" % x)
            self.present.discard(x)
            self.dirty.discard(x)
        elif (crm, op2) == (6, 0):                                   # invalidate D-cache
            if self.dirty:
                self.bad("D-cache invalidated with %d dirty lines" % len(self.dirty))
            self.present.clear()
            self.dirty.clear()
        elif (crm, op2) == (10, 4):                                  # drain write buffer
            self.undrained.clear()
        elif (crm, op2) == (5, 0):                                   # invalidate I-cache
            self.istale.clear()
            self.iinv += 1
        elif (crm, op2) == (5, 1):
            self.istale.discard(x)
        else:
            self.bad("c7 op c%d,%d not modelled" % (crm, op2))

    def dma(self, dst, n):
        held = sorted(x for x in self.present if dst <= x + LINE - 1 and x < dst + n)
        self.dma_checked.append((dst, n, len(held)))
        if held:
            self.bad("DMA target [0x%X, 0x%X) has %d D-cache lines (first 0x%X)" % (dst, dst + n, len(held), held[0]))


# ---------------------------------------------------------------------------------------
# Emulation: the main firmware with a register-level CP15 model
class Machine:
    def __init__(self, m, c1, payload=None, coh=None):
        self.m, self.ops, self.io, self.dma, self.stop, self.coh = m, [], [], [], None, coh
        self.cp = {(1, 0, 0): c1, (9, 1, 0): 0x40000006, (9, 1, 1): 0x00000006}   # stage 1's TCM regions
        self.stubs, self.stops = {DMA_COPY: self.dma_copy}, {}
        u = self.u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        u.ctl_set_cpu_model(UC_CPU_ARM_946)
        for a, n in ((0, 0x1000000), (0x40000000, 0x10000), (0xC0000000, 0x1000000), (0xFF800000, 0x800000)):
            u.mem_map(a, n)
        u.mem_write(MAIN, bytes(m))
        if payload is not None:
            u.mem_write(blc.RAM_EXEC, bytes(payload))
        u.hook_add(UC_HOOK_CODE, self.on_code)
        u.hook_add(UC_HOOK_MEM_WRITE, self.on_io, begin=0xC0000000, end=0xC0FFFFFF)
        if coh is not None:
            u.hook_add(UC_HOOK_MEM_READ, lambda uc, acc, a, n, v, _: coh.access(a, n, False), begin=0, end=0xFFFFFF)
            u.hook_add(UC_HOOK_MEM_WRITE, lambda uc, acc, a, n, v, _: coh.access(a, n, True), begin=0, end=0xFFFFFF)

    def dma_copy(self, u):
        src, dst, words = (u.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
        self.dma.append((src, dst, words))
        if self.coh is not None:
            self.coh.dma(dst, 4 * words)
        if MAIN <= src and src + 4 * words <= MAIN + len(self.m) and dst + 4 * words <= 0x1000000:
            u.mem_write(dst, bytes(self.m[src - MAIN:src - MAIN + 4 * words]))

    def on_io(self, uc, access, addr, size, value, _):
        self.io.append((addr, value & 0xFFFFFFFF))

    def on_code(self, uc, addr, size, _):
        if self.coh is not None:
            self.coh.fetch(addr)
        if addr in self.stops:
            self.stop = self.stops[addr]
            uc.emu_stop()
            return
        if addr in self.stubs:
            self.stubs[addr](uc)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            return
        w = u32(uc.mem_read(addr, 4), 0)
        if (w >> 28) == 0xE and (w & 0x0F000F10) == 0x0E000F10:
            crn, rd, crm, op2 = (w >> 16) & 15, (w >> 12) & 15, w & 15, (w >> 5) & 7
            reg = UC_ARM_REG_R0 + rd if rd < 13 else None
            if w & (1 << 20):
                v = self.cp.get((crn, crm, op2), 0)
                if reg is not None:
                    uc.reg_write(reg, v)
                self.ops.append((addr, "mrc", crn, crm, op2, v))
            else:
                v = uc.reg_read(reg) if reg is not None else 0
                if crn in (1, 2, 3, 5, 6, 9):
                    self.cp[(crn, crm, op2)] = v
                if crn == 7 and self.coh is not None:
                    self.coh.c7(crm, op2, v)
                self.ops.append((addr, "mcr", crn, crm, op2, v))
            uc.reg_write(UC_ARM_REG_PC, addr + 4)

    @property
    def c1(self):
        return self.cp[(1, 0, 0)]

    def run(self, start, regs, count=3_000_000):
        u = self.u
        for r, v in regs.items():
            u.reg_write(r, v & 0xFFFFFFFF)
        self.stop = None
        try:
            u.emu_start(start, 0xFFFFFFFF, count=count)
        except UcError as e:
            return "UCERR %s @%08X" % (e, u.reg_read(UC_ARM_REG_PC))
        return self.stop or "COUNT"

    def call(self, fn, args):
        self.stops[RET] = "RET"
        regs = {UC_ARM_REG_CPSR: 0xD3, UC_ARM_REG_SP: 0x00E00000, UC_ARM_REG_LR: RET}
        regs.update({UC_ARM_REG_R0 + i: v for i, v in enumerate(args)})
        return self.run(fn, regs), self.u.reg_read(UC_ARM_REG_R0)

    def get32(self, a):
        return u32(self.u.mem_read(a, 4), 0)


def handoff_c1(d, k):
    c1 = C1_RESET
    for crn, _, _, v in (blc.cp15_writes(d, k, blc.PU_SETUP, blc.PU_SETUP + 0x80)
                         + blc.cp15_writes(d, k, *blc.TCM_SETUP)):
        if crn == 1:
            c1 = (c1 | v[0]) & ~v[1] & 0xFFFFFFFF
    return c1


def cold_entry(m, c1):
    """Canon's cold path from 0xFF810000 to usrInit, as the stock boot runs it."""
    mc = Machine(m, c1)
    mc.stops[USRINIT] = "USRINIT"
    stop = mc.run(COLD, {UC_ARM_REG_CPSR: 0xD3, UC_ARM_REG_SP: 0x40000F00, UC_ARM_REG_FP: 0xA5A5A5A5})
    u = mc.u
    return {"stop": stop, "ops": mc.ops, "io": mc.io, "dma": mc.dma, "c1": mc.c1, "cp": dict(mc.cp),
            "sp": u.reg_read(UC_ARM_REG_SP), "r0": u.reg_read(UC_ARM_REG_R0), "fp": u.reg_read(UC_ARM_REG_FP),
            "cpsr": u.reg_read(UC_ARM_REG_CPSR)}


def pu_session(m, c1):
    """mmuLibInit(4 KB pages), then cacheEnable(DATA) and cacheEnable(INSTRUCTION), with .data as the
    cold-boot copy leaves it and c1 = c1 at the start."""
    mc = Machine(m, c1)
    mc.u.mem_write(DATA_DST, bytes(m[DATA_SRC - MAIN:DATA_SRC - MAIN + DATA_LEN]))
    s1, r_init = mc.call(MMU_LIB_INIT, (0x1000,))
    flag = mc.get32(PU_FLAG)
    n = len(mc.ops)
    s2, r_d = mc.call(CACHE_ENABLE, (1,))
    s3, r_i = mc.call(CACHE_ENABLE, (0,))
    c1_writes = [v for a, k, crn, crm, op2, v in mc.ops[n:] if k == "mcr" and crn == 1]
    return {"stops": (s1, s2, s3), "ret": (r_init, r_d, r_i), "flag": flag, "c1": mc.c1, "c1_writes": c1_writes,
            "shadow": mc.get32(CACHE_SHADOW), "data_on": mc.get32(CACHE_DATA_ON)}


def bootline_branch(m, start_type, line_word):
    """Which way usrRoot's bootline routine goes for a stored start type and the word at 0x1000."""
    mc = Machine(m, HANDOFF_C1)
    mc.u.mem_write(DATA_DST, bytes(m[DATA_SRC - MAIN:DATA_SRC - MAIN + DATA_LEN]))
    mc.u.mem_write(START_TYPE, struct.pack("<I", start_type))
    mc.u.mem_write(BOOT_LINE, struct.pack("<I", line_word))
    mc.stops.update({BOOTLINE_DEFAULT: "DEFAULT", BOOTLINE_KEEP: "KEEP"})
    return mc.call(BOOTLINE_INIT, (BOOT_LINE,))[0]


def io_summary(writes):
    groups = {}
    for a, val in writes:
        groups.setdefault((a & ~0xFFF, val), []).append(a)
    return ", ".join("0x%X%s = 0x%X" % (min(v), ("..0x%X x%d" % (max(v), len(v))) if len(v) > 1 else "", val)
                     for (_, val), v in sorted(groups.items()))


def load_syms(text):
    out = {}
    for line in text.splitlines():
        p = line.split()
        if len(p) == 3:
            out[p[2]] = int(p[0], 16)
    return out


def runtime_path(m, payload, syms, entry, coh=None):
    """The built image from the bootloader's AUTOEXEC.BIN entry state to its usrInit clone."""
    mc = Machine(m, HANDOFF_C1, payload, coh)
    clone = syms["usrinit_clone"]
    mc.stops.update({clone: "CLONE", syms["refuse"]: "REFUSE"})
    regs = {UC_ARM_REG_R0: entry["r0"], UC_ARM_REG_R1: entry["r1"], UC_ARM_REG_LR: entry["lr"],
            UC_ARM_REG_SP: entry["sp"], UC_ARM_REG_CPSR: entry["cpsr"]}
    stop = mc.run(blc.RAM_EXEC, regs)
    u = mc.u
    n = (USRINIT_END - USRINIT) // 4
    return {"stop": stop, "ops": mc.ops, "io": mc.io, "dma": mc.dma, "c1": mc.c1, "cp": dict(mc.cp),
            "sp": u.reg_read(UC_ARM_REG_SP), "r0": u.reg_read(UC_ARM_REG_R0),
            "cpsr": u.reg_read(UC_ARM_REG_CPSR), "clone": bytes(u.mem_read(clone, 4 * n)), "clone_at": clone}


def clone_diff(m, clone, base):
    retargeted, changes = 0, {}
    for i in range(len(clone) // 4):
        src, w, c = USRINIT + 4 * i, mw(m, USRINIT + 4 * i), u32(clone, 4 * i)
        if c == w:
            continue
        if is_branch(w) and is_branch(c) and (w ^ c) >> 24 == 0 and btarget(src, w) == btarget(base + 4 * i, c):
            retargeted += 1
            continue
        changes[src] = (w, c)
    return retargeted, changes


# ---------------------------------------------------------------------------------------
# Checks
def lc1_handoff(d, ctx):
    k = blc.constants(d)
    ok10, det10 = blc.bl10_handoff_cp15(d, {"consts": k})
    ok12, det12 = blc.bl12_reset_pu(d, {"consts": k})
    c1 = handoff_c1(d, k)
    stop, screens, reads, st = blc.boot_disk_mode(d, {"AUTOEXEC.BIN": ctx["payload"]})
    p = ctx["payload"]
    entry_ok = (stop == "JUMP" and not screens and st["r0"] == 0 and st["r1"] == blc.RAM_EXEC
                and st["cpsr"] & 0xDF == 0xD3 and 0x40000000 <= st["sp"] < 0x40001000
                and st["file"][:len(p)] == p)
    if entry_ok:
        ctx["entry"] = {k2: st[k2] for k2 in ("r0", "r1", "lr", "sp", "cpsr")}
    jr = jump_routine(d)
    ok = ok10 and ok12 and c1 == HANDOFF_C1 and entry_ok and not jr
    return ok, ("c1 at the handoff 0x%08X (PU %d, D %d, I %d, DTCM %d, ITCM %d, V %d); BL10 %s, BL12 %s; mode 6 "
                "enters the built image (%d B) at 0x%X with r0=%d r1=0x%X lr=0x%X sp=0x%X cpsr=0x%X; jump routine "
                "0x%X (only caller 0x%X): vectors 0xFFFF0000 -> 0, V clear 0x%X, I-inv 0x%X, D-inv 0x%X (no clean), "
                "enter; V set 0x%X only after a return" % (
                    c1, c1 & PU, bool(c1 & DCACHE), bool(c1 & ICACHE), bool(c1 & DTCM_EN), bool(c1 & ITCM_EN),
                    bool(c1 & VHIGH), "pass" if ok10 else "FAIL", "pass" if ok12 else "FAIL", len(p),
                    blc.RAM_EXEC, st["r0"], st["r1"], st["lr"], st["sp"], st["cpsr"], JUMP, JUMP_CALLER,
                    V_CLEAR, I_INV, D_INV, V_SET)
                if ok else "c1 0x%X bl10 %s bl12 %s stop %s screens %s jump routine %s st %r" % (
                    c1, det10 if not ok10 else "ok", det12 if not ok12 else "ok", stop, screens, jr or "ok",
                    {k2: v for k2, v in st.items() if k2 != "file"}))


def s2_callers(d, target):
    """Direct branches in stage-2 text to target."""
    out = []
    for a in range(blc.S2_RAM, blc.S2_TEXT_END, 4):
        w = blc.word(d, a)
        if is_branch(w) and btarget(a, w) == target:
            out.append(a)
    return out


def jump_routine(d):
    """[] if stage 2's jump routine is as traced: what any loaded image is entered with."""
    bad = []
    for site, fn in JUMP_CALLS.items():
        w = blc.word(d, site)
        if w >> 24 != 0xEB or btarget(site, w) != fn:
            bad.append("call 0x%X" % site)
    for a, w in JUMP_WORDS.items():
        if blc.word(d, a) != w:
            bad.append("word 0x%X" % a)
    if blc.word(d, VEC_LIT) != blc.BASE or blc.word(d, JUMP + 8) != 0xE3A08000:
        bad.append("vector copy")
    for fn, callers in ((V_CLEAR, [0x10BBCC]), (V_SET, [0x10BBE8]), (JUMP, [JUMP_CALLER])):
        if s2_callers(d, fn) != callers:
            bad.append("callers of 0x%X %s" % (fn, [hex(a) for a in s2_callers(d, fn)]))
    return bad


def lc2_cold_entry(d, ctx):
    m = ctx["main"]
    r = cold_entry(m, HANDOFF_C1)
    ctx["rom"] = r
    bad = []
    if r["stop"] != "USRINIT" or r["ops"] or r["io"] != COLD_IO or r["sp"] != 0x1900 or r["r0"] != COLD_R0 \
            or r["fp"] != 0 or r["dma"] != [(DATA_SRC, DATA_DST, DATA_LEN >> 2)] or r["c1"] != HANDOFF_C1:
        bad.append(("path", r["stop"], r["ops"], r["io"], hex(r["sp"]), r["r0"], hex(r["fp"]), r["dma"]))
    dma_cp = cp15_ops(m, DMA_COPY, DMA_END)
    if dma_cp != [DMA_WFI] or mw(m, DMA_WFI) != 0xEE0F0F58:
        bad.append(("dma cp15", [hex(a) for a in dma_cp]))
    into = refs_into(m, WARM_BLOCK, WARM_END)
    if into:
        bad.append(("warm block referenced", [hex(a) for a in into]))
    t = imm(mw(m, STM_TARGET)) + imm(mw(m, STM_TARGET + 4)) + imm(mw(m, STM_TARGET + 8))
    if (t & 0xFFFFFFFF) != COLD + 4 or mw(m, STM_JUMP) != 0xE1A0F004 or mw(m, COLD + 4) >> 24 != 0xEA \
            or btarget(COLD + 4, mw(m, COLD + 4)) != 0xFF810054:
        bad.append(("sysToMonitor target", hex(t & 0xFFFFFFFF)))
    return not bad, ("0xFF810000 -> usrInit: no CP15 operation; IO writes %s; sp=0x%X fp=0; r0=0x%X (the 2 set "
                     "at 0xFF810000 is overwritten by the IO base); .data copy "
                     "(0x%X -> 0x%X, %d words) by the DMA routine, whose only CP15 op is wait-for-interrupt at "
                     "0x%X; c1 at usrInit = the handoff 0x%08X. The block at 0x%X has no branch or literal "
                     "reference; sysToMonitor enters 0x%X -> 0xFF810054" % (
                         ", ".join("[0x%X]=0x%X" % x for x in COLD_IO), r["sp"], r["r0"], DATA_SRC, DATA_DST,
                         DATA_LEN >> 2, DMA_WFI, r["c1"], WARM_BLOCK, COLD + 4)
                     if not bad else "%r" % (bad[0],))


def lc3_pu(d, ctx):
    m = ctx["main"]
    bad = []
    w = c1_writers(m)
    if w != C1_WRITERS:
        bad.append(("c1 writers", {hex(a): v for a, v in w.items()}))
    # who can reach a c1 write that may set the PU bit
    if refs(m, PU_ON) != ([STATE_RESTORE, VM_ENABLE_ON], []):
        bad.append(("PU_ON refs", refs(m, PU_ON)))
    if refs(m, C1_RMW) != ([], [0xFFB57070, rom_of(C1_RMW_PTR)]) or refs(m, C1_SHADOW_W) != ([], []):
        bad.append(("c1 RMW refs", refs(m, C1_RMW), refs(m, C1_SHADOW_W)))
    rmw = uses_of(m, C1_RMW_PTR)
    if sorted((a, u[0]) for a, u in rmw if u[1] == "ldr" and u[3] == 15) != [(0xFFB56E5C, 0xFFB56E78),
                                                                             (0xFFB580DC, 0xFFB580E8)] \
            or [u[0] for a, u in rmw if u[1] == "str"] != [0xFFB5704C]:
        bad.append(("[0xE298] users", rmw))
    rd = uses_of(m, C1_READ_PTR)
    if [u[0] for a, u in rd if u[1] == "str"] != [0xFFB57040] or mw(m, 0xFFB57034) & 0xFFFFF000 != 0xE59F2000 \
            or mw(m, rom_of(C1_READ_PTR)) != C1_READ or mw(m, C1_READ) != 0xEE110F10 \
            or mw(m, C1_READ + 4) != 0xE1A0F00E:
        bad.append(("[0xE294] = hardware c1 read", rd))
    # gates in front of each PU-setting path
    g = [mw(m, 0xFFB56BB4) == 0xE5932000, mw(m, 0xFFB56BB8) == 0xE3520000,
         mw(m, 0xFFB56BBC) >> 24 == 0x0A and btarget(0xFFB56BBC, mw(m, 0xFFB56BBC)) == 0xFFB56BCC,
         (0xFFB56BB0, 3) in lit_loads(m, PU_FLAG),
         mw(m, 0xFFB56E2C) == 0xE1A04000, mw(m, 0xFFB56E34) == 0xE3540000,
         mw(m, 0xFFB56E4C) >> 24 == 0x0A and btarget(0xFFB56E4C, mw(m, 0xFFB56E4C)) == 0xFFB56EBC,
         btarget(0xFFB56EC0, mw(m, 0xFFB56EC0)) == PU_OFF and mw(m, 0xFFB56EC0) >> 24 == 0xEB,
         btarget(0xFFB580BC, mw(m, 0xFFB580BC)) == PU_GATE and mw(m, 0xFFB580C0) == 0xE3500000,
         mw(m, 0xFFB580C4) >> 24 == 0x0A and btarget(0xFFB580C4, mw(m, 0xFFB580C4)) == 0xFFB580EC,
         mw(m, 0xFFB57BA0) == 0xE593F000 and mw(m, 0xFFB57BA4) == 0xE2000001]
    if not all(g):
        bad.append(("gates", g))
    flag = sorted(u[0] for a, u in uses_of(m, PU_FLAG) if u[1] == "str")
    if flag != [0xFFB56EE8, 0xFFB56FEC] or not BSS_START <= PU_FLAG < BSS_END \
            or mw(m, 0xFFB56FE4) != 0xE2000001 or (0xFFB56FB0, 10) not in lit_loads(m, C1_READ_PTR):
        bad.append(("PU flag writers", flag))
    # vmEnable: the only route into vmArchEnable, and its only caller
    vm = [refs(m, VM_ARCH_ENABLE) == ([], [rom_of(MMU_TABLE + 0xC)]),
          (0xFFB56F70, 6) in lit_loads(m, MMU_TABLE) and (0xFFB56F74, 5) in lit_loads(m, MMU_FUNCS),
          [u[0] for a, u in uses_of(m, MMU_FUNCS) if u[2] == 0xC] == [0xFFB3E864],
          VM_ENABLE <= 0xFFB3E864 < VM_ENABLE + 0x14,
          refs(m, VM_ENABLE) == ([], [0xFFB3ECBC]),
          [(u[0], u[1]) for a, u in uses_of(m, VM_INFO) if u[2] == 0x14] == [(0xFF810458, "ldr"),
                                                                             (0xFFB3EC74, "str")],
          mw(m, STM_R0) == 0xE3A00000, mw(m, STM_CALL) == 0xE1A0F003,
          not any(((mw(m, a) & 0x0C000000) == 0 and (mw(m, a) >> 12) & 15 == 0
                   and (mw(m, a) >> 21) & 15 not in (8, 9, 10, 11))
                  or ((mw(m, a) & 0x0C100000) == 0x04100000 and (mw(m, a) >> 12) & 15 == 0)
                  for a in range(STM_R0 + 4, STM_CALL, 4))]
    if not all(vm):
        bad.append(("vmEnable route", vm))
    # emulated: what mmuLibInit and cacheEnable do with each c1
    runs = {c: pu_session(m, c) for c in (OLD_ENTRY_C1, HANDOFF_C1, OLD_ENTRY_C1 | PU)}
    e, h, p = runs[OLD_ENTRY_C1], runs[HANDOFF_C1], runs[OLD_ENTRY_C1 | PU]
    emu_ok = (all(r["stops"] == ("RET",) * 3 and r["ret"] == (0, 0, 0) for r in runs.values())
              and e["flag"] == 0 and not e["c1_writes"] and e["c1"] == OLD_ENTRY_C1 and e["data_on"] == 0
              and e["shadow"] & (DCACHE | ICACHE) == DCACHE | ICACHE
              and h["flag"] == 1 and h["c1_writes"] and h["c1"] & (PU | DCACHE | ICACHE) == PU | DCACHE | ICACHE
              and p["flag"] == 1 and p["c1"] & (DCACHE | ICACHE) == DCACHE | ICACHE and p["data_on"] == 1)
    if not emu_ok:
        bad.append(("emulation", {hex(c): (r["stops"], r["ret"], r["flag"], hex(r["c1"]), r["c1_writes"],
                                          hex(r["shadow"]), r["data_on"]) for c, r in runs.items()}))
    ctx["pu"] = runs
    return not bad, ("c1 writers %d, one sets the PU (0x%X), two take it from an operand; 0x%X is called only "
                     "from the restore at 0x%X (if [0x%X] != 0) and vmArchEnable(TRUE); the c1 RMW through "
                     "[0x%X] only from vmArchEnable(TRUE) and cacheEnable behind the PU test 0x%X; [0x%X] is set "
                     "only by mmuLibInit (c1 & 1, read via [0x%X] = mrc c1) and vmArchEnable; vmArchEnable is "
                     "reached only via vmEnable from sysToMonitor with r0 = 0. Emulated mmuLibInit + cacheEnable: "
                     "c1=0x78 -> flag 0, c1 stays 0x%X (caches recorded in the shadow only); c1=0x%08X -> flag 1, "
                     "c1 0x%X; c1=0x79 -> flag 1, c1 0x%X" % (
                         len(w), 0xFFB30178, PU_ON, STATE_RESTORE, PU_FLAG, C1_RMW_PTR, PU_GATE, PU_FLAG,
                         C1_READ_PTR, e["c1"], HANDOFF_C1, h["c1"], p["c1"])
                     if not bad else "%r" % (bad[0],))


def lc4_runtime(d, ctx):
    m, p, s = ctx["main"], ctx["payload"], ctx["syms"]
    rom = ctx.get("rom") or cold_entry(m, HANDOFF_C1)
    entry = ctx.get("entry") or {"r0": 0, "r1": blc.RAM_EXEC, "lr": blc.JUMP_RET, "sp": 0x40000F00, "cpsr": 0xD3}
    r = runtime_path(m, p, s, entry)
    if r["stop"] != "CLONE":
        return False, "the built image did not reach its usrInit clone: %s" % r["stop"]
    retargeted, changes = clone_diff(m, r["clone"], r["clone_at"])
    want_changes = {a: (w, s.get(c, c) if isinstance(c, str) else c) for a, (w, c) in USRINIT_CHANGES.items()}
    lo, hi = s["_start"], s["_bss_end"]
    exit_io = mode1_exit_io(d)
    flagset_io = (exit_io or []) + rom["io"]                   # Canon's flag-set handoff, in order
    extra = [x for x in r["io"] if x not in flagset_io]
    v, why = {}, {}

    def put(item, ok, detail, diverge="DIVERGES"):
        v[item], why[item] = ("MATCH" if ok else diverge), detail

    put("entry", u32(p, 0) == 0xEA00000E and ctx.get("entry") is not None,
        "contract: offset 0 at 0x%X (BL11); image: b sl_entry" % blc.RAM_EXEC)
    put("mode", r["cpsr"] & 0xDF == rom["cpsr"] & 0xDF == 0xD3, "cpsr 0x%X / 0x%X" % (rom["cpsr"], r["cpsr"]))
    st_refs = sorted(a for a, u in uses_of(m, START_TYPE) if u[1] == "ldr")
    lines = {(t, w): bootline_branch(m, t, w) for t, w in ((rom["r0"], 0), (r["r0"], 0), (rom["r0"], 0x41414141))}
    same = (lines[(rom["r0"], 0)] == lines[(r["r0"], 0)] == "DEFAULT" and lines[(rom["r0"], 0x41414141)] == "KEEP"
            and st_refs == [BOOTLINE_INIT + 4])
    put("startType", r["r0"] == rom["r0"], "r0 0x%X / 0x%X; only reader 0x%X (bit 1): with [0x%X] = 0, as mode 6 "
        "leaves it, both take %s; a non-empty bootline is %s under the ROM value only%s" % (
            rom["r0"], r["r0"], BOOTLINE_INIT, BOOT_LINE, lines[(rom["r0"], 0)], lines[(rom["r0"], 0x41414141)],
            "" if same else " (EFFECT CHECK FAILED %r %s)" % (lines, [hex(a) for a in st_refs])))
    ctx["bootline_same"] = same
    put("stack", 0x1800 <= r["sp"] <= rom["sp"] == 0x1900,
        "sp 0x%X / 0x%X (sl_boot_c frame %d B)" % (rom["sp"], r["sp"], rom["sp"] - r["sp"]))
    put(".data copy", r["dma"] == rom["dma"], "DMA routine (src, dst, words) %s / %s" % tuple(
        ", ".join("(0x%X, 0x%X, 0x%X)" % x for x in y) for y in (rom["dma"], r["dma"])))
    put("c1", r["c1"] == rom["c1"], "0x%08X / 0x%08X (PU, caches and TCM enables %s)" % (
        rom["c1"], r["c1"], "kept" if r["c1"] == rom["c1"] else "off"))
    put("TCM regions", all(r["cp"].get(k) == rom["cp"].get(k) for k in ((9, 1, 0), (9, 1, 1))),
        "c9 DTCM 0x%X ITCM 0x%X / 0x%X 0x%X" % (rom["cp"][(9, 1, 0)], rom["cp"][(9, 1, 1)],
                                                r["cp"][(9, 1, 0)], r["cp"][(9, 1, 1)]))
    put("IO before usrInit", exit_io is not None and r["io"] == flagset_io,
        "flag-set handoff %d writes (mode 1's exit 0x%X: %s; then the cold path's %d); runtime %d: %s" % (
            len(flagset_io), CF_GPIO_OFF, ", ".join("[0x%X]=0x%X" % x for x in exit_io or []), len(rom["io"]),
            len(r["io"]), "the same, in order" if r["io"] == flagset_io else
            "the handoff's plus %s" % io_summary(extra) if extra else "%s" % ["0x%X=0x%X" % x for x in r["io"]]))
    v["usrInit"] = "BY DESIGN" if changes == want_changes else "DIVERGES"
    why["usrInit"] = "RAM clone at 0x%X: %d branches retargeted to the same ROM targets; changes %s" % (
        r["clone_at"], retargeted, ", ".join("0x%X: 0x%08X -> 0x%08X" % (a, w, c) for a, (w, c) in
                                             sorted(changes.items())))
    put("memory", lo >= STAGE2[1] and hi <= SYSMEMTOP and lo >= SYSMEMTOP - RESERVE
        and not (lo < blc.RAM_EXEC + len(p) and blc.RAM_EXEC < hi) and r["stop"] == "CLONE",
        "image [0x%X, 0x%X) inside the 8 KB reserve below 0x%X; stage 2 [0x%X, 0x%X); load [0x%X, 0x%X)" % (
            lo, hi, SYSMEMTOP, STAGE2[0], STAGE2[1], blc.RAM_EXEC, blc.RAM_EXEC + len(p)))
    ctx["lc4"] = (v, why, r)
    ok = v == EXPECTED and same
    table = "; ".join("%s %s" % (k, v[k]) for k in EXPECTED)
    return ok, (table if ok else "verdicts differ from the documented set: " + ", ".join(
        "%s %s (expected %s: %s)" % (k, v.get(k), EXPECTED[k], why.get(k)) for k in EXPECTED if v.get(k) != EXPECTED[k])
        + ("" if same else "; start-type reader analysis failed"))


def lc5_coherence(d, ctx):
    m, p, s = ctx["main"], ctx["payload"], ctx["syms"]
    entry = ctx.get("entry") or {"r0": 0, "r1": blc.RAM_EXEC, "lr": blc.JUMP_RET, "sp": 0x40000F00, "cpsr": 0xD3}
    coh = Coherence()
    r = runtime_path(m, p, s, entry, coh)
    linked = {x for x in coh.fetched if s["_start"] <= x < s["_bss_end"]}
    clone = coh.line(r["clone_at"])
    ok = (r["stop"] == "CLONE" and not coh.violations and clone in coh.fetched and linked
          and coh.dma_checked == [(DATA_DST, DATA_LEN, 0)])
    return ok, ("runtime path to the usrInit clone under the write-back rules: %d lines cleaned, %d I-cache "
                "invalidates, %d linked lines executed (clone 0x%X included), .data DMA target [0x%X, 0x%X) "
                "held no D-cache line; no violation" % (
                    coh.cleaned, coh.iinv, len(linked), r["clone_at"], DATA_DST, DATA_DST + DATA_LEN)
                if ok else "stop %s violations %s dma %s clone fetched %s" % (
                    r["stop"], coh.violations, coh.dma_checked, clone in coh.fetched))


def stage2_mode(d, mode, disk, files):
    """Stage 2 in mode 1 or 6 (CF and FAT routines stubbed as in bootloader_check): stop, MMIO and CP15 writes."""
    io, cp = [], []

    def setup(u):
        u.mem_write(0x1000, b"\xA5" * (0x100000 - 0x1000))
        u.hook_add(UC_HOOK_MEM_WRITE, lambda uc, acc, a, n, v, _: io.append((a, v & 0xFFFFFFFF)),
                   begin=0xC0000000, end=0xC0FFFFFF)

        def code(uc, a, n, _):
            w = u32(uc.mem_read(a, 4), 0)
            if (w >> 28) == 0xE and (w & 0x0F100F10) == 0x0E000F10:
                cp.append((a, (w >> 16) & 15, w & 15, (w >> 5) & 7))
        u.hook_add(UC_HOOK_CODE, code, begin=blc.S2_RAM, end=blc.S2_END)
    log = []
    hooks = dict(blc.text_hooks(log))
    hooks.update(blc.file_hooks(files, log))
    hooks.update(blc.cf_hooks(disk, log))

    def ret(v):
        return lambda uc: uc.reg_write(UC_ARM_REG_R0, v)
    hooks.update({blc.FAT_INIT: ret(0), blc.CF_POWER: ret(0), blc.SCREEN: ret(0),
                  blc.FLAG_WRITE: lambda uc: "FLAG_WRITE", blc.CF_WRITE: lambda uc: "CF_WRITE",
                  blc.S2_MENU: lambda uc: "MENU", blc.RAM_EXEC: lambda uc: "JUMP"})
    hooks.update({a: (lambda uc: "FLASH") for a in blc.FLASH_PRIMS})
    u, stop = blc.call(d, blc.S2_RAM, (mode,), hooks, setup)
    return stop, u.reg_read(UC_ARM_REG_R0), io, cp


def lc6_fallback(d, ctx):
    marked = blc.sector_disk({0: blc.mbr([(0, 6, 63)]), 63: blc.vbr(blc.FAT16_MARKS)})
    plain = blc.sector_disk({0: blc.mbr([(0, 6, 63)]), 63: blc.vbr(())})
    bad = []
    flagged = {k: blc.stage1(d, 0, 0, 0, blc.ON, blc.ON, disk) for k, disk in (("no card", 1), ("startup disk", 0))}
    clear = blc.stage1(d, 0, 0, 0, 0, blc.ON, 1)
    if flagged["no card"] != ((1,), "MAIN") or flagged["startup disk"] != ((1, 6), "MENU") or clear != ((), "MAIN"):
        bad.append(("stage 1", flagged, clear))
    runs = {"mode 1, unmarked card": stage2_mode(d, 1, plain, {}), "mode 1, marked card": stage2_mode(d, 1, marked, {}),
            "mode 6, AUTOEXEC.BIN": stage2_mode(d, 6, marked, {"AUTOEXEC.BIN": ctx["payload"]})}
    io = {k: {a for a, _ in r[2]} for k, r in runs.items()}
    for k, (stop, r0, w, cp) in runs.items():
        if k.startswith("mode 1") and (stop != "RET" or cp):
            bad.append((k, stop, cp))
        if any(not GPIO_BLOCK[0] <= a < GPIO_BLOCK[1] for a in io[k]):
            bad.append((k, "MMIO outside the GPIO block", sorted(hex(a) for a in io[k])))
    if not io["mode 6, AUTOEXEC.BIN"] <= io["mode 1, unmarked card"]:
        bad.append(("mode 6 adds MMIO", sorted(hex(a) for a in io["mode 6, AUTOEXEC.BIN"])))
    if s2_callers(d, CF_GPIO_OFF)[:1] != [0x100050]:
        bad.append(("mode 1 exit", [hex(a) for a in s2_callers(d, CF_GPIO_OFF)]))
    one = runs["mode 1, unmarked card"][2]
    return not bad, ("bootflag set: no card -> modes (1,) -> 0xFF810000, startup disk -> (1, 6); flag clear -> "
                     "0xFF810000 directly. Mode 1 makes no CP15 write (c1 at the main-firmware jump = 0x%08X, as on "
                     "a flag-clear boot) and writes only %s (the last two via 0x%X); mode 6 writes only %s before "
                     "the jump (CF/FAT routines stubbed)" % (
                         HANDOFF_C1, ", ".join("[0x%X]=0x%X" % x for x in one), CF_GPIO_OFF,
                         ", ".join(sorted("0x%X" % a for a in io["mode 6, AUTOEXEC.BIN"])))
                     if not bad else "%r" % (bad[0],))


def mmio_log(io):
    """A setup hook for blc.call that appends every MMIO write to io."""
    def setup(u):
        u.mem_write(0x1000, b"\xA5" * (0x100000 - 0x1000))
        u.hook_add(UC_HOOK_MEM_WRITE, lambda uc, acc, a, n, v, _: io.append((a, v & 0xFFFFFFFF)),
                   begin=0xC0000000, end=0xC0FFFFFF)
    return setup


def mode1_exit_io(d):
    """The MMIO writes of mode 1's exit routine 0x101CA8, executed from the image (None if it does not
    return)."""
    io = []
    _, stop = blc.call(d, CF_GPIO_OFF, (), {}, mmio_log(io))
    return io if stop == "RET" else None


def stage2_cf_handoff(d, mode, disk, files):
    """Stage 2 in mode 1 or 6 with CF_POWER executed; the CF controller and FAT routines stay stubbed.
    Returns (stop, MMIO writes in order)."""
    io, log = [], []
    hooks = dict(blc.text_hooks(log))
    hooks.update(blc.file_hooks(files, log))
    hooks.update(blc.cf_hooks(disk, log))

    def ret(v):
        return lambda uc: uc.reg_write(UC_ARM_REG_R0, v)
    hooks.update({blc.FAT_INIT: ret(0), blc.SCREEN: ret(0),
                  blc.FLAG_WRITE: lambda uc: "FLAG_WRITE", blc.CF_WRITE: lambda uc: "CF_WRITE",
                  blc.S2_MENU: lambda uc: "MENU", blc.RAM_EXEC: lambda uc: "JUMP"})
    hooks.update({a: (lambda uc: "FLASH") for a in blc.FLASH_PRIMS})
    _, stop = blc.call(d, blc.S2_RAM, (mode,), hooks, mmio_log(io))
    return stop, io


def lc7_cf_handoff(d, ctx):
    m, p, s = ctx["main"], ctx["payload"], ctx["syms"]
    marked = blc.sector_disk({0: blc.mbr([(0, 6, 63)]), 63: blc.vbr(blc.FAT16_MARKS)})
    plain = blc.sector_disk({0: blc.mbr([(0, 6, 63)]), 63: blc.vbr(())})
    stop1, io1 = stage2_cf_handoff(d, 1, plain, {})
    stop6, io6 = stage2_cf_handoff(d, 6, marked, {"AUTOEXEC.BIN": p})
    rom = ctx.get("rom") or cold_entry(m, HANDOFF_C1)
    lc4 = ctx.get("lc4")
    entry = ctx.get("entry") or {"r0": 0, "r1": blc.RAM_EXEC, "lr": blc.JUMP_RET, "sp": 0x40000F00, "cpsr": 0xD3}
    r = lc4[2] if lc4 else runtime_path(m, p, s, entry)
    regs = sorted({a for a, _ in io1} | {a for a, _ in io6})          # every register stage 2 writes

    def final(seq):
        st = {}
        for a, v in seq:
            st[a] = v
        return {a: st.get(a) for a in regs}
    jump, stock, routeb = final(io6), final(io1 + rom["io"]), final(io6 + r["io"])
    diff = [a for a in regs if stock[a] != routeb[a]]
    ok = stop1 == "RET" and stop6 == "JUMP" and r["stop"] == "CLONE" and regs and not diff

    def show(st, keys):
        return ", ".join("[0x%X]=%s" % (a, "-" if st[a] is None else "0x%X" % st[a]) for a in keys)
    cf = [a for a in regs if a in (0xC0220084, 0xC0220088)]
    return ok, ("stage 2 writes %d registers; mode 6 enters the image with %s (card powered); at usrInit "
                "the flag-set fallback (mode 1 -> 0xFF810000) and route B (mode 6 -> image -> clone) both "
                "hold %s" % (len(regs), show(jump, cf), show(routeb, regs))
                if ok else "stops mode 1 %s, mode 6 %s, runtime %s; differ at usrInit: fallback %s / route B %s" % (
                    stop1, stop6, r["stop"], show(stock, diff), show(routeb, diff)))


LED_CF, BRANCH_SELF = 0xC02200A0, 0xEAFFFFFE


def lc8_refusal(d, ctx):
    """A main image whose usrInit root literal differs: the built image must refuse before any Canon
    code, light the CF lamp once and stop on a branch-to-self with IRQ/FIQ masked (timing-free)."""
    m, p, s = bytearray(ctx["main"]), ctx["payload"], ctx["syms"]
    put_word(m, 0xFF810C60 - MAIN, 0xFF810A14)
    mc = Machine(bytes(m), HANDOFF_C1, p)
    mc.stops.update({s["usrinit_clone"]: "CLONE", USRINIT: "USRINIT"})
    mark = {}

    def at_refuse(uc, a, n, _):
        mark.setdefault("io", len(mc.io))
    mc.u.hook_add(UC_HOOK_CODE, at_refuse, begin=s["refuse"], end=s["refuse"])
    entry = ctx.get("entry") or {"r0": 0, "r1": blc.RAM_EXEC, "lr": blc.JUMP_RET, "sp": 0x40000F00, "cpsr": 0xD3}
    stop = mc.run(blc.RAM_EXEC, {UC_ARM_REG_R0: entry["r0"], UC_ARM_REG_R1: entry["r1"],
                                 UC_ARM_REG_LR: entry["lr"], UC_ARM_REG_SP: entry["sp"],
                                 UC_ARM_REG_CPSR: entry["cpsr"]}, count=200_000)
    after = mc.io[mark["io"]:] if "io" in mark else []
    pc, cpsr = mc.u.reg_read(UC_ARM_REG_PC), mc.u.reg_read(UC_ARM_REG_CPSR)
    spin = u32(mc.u.mem_read(pc, 4), 0) == BRANCH_SELF and s["_start"] <= pc < s["_bss_start"]
    ok = (stop == "COUNT" and "io" in mark and len(after) == 1 and after[0][0] == LED_CF and after[0][1] & 2
          and spin and cpsr & 0xC0 == 0xC0)
    return ok, ("usrInit root literal 0xFF810A14: refused before usrInit; after refuse() one write [0x%X]=0x%X "
                "(lamp lit), then b . at 0x%X with IRQ/FIQ masked" % (LED_CF, after[0][1], pc)
                if ok else "stop %s, refuse %s, writes after it %s, pc 0x%X (%s), cpsr 0x%X" % (
                    stop, "entered" if "io" in mark else "NOT entered", ["0x%X=0x%X" % x for x in after[:4]],
                    pc, "b ." if spin else "not b .", cpsr))


CHECKS = (("LC1 stage-1 handoff", lc1_handoff), ("LC2 Canon cold entry", lc2_cold_entry),
          ("LC3 PU never set up", lc3_pu), ("LC4 runtime vs ROM", lc4_runtime),
          ("LC5 cache coherence", lc5_coherence), ("LC6 flag-set fallback", lc6_fallback),
          ("LC7 CF interface handoff", lc7_cf_handoff), ("LC8 refusal signal", lc8_refusal))


def run_all(d, ctx):
    ctx = dict(ctx)
    out = {}
    for name, fn in CHECKS:
        try:
            out[name] = fn(d, ctx)
        except Exception as e:                    # a control may crash the emulation: a failure
            out[name] = (False, "error %s: %s" % (type(e).__name__, e))
    return out, ctx


# ---------------------------------------------------------------------------------------
# Negative controls: each removes the behaviour a check relies on.
def put_word(buf, off, w):
    buf[off:off + 4] = struct.pack("<I", w)


def payload_patch(ctx, lo_sym, span, mask, want, new, nth=0):
    """Replace the nth word w with (w & mask) == want in [lo_sym, lo_sym + span) of the payload by new
    (a function of w). Raises if absent, so a control can never pass by finding nothing."""
    p, s = bytearray(ctx["payload"]), ctx["syms"]
    lo = s[lo_sym] - s["_start"]
    hits = [o for o in range(lo, min(lo + span, len(p)) - 3, 4) if u32(p, o) & mask == want]
    put_word(p, hits[nth], new(u32(p, hits[nth])))
    return dict(ctx, payload=bytes(p))


def c_entry_pu_off(d, ctx):                                   # msr cpsr_c -> mcr p15,0,r0,c1,c0,0 (r0 = 0)
    return d, payload_patch(ctx, "sl_entry", 4, 0xFFFFFFFF, 0xE321F0D3, lambda w: 0xEE010F10)


def c_start_type_2(d, ctx):                                   # sl_boot_c: mov r0, #0xC0000000 -> #2
    return d, payload_patch(ctx, "sl_boot_c", 0x200, 0xFFFFFFFF, 0xE3A00103, lambda w: 0xE3A00002)


def c_extra_io(d, ctx):                                       # [0xC0000010] -> [0xC0000014]
    return d, payload_patch(ctx, "sl_entry", 0x40, 0xFFFFFFFF, 0xE5801010, lambda w: 0xE5801014)


def c_no_cf_power_down(d, ctx):                               # entry: drop mode 1's CF power-down
    c = payload_patch(ctx, "sl_entry", 0x40, 0xFFFFFFFF, 0xE5812084, lambda w: NOP)   # str r2, [r1, #0x84]
    return d, payload_patch(c, "sl_entry", 0x40, 0xFFFFFFFF, 0xE5812088, lambda w: NOP)  # str r2, [r1, #0x88]


def c_refusal_lamp_off(d, ctx):                               # refuse(): orr #2 -> bic #2 (lamp stays dark)
    return d, payload_patch(ctx, "refuse", 0x20, 0xFFF00FFF, 0xE3800002,
                            lambda w: (w & ~0x01E00000) | 0x01C00000)


def c_no_image_clean(d, ctx):                                 # entry: drop the D-line clean
    return d, payload_patch(ctx, "sl_entry", 0xB0, 0xFFFF0FFF, 0xEE070F3A, lambda w: NOP)


def c_no_icache_inv(d, ctx):                                  # entry: drop the I-cache invalidate
    return d, payload_patch(ctx, "sl_entry", 0xB0, 0xFFFF0FFF, 0xEE070F15, lambda w: NOP)


def c_no_drain(d, ctx):                                       # entry: drop the write-buffer drain
    return d, payload_patch(ctx, "sl_entry", 0xB0, 0xFFFF0FFF, 0xEE070F9A, lambda w: NOP)


def c_no_clone_clean(d, ctx):                                 # sl_boot_c: drop the clone's D-line clean
    return d, payload_patch(ctx, "sl_boot_c", 0x200, 0xFFFF0FFF, 0xEE070F3A, lambda w: NOP)


def c_stack_in_data(d, ctx):                                  # entry: sp = 0x1A00, inside the .data DMA target
    return d, payload_patch(ctx, "sl_entry", 0xB0, 0xFFFFFFFF, 0xE3A0DC19, lambda w: 0xE3A0DC1A)


def c_jump_keeps_v(d, ctx):                                   # jump routine sets V instead of clearing it
    buf = bytearray(d)
    blc.patch(buf, 0x10BBCC, blc.enc_bl(0x10BBCC, V_SET))
    return buf, ctx


def c_mode1_io(d, ctx):                                       # mode 1's GPIO writes land in 0xC0200000
    buf = bytearray(d)
    if blc.word(buf, CF_GPIO_OFF) != 0xE3A00822:              # mov r0, #0x220000
        raise ValueError("0x%X is not mov r0, #0x220000" % CF_GPIO_OFF)
    blc.patch(buf, CF_GPIO_OFF, 0xE3A00602)                   # mov r0, #0x200000
    return buf, ctx


def c_vmenable_true(d, ctx):
    m = bytearray(ctx["main"])
    put_word(m, STM_R0 - MAIN, 0xE3A00001)                    # sysToMonitor: vmEnable(TRUE)
    return d, dict(ctx, main=bytes(m))


def c_cold_path_cp15(d, ctx):
    m = bytearray(ctx["main"])
    put_word(m, 0xFF810070 - MAIN, 0xEE070F15)                # mov fp, #0 -> mcr p15,0,r0,c7,c5,0
    return d, dict(ctx, main=bytes(m))


def c_cache_gate(d, ctx):
    m = bytearray(ctx["main"])
    put_word(m, 0xFFB57BA4 - MAIN, 0xE3A00001)                # PU test always "on"
    return d, dict(ctx, main=bytes(m))


def c_bootline_zero(d, ctx):
    m = bytearray(ctx["main"])
    put_word(m, 0xFF8105CC - MAIN, 0xE3530001)                # cmp r3, #1: an empty bootline is kept
    return d, dict(ctx, main=bytes(m))


def c_stage1_no_pu(d, ctx):
    buf = bytearray(d)
    blc.m_pu(buf)
    return buf, ctx


# Each control must trip exactly its declared set.
CONTROLS = (("entry-pu-off", c_entry_pu_off, {"LC4 runtime vs ROM"}),
            ("start-type-2", c_start_type_2, {"LC4 runtime vs ROM"}),
            ("extra-io", c_extra_io, {"LC4 runtime vs ROM"}),
            ("no-cf-power-down", c_no_cf_power_down, {"LC4 runtime vs ROM", "LC7 CF interface handoff"}),
            ("refusal-lamp-dark", c_refusal_lamp_off, {"LC8 refusal signal"}),
            ("no-image-clean", c_no_image_clean, {"LC5 cache coherence"}),
            ("no-icache-invalidate", c_no_icache_inv, {"LC5 cache coherence"}),
            ("no-drain", c_no_drain, {"LC5 cache coherence"}),
            ("no-clone-clean", c_no_clone_clean, {"LC5 cache coherence"}),
            ("stack-in-data", c_stack_in_data, {"LC4 runtime vs ROM", "LC5 cache coherence"}),
            ("vmenable-true", c_vmenable_true, {"LC3 PU never set up"}),
            ("cold-path-cp15", c_cold_path_cp15, {"LC2 Canon cold entry"}),
            ("cache-gate-removed", c_cache_gate, {"LC3 PU never set up"}),
            ("bootline-zero-kept", c_bootline_zero, {"LC4 runtime vs ROM"}),
            ("stage1-pu-map", c_stage1_no_pu, {"LC1 stage-1 handoff"}),
            ("jump-keeps-v", c_jump_keeps_v, {"LC1 stage-1 handoff"}),
            ("mode1-io", c_mode1_io, {"LC4 runtime vs ROM", "LC6 flag-set fallback", "LC7 CF interface handoff"}))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image", nargs="?", default=blc.DEFAULTS["image"])
    ap.add_argument("--main", default=blc.DEFAULTS["main"])
    ap.add_argument("--payload", default="/tmp/sl_autoload/sl_autoload.bin")
    ap.add_argument("--symbols", default="/tmp/sl_autoload/sl_autoload.syms")
    ap.add_argument("--no-controls", action="store_true")
    args = ap.parse_args()
    for p in (args.image, args.main, args.payload, args.symbols):
        if not os.path.exists(p):
            print("FAIL: input %s not found (Canon data stays outside git; build the payload first)" % p)
            return 2
    d = bytearray(open(args.image, "rb").read())
    main_fw = open(args.main, "rb").read()
    for name, data, want in (("image", d, blc.IMAGE_SHA256), ("main", main_fw, MAIN_SHA256)):
        if hashlib.sha256(data).hexdigest() != want:
            print("FAIL: %s sha256 %s is not the 30D 1.0.6 input" % (name, hashlib.sha256(data).hexdigest()))
            return 2
    payload = open(args.payload, "rb").read()
    ctx = {"main": main_fw, "payload": payload, "syms": load_syms(open(args.symbols).read())}
    print("inputs: image %s… main %s… payload %s (%d B)" % (
        hashlib.sha256(d).hexdigest()[:12], hashlib.sha256(main_fw).hexdigest()[:12],
        hashlib.sha256(payload).hexdigest(), len(payload)))
    failures = []
    res, out = run_all(d, ctx)
    for name, (ok, detail) in res.items():
        print("%s %-22s %s" % ("PASS" if ok else "FAIL", name, detail))
        if not ok:
            failures.append(name)
    if "lc4" in out:
        v, why, _ = out["lc4"]
        print("reconciliation (Canon's flag-set handoff and cold path / SL runtime, at usrInit):")
        for k in EXPECTED:
            print("  %-18s %-9s %s" % (k, v[k], why[k]))
    print("positive: %s" % ("PASS" if not failures else "FAIL"))
    if not args.no_controls:
        for cname, mut, expect in CONTROLS:
            md, mctx = mut(bytearray(d), ctx)
            tripped = {n for n, (ok, _) in run_all(md, mctx)[0].items() if not ok}
            if tripped == expect:
                print("control %-18s rejected (trips %s)" % (cname, ", ".join(sorted(tripped))))
            else:
                print("control %-18s NOT as declared (trips %s, expected %s)" % (
                    cname, sorted(tripped), sorted(expect)))
                failures.append("control:" + cname)
    print("RESULT: %s" % ("PASS" if not failures else "FAIL"))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
