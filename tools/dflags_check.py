#!/usr/bin/env python3
"""Offline validation of the D-FLAGS diagnostic and of R-62 on the EOS 30D bootloader (DF1-DF6).

Reviews docs/BOOTLOADER_ASSESSMENT_30D.md §7.2 (D-FLAGS) against Canon's own bootloader code
from this body's image (SHA-256 8b0ec62d...1080e), executed under Unicorn. Unlike
bootloader_check.py BL6, the flag sector is not stubbed: FLAG_READ 0x103B40, FLAG_WRITE 0x103A50,
the sector erase 0x101740 and the programming primitive 0x1017BC drive a command-level model of
the AMD/JEDEC NOR command set they use (unlock 0x555/0x2AA, 0x80/0x30 sector erase, 0x20 unlock
bypass, 0xA0 program, 0x90/0x00 bypass reset). Power loss is injected at every flash operation of
the launch rewrite, and every torn sector is fed back into Canon's stage-1 decision.

  DF1 launch rewrite   update mode erases sector 0 and programs back words 0-3 before any screen,
                       CF power or FIR read; words 0-2 are copied, the rest of sector 0 is erased
  DF2 write checking   the erase result is not checked; the verify compares 8 of the 16 bytes;
                       update mode ignores FLAG_WRITE's result and continues
  DF3 torn sector 0    tears inside the erase can leave the RAM-exec flag != -1, which sends every
                       power-on to RAM execution ahead of update mode; update mode copies that word
  DF4 D-FLAGS criteria AC5/AC6 hold for every pre-launch state (they test the rewrite, not the
                       body); AC3/AC4 follow from any observed stock boot; AC7 equals FIR acceptance
  DF5 zero-write check a marked card without AUTOEXEC.BIN: flag set -> UART menu, flag clear ->
                       stock boot with no card access; no flash or card write either way
  DF6 no write-free FIR every FIR load follows the rewrite; the write-free loader (mode 6) loads
                       only AUTOEXEC.BIN

The flash model completes each operation at once and cannot reproduce analogue tear values; a tear
inside the erase is enumerated over every decision-relevant class instead (each flag word equal or
not equal to 0xFFFFFFFF). Inputs stay outside git. Nothing here touches a camera, card or flash.

Usage:
    python3 -I tools/dflags_check.py IMAGE --fir 30d00106.fir [--no-controls]
"""
import argparse
import hashlib
import os
import struct
import sys
import zlib

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS)

import bootloader_check as blc  # noqa: E402
from unicorn import Uc, UcError, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE  # noqa: E402
from unicorn.arm_const import (UC_ARM_REG_CPSR, UC_ARM_REG_LR, UC_ARM_REG_PC,  # noqa: E402
                               UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_SP,
                               UC_CPU_ARM_946)

ON = blc.ON
FLASH, FLASH_LEN = 0xF8000000, 0x10000          # sectors 0-7 of the 8 x 8 KB bottom block
SECTOR = 0x2000
UNLOCK = [(0x555, 0xAA), (0x2AA, 0x55)]
NOP = 0xE1A00000
RET = 0x00F00000

MODE5_READ, MODE5_PLUS_C, MODE5_WRITE, MODE5_AFTER = 0x1000E8, 0x1000EC, 0x1000F8, 0x1000FC
FW_ERASE_CALL, FW_VERIFY_LEN, FW_COUNT0 = 0x103A7C, 0x103ACC, 0x103A70
S1_RAM_RETEST = 0xFFFF0230                     # beq 0xFFFF020C when [0xF8000008] == -1
S1_RAM_JUMP = 0xFFFF0234                       # mov r0, #0x800000 ; mov pc, r0
CF_OFF = 0x101CA8                              # called after BOOTDISK(1) in mode 1
LOADER_CALLS = {0x1001D8: "mode 5 ID check", 0x100214: "mode 5 load", 0x10029C: "mode 6 load",
                0x10105C: "mode not passed by stage 1"}
AC6_CRC = 0x4D1AFB06                           # CRC-32 of 8,176 bytes of 0xFF (D-FLAGS AC6)
REST = SECTOR - 16


# ---------------------------------------------------------------------------------------
# Flash model
class Flash:
    """16-bit NOR as Canon's 0x1016D0-0x1017F4 drive it. Operations complete at once.
    cut = n stops the emulation when the n-th operation starts (power lost during it);
    silent = {offset: mask} leaves those bits unprogrammed without a status error."""

    def __init__(self, image, cut=None, silent=None):
        self.mem = bytearray(image)
        self.ops, self.seq, self.bypass, self.prog, self.byp_reset = [], [], False, False, False
        self.cut, self.cut_hit, self.silent = cut, None, silent or {}
        self.fail = {}
        self.writes = 0

    def _op(self, uc, op):
        if self.cut is not None and len(self.ops) == self.cut and self.cut_hit is None:
            self.cut_hit = (len(self.ops), op, bytes(self.mem))
            uc.emu_stop()
            return False
        self.ops.append(op)
        return True

    def write(self, uc, off, size, value, _):
        self.writes += 1
        if self.cut_hit is not None:
            return
        value &= 0xFFFF
        if self.prog:
            self.prog = False
            if self._op(uc, ("program", off, value)):
                old = struct.unpack_from("<H", self.mem, off)[0]
                new = old & (value | self.silent.get(off, 0))
                struct.pack_into("<H", self.mem, off, new)
                if new != value and off not in self.silent:   # 0 -> 1 asked: DQ5 timeout
                    self.fail[off] = value
            return
        if self.bypass:
            if value == 0xA0:
                self.prog = True
            elif value == 0x90:
                self.byp_reset = True
            elif value == 0x00 and self.byp_reset:
                self.byp_reset = self.bypass = False
                self._op(uc, ("bypass", False))
            return
        self.seq.append((off >> 1, value))
        s = self.seq
        if s == UNLOCK[:len(s)] or s[:3] == UNLOCK + [(0x555, 0x80)] and s[3:] == UNLOCK[:len(s) - 3]:
            return
        if len(s) == 3 and s[:2] == UNLOCK:
            self.seq = []
            if s[2] == (0x555, 0xA0):
                self.prog = True
            elif s[2] == (0x555, 0x20):
                if self._op(uc, ("bypass", True)):
                    self.bypass = True
            return
        if len(s) == 6 and s[:3] == UNLOCK + [(0x555, 0x80)] and s[3:5] == UNLOCK:
            self.seq = []
            wa, v = s[5]
            if v == 0x30:
                base = (wa * 2) & ~(SECTOR - 1)
                if self._op(uc, ("erase", base)):
                    self.mem[base:base + SECTOR] = b"\xff" * SECTOR
            elif v == 0x10:
                if self._op(uc, ("chip-erase",)):
                    self.mem[:] = b"\xff" * len(self.mem)
            return
        self.seq = []                                  # reset (0xF0) or an unknown cycle

    def read(self, uc, off, size, _):
        if off in self.fail and size == 2:             # DQ7 complement + DQ5 set: failed operation
            return ((~self.fail[off]) & 0x80) | 0x20
        return int.from_bytes(self.mem[off:off + size], "little")


def flash_image(words, rest=None, board=ON):
    img = bytearray(b"\xff" * FLASH_LEN)
    struct.pack_into("<4I", img, 0, *words)
    if rest is not None:
        img[16:SECTOR] = rest
    struct.pack_into("<I", img, 0x2014, board)
    return bytes(img)


def machine(d, fl, stage2=True):
    u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    u.ctl_set_cpu_model(UC_CPU_ARM_946)
    for a, n in ((0, 0x1000000), (0x10000000, 0x1000000), (0x40000000, 0x10000),
                 (0xC0000000, 0x1000000), (0xF85F0000, 0x10000), (0xFF810000, 0x1000),
                 (blc.BASE, 0x10000)):
        u.mem_map(a, n)
    u.mmio_map(FLASH, FLASH_LEN, fl.read, None, fl.write, None)
    u.mem_write(blc.BASE, bytes(d))
    u.mem_write(0xF85F0000, b"\xff" * 0x10000)       # bind resource absent
    if stage2:
        u.mem_write(blc.S2_RAM, bytes(d[blc.S2_ROM:blc.S2_ROM + (blc.S2_END - blc.S2_RAM)]))
    return u


def emulate(u, start, stubs, stops, observe=None, count=60_000_000):
    """stubs: {addr: value|fn -> r0 or None}, return to lr. stops: {addr: label|fn}. observe:
    {addr: fn}, no control change. Returns the stop label, 'CUT', or an error string."""
    observe = observe or {}
    state = {"stop": None}

    def on_code(uc, addr, size, _):
        if addr in observe:
            observe[addr](uc)
        if addr in stops:
            v = stops[addr]
            state["stop"] = v(uc) if callable(v) else v
            if state["stop"] is not None:
                uc.emu_stop()
                return
        if addr in stubs:
            v = stubs[addr]
            r = v(uc) if callable(v) else v
            if r is not None:
                uc.reg_write(UC_ARM_REG_R0, r & 0xFFFFFFFF)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
    for a in set(stubs) | set(stops) | set(observe):
        u.hook_add(UC_HOOK_CODE, on_code, begin=a, end=a)
    try:
        u.emu_start(start, 0xFFFFFFFF, count=count)
    except UcError as e:
        return "UCERR %s @%08X" % (e, u.reg_read(UC_ARM_REG_PC))
    return state["stop"] or "COUNT"


def text(log):
    def puts(uc):
        log.append(blc.cstr(uc, uc.reg_read(UC_ARM_REG_R0)))
        return 0
    return {blc.S2_PUTS: puts, blc.S2_PRINTF: puts}


# ---------------------------------------------------------------------------------------
# Canon's update mode (mode 5) up to its first LCD screen, flash unstubbed.
def launch(d, words, rest=None, board=ON, cut=None, silent=None):
    fl = Flash(flash_image(words, rest, board), cut=cut, silent=silent)
    u = machine(d, fl)
    log, ev = [], {"order": []}
    stubs = dict(text(log))
    stubs.update({blc.FAT_INIT: 0})

    def mark(name):
        def fn(uc):
            ev["order"].append((name, len(fl.ops)))
            return name
        return fn

    def after_write(uc):
        ev["ret"] = uc.reg_read(UC_ARM_REG_R0)
    stops = {blc.SCREEN: mark("SCREEN"), blc.CF_POWER: mark("CF_POWER"), blc.FIRDIR: mark("FIRDIR"),
             blc.LOADFILE: mark("LOADFILE"), blc.S2_MENU: mark("MENU"), RET: "RET"}
    u.reg_write(UC_ARM_REG_CPSR, 0xD3)
    u.reg_write(UC_ARM_REG_SP, 0x40000F00)
    u.reg_write(UC_ARM_REG_LR, RET)
    u.reg_write(UC_ARM_REG_R0, 5)
    stop = emulate(u, blc.S2_RAM, stubs, stops, {MODE5_AFTER: after_write})
    if fl.cut_hit is not None:
        stop = "CUT"
    m = fl.mem
    return {"stop": stop, "ops": list(fl.ops), "words": struct.unpack_from("<4I", m, 0),
            "rest": bytes(m[16:SECTOR]), "board": struct.unpack_from("<I", m, 0x2014)[0],
            "ret": ev.get("ret"), "order": ev["order"], "cut": fl.cut_hit, "log": log}


def readout(r):
    """What D-FLAGS would display: four words, USED (bytes != 0xFF) and CRC-32 of the rest, board ID."""
    used = sum(1 for b in r["rest"] if b != 0xFF)
    return {"w": r["words"], "used": used, "crc": zlib.crc32(r["rest"]) & 0xFFFFFFFF, "board": r["board"]}


EXPECTED_OPS = [("erase", 0)] + [("bypass", True)] + [("program", 2 * i, None) for i in range(8)] + \
    [("bypass", False)]


def ops_match(ops, words):
    if len(ops) != len(EXPECTED_OPS):
        return False
    want = struct.pack("<4I", *words)
    for got, exp in zip(ops, EXPECTED_OPS):
        if got[0] != exp[0] or got[1] != exp[1]:
            return False
        if got[0] == "program" and got[2] != struct.unpack_from("<H", want, got[1])[0]:
            return False
    return True


# ---------------------------------------------------------------------------------------
def df1_rewrite(d, ctx):
    """Canon's mode 5 runs FLAG_READ -> FLAG_WRITE on sector 0 before anything else."""
    pattern = bytes((i * 37 + 11) & 0xFF for i in range(REST))
    pres = [((0, 0, ON, ON), None), ((0, ON, ON, ON), pattern), ((ON, 0, ON, 0x5A5A5A5A), pattern),
            ((0x12345678, 0x9ABCDEF0, 0, 0), b"\0" * REST)]
    bad, notes = [], []
    for words, rest in pres:
        r = launch(d, words, rest)
        want = (words[0], words[1], words[2], r["words"][3])
        first = r["order"][0] if r["order"] else None
        if r["stop"] != "SCREEN" or first != ("SCREEN", len(EXPECTED_OPS)) or \
                not ops_match(r["ops"], want) or r["words"][:3] != words[:3] or readout(r)["used"]:
            bad.append((words, r["stop"], r["order"], r["ops"][:3], [hex(x) for x in r["words"]],
                        readout(r)["used"]))
    if not bad:
        notes.append("4/4 pre-states: erase 0xF8000000, unlock bypass, 8 halfword programs of the "
                     "16 bytes read, bypass reset; all before the first screen, CF power or FIR "
                     "access; words 0-2 copied; rest of sector 0 erased (USED 0)")
    return not bad, notes[0] if not bad else "%r" % (bad[0],)


def df2_checking(d, ctx):
    """Static: erase result unused, verify length 8 bytes, mode 5 ignores the result.
    Emulated: a silent miss in bytes 8-15 is not reported; a miss in bytes 0-7 is, and mode 5
    continues either way."""
    bad = []
    if blc.word(d, FW_ERASE_CALL) != blc.enc_bl(FW_ERASE_CALL, 0x101740) or \
            blc.word(d, FW_ERASE_CALL + 4) != blc.enc_bl(FW_ERASE_CALL + 4, 0x1017CC):
        bad.append("erase result is consumed")
    if blc.word(d, FW_COUNT0) != 0x03A08008 or blc.word(d, FW_VERIFY_LEN) != 0xE1A02008:
        bad.append(("verify length", hex(blc.word(d, FW_COUNT0)), hex(blc.word(d, FW_VERIFY_LEN))))
    if blc.word(d, MODE5_WRITE) != blc.enc_bl(MODE5_WRITE, blc.FLAG_WRITE) or \
            blc.word(d, MODE5_AFTER) != blc.enc_bl(MODE5_AFTER, 0x103D68):
        bad.append("mode 5 consumes FLAG_WRITE's result")
    # RAM-exec word 0 (a copied torn value): its low halfword fails to program, silently.
    hi = launch(d, (0, 0, 0, ON), silent={8: 0x0001})
    lo = launch(d, (0, 0, ON, ON), silent={0: 0x0001})
    if not (hi["ret"] == 0 and hi["words"][2] == 1 and hi["stop"] == "SCREEN"):
        bad.append(("miss in bytes 8-15 reported or fatal", hi["ret"], hex(hi["words"][2]), hi["stop"]))
    if not (lo["ret"] == 1 and lo["words"][0] == 1 and lo["stop"] == "SCREEN"):
        bad.append(("miss in bytes 0-7 not reported or fatal", lo["ret"], hex(lo["words"][0]), lo["stop"]))
    return not bad, ("erase status unused (0x103A7C); verify compares r8 = 8 bytes of 16 "
                     "(0x103ACC); [0xF8000008] left 0x00000001 instead of 0 -> FLAG_WRITE returns 0; "
                     "[0xF8000000] left 1 -> returns 1; mode 5 continues to screen 0 in both"
                     if not bad else "%r" % (bad[0],))


def outcome(d, words, disk):
    modes, stop = blc.stage1(d, 0, 0, words[0], words[1], words[2], disk)
    if stop == "MAIN":
        return "FLAGGED_STOCK" if modes == (1,) else "STOCK"
    if stop == "RAM":
        return "RAM_EXEC"
    if stop == "MENU" and modes[-2:] == (5, 0):
        return "UPDATE"
    if stop == "MENU" and modes == (1, 6):
        return "CARD_BOOT"
    return "OTHER %r %s" % (modes, stop)


PLAIN, MARKED = 0xFFFFFFFB, 0


def torn_states(d, pre):
    """Every power-loss point of the launch rewrite -> the sector-0 word classes it can leave."""
    n = len(launch(d, pre)["ops"])
    out = []
    for cut in range(n):
        r = launch(d, pre, cut=cut)
        idx, op, mem = r["cut"]
        w = list(struct.unpack_from("<4I", mem, 0))
        if op[0] == "erase":
            for k in range(8):                       # indeterminate: each flag word -1 or not
                out.append(("erase", tuple(ON if (k >> j) & 1 else 0 for j in range(3)) + (0,)))
        elif op[0] == "program":
            off, val = op[1], op[2]
            for partial in {0xFFFF, val}:            # not yet programmed / programmed or partial
                m = bytearray(mem)
                struct.pack_into("<H", m, off, partial)
                out.append(("program %d" % (off // 2), struct.unpack_from("<4I", m, 0)))
        else:
            out.append(("%s %s" % op, tuple(w)))
    return n, out


def df3_tears(d, ctx):
    bad, seen = [], {}
    for pre in ((0, 0, ON, ON), (0, ON, ON, ON)):
        n, states = torn_states(d, pre)
        for phase, w in states:
            for disk, card in ((PLAIN, "plain"), (MARKED, "marked")):
                o = outcome(d, w, disk)
                seen.setdefault(phase.split()[0], set()).add((card, o))
                if o.startswith("OTHER"):
                    bad.append((pre, phase, w, card, o))
                if card == "plain" and (o == "RAM_EXEC") != (w[2] != ON):
                    bad.append(("RAM_EXEC iff RAM flag != -1", phase, w, o))
                if card == "marked" and (w[1] == ON or w[2] != ON) and o != "CARD_BOOT":
                    bad.append(("gate open but no card boot", phase, w, o))
    erased = outcome(d, (ON, ON, ON, ON), PLAIN)
    plain = lambda ph: {o for c, o in seen.get(ph, ()) if c == "plain"}  # noqa: E731
    if erased != "UPDATE":
        bad.append(("erased sector", erased))
    if plain("program") - {"UPDATE", "STOCK", "FLAGGED_STOCK"} or "RAM_EXEC" in plain("bypass"):
        bad.append(("program-phase tear", plain("program"), plain("bypass")))
    if not {"RAM_EXEC", "UPDATE", "STOCK", "FLAGGED_STOCK"} <= plain("erase"):
        bad.append(("erase-phase tear", plain("erase")))
    # Canon's way back does not repair it: stage 1 never reaches update mode, and update mode
    # (entered by a WDT reset) copies the RAM-exec word.
    kept = launch(d, (0, 0, 0, ON))
    if kept["words"][2] != 0 or kept["stop"] != "SCREEN":
        bad.append(("update mode repairs the RAM-exec word", hex(kept["words"][2])))
    return not bad, ("%d flash operations per launch; erased sector -> UPDATE; program-phase tears -> "
                     "%s; erase-phase tears -> %s; RAM_EXEC exactly when [0xF8000008] != -1 with no "
                     "startup card; a marked card still boots (CARD_BOOT); update mode copies the "
                     "word" % (n, sorted(plain("program")), sorted(plain("erase")))
                     if not bad else "%r" % (bad[0],))


def ac(ro, board_ok):
    w = ro["w"]
    return {"AC3": w[0] != ON, "AC4": w[2] == ON, "AC5": w[3] == ON,
            "AC6": ro["used"] == 0 and ro["crc"] == AC6_CRC,
            "AC7": board_ok, "AC8": w[1]}


def df4_criteria(d, ctx):
    bad = []
    if zlib.crc32(b"\xff" * REST) & 0xFFFFFFFF != AC6_CRC:
        bad.append(("AC6 constant", hex(zlib.crc32(b"\xff" * REST))))
    pattern = bytes((i * 91 + 7) & 0xFF for i in range(REST))
    states = [((m, b, r, c), rest) for m in (0, ON) for b in (0, ON) for r in (ON, 0)
              for c in (ON, 0x5A5A5A5A) for rest in (None, pattern)]
    stock = 0
    for words, rest in states:
        ro = readout(launch(d, words, rest))
        a = ac(ro, True)
        if not (a["AC5"] and a["AC6"]):
            bad.append(("AC5/AC6 depend on the pre-launch state", words, hex(ro["w"][3]), ro["used"]))
        if ro["w"][:3] != words[:3]:
            bad.append(("words 0-2 not copied", words, ro["w"]))
        if outcome(d, words, PLAIN) in ("STOCK", "FLAGGED_STOCK"):
            stock += 1
            if not (a["AC3"] and a["AC4"]):
                bad.append(("stock boot without AC3/AC4", words))
    fir = ctx["fir"]
    for board in (ON, 0x234, 0x80000234, 0x233, 0x238, 0x80000235):
        _, stop, r0, _, _ = blc.load(d, "30D00106.FIR", {"30D00106.FIR": fir}, check_only=1, board=board)
        accepted = (stop, r0) == ("RET", 0)
        if accepted != (board in (ON, 0x234, 0x80000234)):
            bad.append(("AC7 set differs from FIR acceptance", hex(board), stop, hex(r0)))
    return not bad, ("AC5/AC6 pass for all %d pre-states (they confirm the rewrite, not the body); "
                     "AC8 and words 0-2 are copied; AC3/AC4 hold in all %d pre-states that boot stock; "
                     "AC7 set == boards on which Canon's 1.0.6 FIR is accepted; CRC-32(8,176 x FF) = "
                     "%08X" % (len(states), stock, AC6_CRC) if not bad else "%r" % (bad[0],))


def power_on(d, words, card, files):
    """Canon's stage 1 and stage 2 end to end (modes 1 and 6 real), flash monitored."""
    fl = Flash(flash_image(words))
    u = machine(d, fl, stage2=False)
    u.mem_write(blc.MAIN_FW, b"\xff" * 0x1000)
    for o in range(0, blc.S2_ROM, 4):                   # Unicorn has no TCM: drop the c9 writes
        if (blc.u32(d, o) & 0x0FFF0F10) == 0x0E090F10:
            u.mem_write(blc.BASE + o, struct.pack("<I", NOP))
    log, cflog, modes, screens, reads = [], [], [], [], []
    stubs = dict(text(log))
    stubs.update({blc.S1_IO_INIT: None, blc.S1_PUTS: None, blc.FAT_INIT: 0, blc.CF_POWER: 0})

    def cf_read(uc):
        lba, n, buf = (uc.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
        reads.append(lba)
        uc.mem_write(buf, b"".join(card(lba + i) for i in range(n)))
        return 0

    def cf_write(uc):
        cflog.append("CF_WRITE")
        return 0

    def screen(uc):
        screens.append(uc.reg_read(UC_ARM_REG_R0))
        return 0

    def file_read(full):
        def fn(uc):
            name = blc.cstr(uc, uc.reg_read(UC_ARM_REG_R0))
            data = files.get(name)
            if data is None:
                return 1
            reads.append(name)
            uc.mem_write(uc.reg_read(UC_ARM_REG_R1), data if full else data[:0x200])
            blc.put32(uc, uc.reg_read(UC_ARM_REG_R2), len(data))
            return 0
        return fn
    stubs.update({blc.CF_INIT: 0, blc.CF_READ: cf_read, blc.CF_WRITE: cf_write, blc.CF_CLOSE: 0,
                  blc.READ_FULL: file_read(True), blc.READ_HDR: file_read(False), blc.SCREEN: screen})
    stops = {blc.MAIN_FW: "MAIN", blc.RAM_EXEC: lambda uc: "JUMP" if 6 in modes else "RAM",
             blc.S1_MENU: "MENU1", blc.S2_MENU: "MENU", 0xFFFF15C8: "FACTORY"}
    observe = {blc.S2_RAM: lambda uc: modes.append(uc.reg_read(UC_ARM_REG_R0))}
    u.reg_write(UC_ARM_REG_CPSR, 0xD3)
    stop = emulate(u, blc.BASE, stubs, stops, observe, count=40_000_000)
    return {"stop": stop, "modes": modes, "screens": screens, "card_reads": [x for x in reads if
            isinstance(x, int)], "files": [x for x in reads if isinstance(x, str)],
            "flash_writes": fl.writes, "flash_ops": fl.ops, "cf_writes": cflog}


def df5_zero_write(d, ctx):
    import autoload_card
    img = autoload_card.build_image(b"\0" * 64, size_mb=64)
    marked = lambda lba: img[lba * 512:(lba + 1) * 512]  # noqa: E731
    plain_img = bytearray(img)
    part = blc.u32(img, 0x1BE + 8) * 512
    plain_img[part + 0x2B:part + 0x48] = bytes(0x1D)
    plain = lambda lba: bytes(plain_img[lba * 512:(lba + 1) * 512])  # noqa: E731
    clear, armed = (0, 0, ON, ON), (0, ON, ON, ON)
    runs = {
        "flag set, marked card, no AUTOEXEC.BIN": (power_on(d, armed, marked, {}), "MENU", [1, 6]),
        "flag clear, marked card": (power_on(d, clear, marked, {}), "MAIN", []),
        "flag set, unmarked card": (power_on(d, armed, plain, {}), "MAIN", [1]),
        "flag set, marked card, AUTOEXEC.BIN present": (
            power_on(d, armed, marked, {"AUTOEXEC.BIN": b"\xfe\xff\xff\xea" * 16}), "JUMP", [1, 6]),
    }
    bad = []
    for name, (r, stop, modes) in runs.items():
        if r["stop"] != stop or r["modes"] != modes or r["flash_writes"] or r["cf_writes"] or r["screens"]:
            bad.append((name, r["stop"], r["modes"], r["flash_writes"], r["cf_writes"], r["screens"]))
    if runs["flag clear, marked card"][0]["card_reads"]:
        bad.append(("flag clear but the card was read", runs["flag clear, marked card"][0]["card_reads"][:4]))
    # one-sided: two different hidden states give the same observable (stock boot)
    if runs["flag clear, marked card"][0]["stop"] != runs["flag set, unmarked card"][0]["stop"]:
        bad.append("ambiguity not reproduced")
    return not bad, ("flag set + marked card without AUTOEXEC.BIN: modes 1, 6 -> UART menu, no "
                     "screen; flag clear: stock boot, card never read; flag set + unmarked card: "
                     "stock boot (same observable as flag clear); with AUTOEXEC.BIN the image is "
                     "entered; 0 flash bus writes, 0 card writes in all four runs"
                     if not bad else "%r" % (bad[0],))


def df6_no_free_fir(d, ctx):
    bad = []
    calls = {blc.o2a(o) for o in range(0, len(d) - 3, 4)
             if blc.u32(d, o) == blc.enc_bl(blc.o2a(o), blc.LOADFILE)}
    if calls != set(LOADER_CALLS):
        bad.append(("loader callers", sorted(hex(a) for a in calls)))
    # mode 5: straight-line from its entry to the rewrite; both FIR loads come after it
    for a in range(0x1000E0, MODE5_WRITE, 4):              # after the dispatcher's cmp/bne
        w = blc.word(d, a)
        if (w & 0x0E000000) == 0x0A000000 and not (w >> 24 == 0xEB and blc.branch_target(w, a) == blc.FLAG_READ):
            bad.append(("branch before the rewrite", hex(a)))
    if blc.word(d, MODE5_WRITE) != blc.enc_bl(MODE5_WRITE, blc.FLAG_WRITE):
        bad.append("mode 5 does not call FLAG_WRITE unconditionally")
    # mode 6: the only loader call passes the AUTOEXEC.BIN name
    w = blc.word(d, 0x100294)
    name_at = 0x100294 + 8 + blc.ror(w & 0xFF, 2 * ((w >> 8) & 0xF)) if (w & 0xFFFFF000) == 0xE28F1000 else None
    if name_at != blc.AUTOEXEC_NAME or bytes(d[blc.a2o(name_at):blc.a2o(name_at) + 13]) != b"AUTOEXEC.BIN\0":
        bad.append(("mode 6 name", name_at and hex(name_at)))
    k = blc.constants(d)
    _, s2, _, _ = blc.automatic_paths(d, k)
    reached = set().union(*(w.reached for w in s2.values()))
    if 0x10105C in reached:
        bad.append("the fourth loader call is reachable from stage 1's modes")
    return not bad, ("loader called at %s; mode 5 reaches both FIR loads only after its unconditional "
                     "rewrite at 0x%X; mode 6 loads only \"AUTOEXEC.BIN\"; 0x10105C is outside "
                     "modes %s" % (", ".join("0x%X (%s)" % (a, LOADER_CALLS[a]) for a in sorted(LOADER_CALLS)),
                                   MODE5_WRITE, sorted(s2)) if not bad else "%r" % (bad[0],))


CHECKS = (("DF1 launch rewrite", df1_rewrite), ("DF2 write checking", df2_checking),
          ("DF3 torn sector 0", df3_tears), ("DF4 D-FLAGS criteria", df4_criteria),
          ("DF5 zero-write check", df5_zero_write), ("DF6 no write-free FIR", df6_no_free_fir))


def run_all(d, ctx):
    out = {}
    for name, fn in CHECKS:
        try:
            out[name] = fn(d, ctx)
        except Exception as e:                    # a control may crash the emulation: a failure
            out[name] = (False, "error %s: %s" % (type(e).__name__, e))
    return out


# ---------------------------------------------------------------------------------------
# Negative controls: each mutates Canon's image so that the behaviour a check relies on is gone.
def c_no_erase(d):
    blc.patch(d, FW_ERASE_CALL, NOP)                       # FLAG_WRITE skips the sector erase


def c_verify_16(d):
    blc.patch(d, FW_VERIFY_LEN, 0xE1A02088)                # mov r2, r8, lsl #1: verify 16 bytes


def c_no_ram_exec(d):
    blc.patch(d, S1_RAM_RETEST, 0xEA000000 | (blc.word(d, S1_RAM_RETEST) & 0x00FFFFFF))


def c_no_plus_c(d):
    blc.patch(d, MODE5_PLUS_C, NOP)                        # update mode keeps word +0xC


def c_markers(d):
    blc.m_markers(d)                                       # EOS_DEVELOP compared at 0x2C


def c_autoexec_fir(d):
    o = blc.a2o(blc.AUTOEXEC_NAME) + 9
    d[o:o + 3] = b"FIR"                                    # mode 6 would load AUTOEXEC.FIR


# Each control must trip exactly its declared set. DF1-DF4 rest on the same erase: without it the
# launch erases nothing (DF1), a programmed 0 over 0 cannot miss (DF2), there is no erase phase to
# tear (DF3), and AC6 then depends on the body (DF4). The other controls are narrower.
CONTROLS = (("no-erase", c_no_erase, {"DF1 launch rewrite", "DF2 write checking", "DF3 torn sector 0",
                                      "DF4 D-FLAGS criteria"}),
            ("verify-16-bytes", c_verify_16, {"DF2 write checking"}),
            ("no-ram-exec", c_no_ram_exec, {"DF3 torn sector 0", "DF4 D-FLAGS criteria"}),
            ("no-plus-c", c_no_plus_c, {"DF4 D-FLAGS criteria"}),
            ("marker-offset", c_markers, {"DF5 zero-write check"}),
            ("autoexec-fir", c_autoexec_fir, {"DF5 zero-write check", "DF6 no write-free FIR"}))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image", nargs="?", default=blc.DEFAULTS["image"])
    ap.add_argument("--fir", default=blc.DEFAULTS["fir"])
    ap.add_argument("--no-controls", action="store_true")
    args = ap.parse_args()
    for p in (args.image, args.fir):
        if not os.path.exists(p):
            print("FAIL: input %s not found (Canon data stays outside git)" % p)
            return 2
    d = bytearray(open(args.image, "rb").read())
    if hashlib.sha256(d).hexdigest() != blc.IMAGE_SHA256:
        print("FAIL: image is not the 30D bootloader window (sha256 %s)" % hashlib.sha256(d).hexdigest())
        return 2
    ctx = {"fir": open(args.fir, "rb").read()}
    print("inputs: image %s… fir %s…" % tuple(hashlib.sha256(x).hexdigest()[:12] for x in (d, ctx["fir"])))
    failures = []
    for name, (ok, detail) in run_all(d, ctx).items():
        print("%s %-22s %s" % ("PASS" if ok else "FAIL", name, detail))
        if not ok:
            failures.append(name)
    print("positive: %s" % ("PASS" if not failures else "FAIL"))
    if not args.no_controls:
        for cname, mut, expect in CONTROLS:
            buf = bytearray(d)
            mut(buf)
            tripped = {n for n, (ok, _) in run_all(buf, ctx).items() if not ok}
            if tripped == expect:
                print("control %-16s rejected (trips %s)" % (cname, ", ".join(sorted(tripped))))
            else:
                print("control %-16s NOT as declared (trips %s, expected %s)" % (
                    cname, sorted(tripped), sorted(expect)))
                failures.append("control:" + cname)
    print("RESULT: %s" % ("PASS" if not failures else "FAIL"))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
