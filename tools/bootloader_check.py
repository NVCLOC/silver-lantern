#!/usr/bin/env python3
"""Offline checks of the EOS 30D bootloader (fw 1.0.6 body, window 0xF87F0000) (BL1-BL12).

Re-derives the [RE] facts in docs/BOOTLOADER_ASSESSMENT_30D.md from the 64 KiB image
decoded by the bootloader video capture (SHA-256 8b0ec62d...1080e, CRC-32 F2139226).
Canon's own code is executed under Unicorn (ARM946) for the power-on decision, the
card-marker check, the file loader, update mode and the AUTOEXEC.BIN handoff; the rest is
static. Card sectors (BL4) and whole files (BL5, BL6, BL11) are supplied by stubs: Canon's
FAT reader drives the CF controller's DMA, which is not modelled.
Every check has a negative control that must trip exactly that check.

Inputs stay outside git (Canon code, per-body data). Nothing here touches a camera.

Usage:
    python3 -I tools/bootloader_check.py [IMAGE] [--fir 30d00106.fir] [--dec 30d106.dec]
        [--main item1_MAIN_FIRMWARE.bin] [--extra-fir SL.FIR ...]
"""
import argparse
import hashlib
import os
import struct
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

from unicorn import (Uc, UcError, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_INTR,  # noqa: E402
                     UC_HOOK_MEM_READ)
from unicorn.arm_const import (UC_ARM_REG_CPSR, UC_ARM_REG_LR, UC_ARM_REG_PC,  # noqa: E402
                               UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
                               UC_ARM_REG_R10, UC_ARM_REG_SP, UC_CPU_ARM_946)

ART = os.path.join(ROOT, "artifacts")
DEFAULTS = {
    "image": os.path.join(ART, "bootloader_30d_106", "30D_F87F0000_64K.bin"),
    "fir": os.path.join(ART, "recovered_scratchpad", "fw_dl", "fir", "30d00106.fir"),
    "dec": os.path.join(ART, "recovery", "30d106.dec"),
    "main": os.path.join(ART, "recovered_scratchpad", "fw_dl", "30d106", "item1_MAIN_FIRMWARE.bin"),
}
IMAGE_SHA256 = "8b0ec62dd00315d2e4050389e5e2700b884872fd77d9513c125f6e4c62b1080e"

BASE = 0xFFFF0000                     # link/run address of stage 1 (reset vector mirror)
S2_ROM, S2_RAM, S2_END, S2_BSS = 0x26F0, 0x00100000, 0x0010C3D4, 0x00141BB0
FLAG_UPD, FLAG_BOOT, FLAG_RAM = 0xF8000000, 0xF8000004, 0xF8000008
BOARD_ID = 0xF8002014                 # read by the FIR ModelID check
ON = 0xFFFFFFFF

# Stage 1 (runs from ROM at 0xFFFF0000).
S1_IO_INIT = 0xFFFF0B4C               # pin mux/CF power + delay loops; no decision input
S1_PUTS = 0xFFFF1E8C                  # UART string out
S1_RUN_S2 = 0xFFFF0F9C                # copy stage 2 to 0x100000, call it with r0 = mode
S1_MENU = 0xFFFF02F0                  # UART command menu loop
S1_FACTORY = 0xFFFF02AC               # GPIO 0xC0220080 bit 0 = 1: factory program 0xFFFF15C8
MAIN_FW, RAM_EXEC = 0xFF810000, 0x00800000

# Stage 2 (copied to and run from RAM 0x100000).
S2_PUTS, S2_PRINTF = 0x107670, 0x107700
CF_INIT, CF_READ, CF_CLOSE, CF_WRITE = 0x107B78, 0x107C74, 0x107C40, 0x107C8C
CF_WRITE_LOW = (0x10848C, 0x10858C)   # the two targets of CF_WRITE (PIO / DMA)
FAT_INIT, CF_POWER = 0x107B64, 0x101BE0
BOOTDISK = 0x101CC4                   # (1) = check markers, (0) = write them
LOADFILE = 0x101FD8                   # (check_only, name, &entry)
READ_FULL, READ_HDR = 0x102160, 0x10233C
FIRDIR = 0x102408
SCREEN = 0x104064                     # bind-resource LCD screen 0/1/2
S2_MENU = 0x1004B0                    # FROMUTILITY menu (UART)
JUMP_RET = 0x10BBE4
FIR_NAMES, FIR_FLAGS, FIR_COUNT = 0x10700000, 0x10780000, 0x10BD78
FILE_AT = 0x10800000

R = {0: UC_ARM_REG_R0, 1: UC_ARM_REG_R1, 2: UC_ARM_REG_R2, 3: UC_ARM_REG_R3}
RET_SENTINEL = 0x00F00000
SCRATCH = 0x00F00100


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def ror(v, r):
    return ((v >> r) | (v << (32 - r))) & 0xFFFFFFFF if r else v


def o2a(o):
    return S2_RAM + o - S2_ROM if S2_ROM <= o < S2_ROM + (S2_END - S2_RAM) else BASE + o


def a2o(a):
    if S2_RAM <= a < S2_END:
        return a - S2_RAM + S2_ROM
    if BASE <= a < BASE + 0x10000:
        return a - BASE
    return None


def word(d, a):
    o = a2o(a)
    return None if o is None else u32(d, o)


def branch_target(w, a):
    off = w & 0xFFFFFF
    off = off - 0x1000000 if off & 0x800000 else off
    return (a + 8 + off * 4) & 0xFFFFFFFF


def enc_bl(site, target):
    return 0xEB000000 | (((target - site - 8) >> 2) & 0xFFFFFF)


def patch(d, a, w):
    struct.pack_into("<I", d, a2o(a), w)


# ---------------------------------------------------------------------------------------
# Linear constant tracker: values of registers built by ldr-literal / mov / mvn / add / sub.
def constants(d):
    """{address: {reg: value}} before each instruction, straight-line only."""
    out, regs = {}, {}
    for o in range(0, len(d) - 3, 4):
        a = o2a(o)
        if o == S2_ROM:
            regs = {}
        out[a] = dict(regs)
        w = u32(d, o)
        cond, rd, rn, opc = w >> 28, (w >> 12) & 15, (w >> 16) & 15, (w >> 21) & 15
        val = None
        if ((w >> 25) & 7) == 1 and cond == 14 and opc in (2, 4, 13, 15) and ((w >> 20) & 1) == 0:
            imm = ror(w & 0xFF, 2 * ((w >> 8) & 15))
            if opc == 13:
                val = imm
            elif opc == 15:
                val = ~imm & 0xFFFFFFFF
            else:
                base = a + 8 if rn == 15 else regs.get(rn)
                if base is not None:
                    val = (base + imm if opc == 4 else base - imm) & 0xFFFFFFFF
        elif (w & 0x0F7F0000) == 0x051F0000 and cond == 14:
            imm = w & 0xFFF
            la = a + 8 + (imm if (w >> 23) & 1 else -imm)
            if a2o(la) is not None and a2o(la) <= len(d) - 4:
                val = u32(d, a2o(la))
        if val is not None:
            regs[rd] = val
            continue
        if (w & 0x0F000000) == 0x0B000000:                       # bl clobbers r0-r3, r12, lr
            for r in (0, 1, 2, 3, 12, 14):
                regs.pop(r, None)
        elif (w & 0x0E000000) == 0x0A000000 and cond == 14:      # unconditional b
            regs = {}
        elif (w & 0x0C000000) == 0x00000000 and (w & 0x0FFFFFF0) != 0x012FFF10:
            regs.pop(rd, None)                                   # data processing
        elif (w & 0x0C100000) == 0x04100000:                     # ldr/ldrb
            regs.pop(rd, None)
            if (w >> 21) & 1 or not (w >> 24) & 1:
                regs.pop(rn, None)
        elif (w & 0x0C000000) == 0x04000000:                     # str/strb writeback
            if (w >> 21) & 1 or not (w >> 24) & 1:
                regs.pop(rn, None)
        elif (w & 0x0E000000) == 0x08000000:                     # ldm/stm
            if (w >> 20) & 1:
                for r in range(16):
                    if (w >> r) & 1:
                        regs.pop(r, None)
            if (w >> 21) & 1:
                regs.pop(rn, None)
        elif (w & 0x0E000090) == 0x00000090:                     # ldrh/strh writeback
            if (w >> 20) & 1:
                regs.pop(rd, None)
        elif (w & 0x0F100010) == 0x0E100010:                     # mrc
            regs.pop(rd, None)
    return out


# ---------------------------------------------------------------------------------------
# Unicorn harnesses.
class Stop(Exception):
    pass


def machine(d, stage2=True):
    u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    u.ctl_set_cpu_model(UC_CPU_ARM_946)
    for a, n in ((0, 0x1000000), (0x10000000, 0x1000000), (0x40000000, 0x10000),
                 (0xC0000000, 0x1000000), (0xF8000000, 0x10000), (0xF85F0000, 0x10000),
                 (0xFF810000, 0x1000), (BASE, 0x10000)):
        u.mem_map(a, n)
    u.mem_write(BASE, bytes(d))
    u.mem_write(0xF8000000, b"\xff" * 0x10000)            # flags/adjustment sectors, erased
    u.mem_write(0xF85F0000, b"\xff" * 0x10000)            # bind resource absent: no LCD screens
    if stage2:
        u.mem_write(S2_RAM, bytes(d[S2_ROM:S2_ROM + (S2_END - S2_RAM)]))
    return u


def put32(u, a, v):
    u.mem_write(a, struct.pack("<I", v & 0xFFFFFFFF))


def get32(u, a):
    return u32(u.mem_read(a, 4), 0)


def cstr(u, a, n=64):
    b = bytes(u.mem_read(a, n))
    return b.split(b"\0")[0].decode("latin-1")


def run(u, start, hooks, count=400_000_000):
    """hooks: {addr: fn(u) -> label|None}. None = stub (return to lr); label = stop."""
    state = {"stop": None}

    def on_code(uc, addr, size, _):
        fn = hooks.get(addr)
        if fn is None:
            return
        label = fn(uc)
        if label is not None:
            state["stop"] = label
            uc.emu_stop()
        else:
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    def on_intr(uc, intno, _):
        state["stop"] = "EXC%d@%08X" % (intno, uc.reg_read(UC_ARM_REG_PC))
        uc.emu_stop()

    for a in hooks:
        u.hook_add(UC_HOOK_CODE, on_code, begin=a, end=a)
    u.hook_add(UC_HOOK_INTR, on_intr)
    try:
        u.emu_start(start, 0xFFFFFFFF, count=count)
    except UcError as e:
        return "UCERR %s @%08X" % (e, u.reg_read(UC_ARM_REG_PC))
    return state["stop"] or "COUNT"


def call(d, fn, args, hooks, setup=None):
    u = machine(d)
    if setup:
        setup(u)
    u.reg_write(UC_ARM_REG_CPSR, 0xD3)
    u.reg_write(UC_ARM_REG_SP, 0x40000F00)
    u.reg_write(UC_ARM_REG_LR, RET_SENTINEL)
    for i, v in enumerate(args):
        u.reg_write(R[i], v & 0xFFFFFFFF)
    hooks = dict(hooks)
    hooks[RET_SENTINEL] = lambda uc: "RET"
    stop = run(u, fn, hooks)
    return u, stop


def text_hooks(log):
    def puts(uc):
        log.append(cstr(uc, uc.reg_read(UC_ARM_REG_R0)))
    return {S2_PUTS: puts, S2_PRINTF: puts}


def cf_hooks(disk, log, present=True):
    def init(uc):
        uc.reg_write(UC_ARM_REG_R0, 0 if present else ON)

    def read(uc):
        lba, n, buf = (uc.reg_read(R[i]) for i in range(3))
        uc.mem_write(buf, b"".join(disk(lba + i) for i in range(n)))
        uc.reg_write(UC_ARM_REG_R0, 0)

    def write(uc):
        log.append("CF_WRITE")
        uc.reg_write(UC_ARM_REG_R0, 0)

    def close(uc):
        uc.reg_write(UC_ARM_REG_R0, 0)
    return {CF_INIT: init, CF_READ: read, CF_WRITE: write, CF_CLOSE: close}


def file_hooks(files, log):
    def reader(full):
        def fn(uc):
            name, dst, psize = (uc.reg_read(R[i]) for i in range(3))
            data = files.get(cstr(uc, name))
            if data is None:
                uc.reg_write(UC_ARM_REG_R0, 1)
                return
            log.append(("READ_FULL" if full else "READ_HDR", cstr(uc, name)))
            uc.mem_write(dst, data if full else data[:0x200])
            put32(uc, psize, len(data))
            uc.reg_write(UC_ARM_REG_R0, 0)
        return fn
    return {READ_FULL: reader(True), READ_HDR: reader(False)}


# ---------------------------------------------------------------------------------------
# BL1 identity.
def bl1_identity(d, ctx):
    import bootrom_verify
    sha = hashlib.sha256(d).hexdigest()
    bad = bootrom_verify.mismatch(bytes(d))
    ok = sha == IMAGE_SHA256 and bad is None
    return ok, "sha256 %s…, probe fingerprint %s" % (sha[:16], bad or "match")


# BL2 layout: vectors, stage-2 copy parameters decoded from 0xFFFF0F9C, version banner.
def bl2_layout(d, ctx):
    k = ctx["consts"]
    got = {
        "reset": word(d, BASE + 0x20) if word(d, BASE) == 0xE59FF018 else None,
        "src": k[0xFFFF0FA8].get(0),
        "dst": k[0xFFFF0FAC].get(1),
        "end": k[0xFFFF0FB0].get(2),
        "bss": k[0xFFFF0FC8].get(2),
        "entry": k[0xFFFF0FE0].get(3),
    }
    want = {"reset": 0xFFFF0044, "src": BASE + S2_ROM, "dst": S2_RAM, "end": S2_END,
            "bss": S2_BSS, "entry": S2_RAM}
    banner = bytes(d[0x424:0x444]) == b"<<<<< Boot loader Ver 0.51 >>>>>"
    ok = got == want and banner
    return ok, "reset 0x%08X; stage 2 ROM+0x%X -> 0x%X..0x%X, bss ..0x%X, entry 0x%X; Ver 0.51 banner %s" % (
        got["reset"] or 0, (got["src"] or BASE) - BASE, got["dst"] or 0, got["end"] or 0,
        got["bss"] or 0, got["entry"] or 0, banner)


# BL3 power-on decision: Canon's stage 1 executed for all 64 input combinations.
def decision_model(wdt, pin, upd, boot, ram, disk):
    def upd_or_main():
        return ((5, 0), "MENU") if upd == ON else ((), "MAIN")
    if wdt:
        return (5, 0), "MENU"
    if pin:
        return (), "FACTORY"
    if boot == ON or ram != ON:
        if disk == 0:
            return (1, 6), "MENU"
        if ram != ON:
            return (1,), "RAM"
        m, t = upd_or_main()
        return (1,) + m, t
    return upd_or_main()


def stage1(d, wdt, pin, upd, boot, ram, disk, main_reads=None):
    u = machine(d, stage2=False)
    u.mem_write(MAIN_FW, b"\xff" * 0x1000)               # main-firmware entry page erased
    put32(u, FLAG_UPD, upd)
    put32(u, FLAG_BOOT, boot)
    put32(u, FLAG_RAM, ram)
    put32(u, 0xC0410008, wdt)
    put32(u, 0xC0220080, pin)
    for o in range(0, S2_ROM, 4):                        # Unicorn has no TCM: drop the c9 writes
        if (u32(d, o) & 0x0FFF0F10) == 0x0E090F10:
            put32(u, BASE + o, 0xE1A00000)
    modes = []

    def run_s2(uc):
        m = uc.reg_read(UC_ARM_REG_R0)
        modes.append(m)
        uc.reg_write(UC_ARM_REG_R10, disk if m == 1 else 1)

    def read_main(uc, acc, addr, size, val, _):
        main_reads.append(addr)
    if main_reads is not None:                           # any read of 0xFF800000-0xFFFEFFFF
        u.hook_add(UC_HOOK_MEM_READ, read_main, begin=0xFF800000, end=BASE - 1)
    hooks = {S1_IO_INIT: lambda uc: None, S1_PUTS: lambda uc: None, S1_RUN_S2: run_s2,
             MAIN_FW: lambda uc: "MAIN", RAM_EXEC: lambda uc: "RAM", S1_MENU: lambda uc: "MENU",
             0xFFFF15C8: lambda uc: "FACTORY"}
    u.reg_write(UC_ARM_REG_CPSR, 0xD3)
    stop = run(u, BASE, hooks, count=200_000)
    return tuple(modes), stop


def bl3_decision(d, ctx):
    """Inputs: WDT-reset bit 0xC0410008, factory strap 0xC0220080 bit 0, the three flag words
    and the card check's result. The main image is erased and must never be read."""
    rows, bad, reads = 0, [], []
    for i in range(64):
        wdt, pin = (i >> 5) & 1, (i >> 4) & 1
        upd, boot, ram = (ON if (i >> s) & 1 else 0 for s in (3, 2, 1))
        disk = 0 if i & 1 else 0xFFFFFFFB
        got = stage1(d, wdt, pin, upd, boot, ram, disk, reads)
        want = decision_model(wdt, pin, upd, boot, ram, disk)
        rows += 1
        if got != want:
            bad.append((i, got, want))
    ctx["decision_rows"] = rows
    main = sum(1 for i in range(64) if decision_model((i >> 5) & 1, (i >> 4) & 1,
                                                      *(ON if (i >> s) & 1 else 0 for s in (3, 2, 1)),
                                                      0 if i & 1 else 0xFFFFFFFB)[1] == "MAIN")
    ok = not bad and not reads
    return ok, "%d/%d combinations equal the model (%d jump to an erased 0xFF810000); main image " \
        "reads before the jump: %d%s" % (rows - len(bad), rows, main, len(reads),
                                          "; first mismatch %r" % (bad[0],) if bad else "")


# BL4 card markers: Canon's 0x101CC4(1) against synthetic cards and the project's card.
def sector_disk(sectors):
    return lambda lba: sectors.get(lba, b"\0" * 512)


def mbr(entries):
    s = bytearray(512)
    for slot, ptype, lba in entries:
        e = 0x1BE + 16 * slot
        s[e + 4] = ptype
        struct.pack_into("<I", s, e + 8, lba)
    s[510:512] = b"\x55\xAA"
    return bytes(s)


def vbr(marks):
    s = bytearray(512)
    for off, text in marks:
        s[off:off + len(text)] = text
    s[510:512] = b"\x55\xAA"
    return bytes(s)


FAT16_MARKS = ((0x2B, b"EOS_DEVELOP"), (0x40, b"BOOTDISK"))
FAT32_MARKS = ((0x47, b"EOS_DEVELOP"), (0x5C, b"BOOTDISK"))


def bootdisk(d, disk, present=True):
    log = []
    hooks = dict(text_hooks(log))
    hooks.update(cf_hooks(disk, log, present))
    u, stop = call(d, BOOTDISK, (1,), hooks)
    return stop, u.reg_read(UC_ARM_REG_R0), log


def bl4_markers(d, ctx):
    import autoload_card
    card = autoload_card.build_image(b"\0" * 64, size_mb=64)
    card_disk = lambda lba: card[lba * 512:(lba + 1) * 512]  # noqa: E731
    stripped = bytearray(card)
    part = u32(card, 0x1BE + 8) * 512
    stripped[part + 0x2B:part + 0x48] = bytes(0x1D)
    cases = [
        ("autoload_card FAT16", card_disk, True, 0, "CF LOAD OK."),
        ("same card, markers cleared", lambda lba: bytes(stripped[lba * 512:(lba + 1) * 512]),
         True, 0xFFFFFFFB, "CF is not a startup disk."),
        ("FAT32 (0x0C), 0x47/0x5C", sector_disk({0: mbr([(0, 0x0C, 63)]), 63: vbr(FAT32_MARKS)}),
         True, 0, "CF LOAD OK."),
        ("FAT32 (0x0C), 0x2B/0x40", sector_disk({0: mbr([(0, 0x0C, 63)]), 63: vbr(FAT16_MARKS)}),
         True, 0xFFFFFFFB, "CF is not a startup disk."),
        ("FAT16 (0x06), 0x47/0x5C", sector_disk({0: mbr([(0, 0x06, 63)]), 63: vbr(FAT32_MARKS)}),
         True, 0xFFFFFFFB, "CF is not a startup disk."),
        ("FAT12 (0x01), 0x2B/0x40", sector_disk({0: mbr([(0, 0x01, 63)]), 63: vbr(FAT16_MARKS)}),
         True, 0, "CF LOAD OK."),
        ("slot 1 FAT32 unmarked wins over slot 0", sector_disk({
            0: mbr([(0, 0x06, 63), (1, 0x0B, 4000)]), 63: vbr(FAT16_MARKS)}),
         True, 0xFFFFFFFB, "CF is not a startup disk."),
        ("no card", sector_disk({}), False, 0xFFFFFFFF, "CF LOAD NG. <<< ERRORNO=%x >>>\n"),
    ]
    bad = []
    for name, disk, present, want_r0, want_msg in cases:
        stop, r0, log = bootdisk(d, disk, present)
        if stop != "RET" or r0 != want_r0 or "CF_WRITE" in log or not any(
                m.startswith(want_msg.rstrip("\n")) for m in log if isinstance(m, str)):
            bad.append((name, stop, hex(r0), log))
    return not bad, "%d/%d cards as expected, no CF write%s" % (
        len(cases) - len(bad), len(cases), "; %r" % (bad[0],) if bad else "")


# BL5 file loader: Canon's 0x101FD8 with the card's file read replaced.
def load(d, name, files, check_only=0, board=None, prefill=False):
    log = []
    hooks = dict(text_hooks(log))
    hooks.update(file_hooks(files, log))

    def setup(u):
        u.mem_write(SCRATCH, name.encode() + b"\0")
        if board is not None:
            put32(u, BOARD_ID, board)
        if prefill:
            u.mem_write(0x1000, b"\xA5" * (0x100000 - 0x1000))
    u, stop = call(d, LOADFILE, (check_only, SCRATCH, SCRATCH + 0x40), hooks, setup)
    return u, stop, u.reg_read(UC_ARM_REG_R0), get32(u, SCRATCH + 0x40), log


def bl5_loader(d, ctx):
    fir, dec = ctx["fir"], ctx["dec"]
    bad, notes = [], []
    payload = bytes(range(256)) * 16
    u, stop, r0, entry, _ = load(d, "AUTOEXEC.BIN", {"AUTOEXEC.BIN": payload}, prefill=True)
    zero = not any(u.mem_read(0x1000, 0x100000 - 0x1000))
    if (stop, r0, entry) != ("RET", 0, RAM_EXEC) or not zero or bytes(u.mem_read(FILE_AT, len(payload))) != payload:
        bad.append(("AUTOEXEC.BIN", stop, r0, hex(entry), zero))
    else:
        notes.append("AUTOEXEC.BIN: entry 0x%08X, no ID/checksum, RAM 0x1000-0xFFFFF zeroed" % entry)
    u, stop, r0, entry, _ = load(d, "30D00106.FIR", {"30D00106.FIR": fir})
    plain = bytes(u.mem_read(FILE_AT, len(fir)))
    if (stop, r0, entry) != ("RET", 0, FILE_AT + 0x30) or (dec is not None and plain != dec):
        bad.append(("official FIR", stop, r0, hex(entry), dec is not None and plain == dec))
    else:
        notes.append("1.0.6 FIR: decrypted %s, entry 0x%08X" % (
            "== 30d106.dec" if dec is not None else "(no .dec given)", entry))
    for board, want in ((ON, 0), (0x234, 0), (0x80000234, 0), (0x233, ON), (0x80000235, ON)):
        _, stop, r0, _, _ = load(d, "30D00106.FIR", {"30D00106.FIR": fir}, check_only=1, board=board)
        if (stop, r0) != ("RET", want):
            bad.append(("board id", hex(board), stop, hex(r0)))
    notes.append("ModelID vs [0xF8002014]: erased/0x234/0x80000234 accepted, others refused")
    broken = bytearray(fir)
    broken[-1] ^= 0x01
    _, stop, r0, _, _ = load(d, "30D00106.FIR", {"30D00106.FIR": bytes(broken)})
    if (stop, r0) != ("RET", 0xFFFFFFFE):
        bad.append(("checksum", stop, hex(r0)))
    for path in ctx["extra"]:
        data = open(path, "rb").read()
        _, stop, r0, entry, _ = load(d, "30D00107.FIR", {"30D00107.FIR": data})
        if (stop, r0, entry) != ("RET", 0, FILE_AT + 0x30):
            bad.append((os.path.basename(path), stop, r0, hex(entry)))
        else:
            notes.append("%s accepted (%s…)" % (os.path.basename(path), hashlib.sha256(data).hexdigest()[:12]))
    return not bad, ("; ".join(notes) if not bad else "%r" % (bad[0],))


# BL6 update mode (mode 5): Canon's dispatcher with the directory and file reads replaced.
def synthetic_fir(d, model=0x80000234, body=b"SL-BOOTLOADER-CHECK" * 64, bad_sum=False):
    """A small FIR built with Canon's own cipher routine (it is an involution)."""
    plain = bytearray(0x30) + bytearray(body)
    struct.pack_into("<I", plain, 0, model)
    struct.pack_into("<I", plain, 0x24, 0x30)
    s = (sum(plain) - sum(plain[0x20:0x24])) & 0xFFFFFFFF
    struct.pack_into("<I", plain, 0x20, (~s & 0xFFFFFFFF) ^ (1 if bad_sum else 0))

    def setup(u):
        u.mem_write(FILE_AT, bytes(plain))
    u, stop = call(d, 0x10139C, (FILE_AT + 0x20, len(plain) - 0x20, 0), {}, setup)
    return bytes(u.mem_read(FILE_AT, len(plain)))


def update_mode(d, files, flags=None):
    log, screens = [], []
    hooks = dict(text_hooks(log))
    hooks.update(file_hooks(files, log))

    def firdir(uc):
        found, names = uc.reg_read(UC_ARM_REG_R0), sorted(files)
        for i, n in enumerate(names):
            uc.mem_write(FIR_NAMES + 16 * i, n.encode().ljust(16, b"\0"))
            put32(uc, FIR_FLAGS + 4 * i, 1)
        put32(uc, FIR_COUNT, len(names))
        put32(uc, found, 1 if names else 0)
        uc.reg_write(UC_ARM_REG_R0, 0)

    def screen(uc):
        screens.append(uc.reg_read(UC_ARM_REG_R0))
        uc.reg_write(UC_ARM_REG_R0, 0)

    def zero(uc):
        uc.reg_write(UC_ARM_REG_R0, 0)

    def flag_write(uc):
        writes.append((uc.reg_read(UC_ARM_REG_R0), bytes(uc.mem_read(uc.reg_read(UC_ARM_REG_R1), 16))))
        uc.reg_write(UC_ARM_REG_R0, 0)
    writes = []
    hooks.update({FAT_INIT: zero, CF_POWER: zero, FIRDIR: firdir, SCREEN: screen,
                  FLAG_WRITE: flag_write, S2_MENU: lambda uc: "MENU", FILE_AT + 0x30: lambda uc: "JUMP"})
    hooks.update({a: (lambda uc: "FLASH") for a in FLASH_PRIMS})  # any other flash command stops

    def setup(u):
        u.mem_write(0x1000, b"\xA5" * (0x100000 - 0x1000))
        u.mem_write(FLAG_UPD, FLAGS_BEFORE if flags is None else flags)
    u, stop = call(d, S2_RAM, (5,), hooks, setup)
    names = [m for m in log if isinstance(m, tuple)]
    state = {"r0": u.reg_read(UC_ARM_REG_R0), "lr": u.reg_read(UC_ARM_REG_LR),
             "cpsr": u.reg_read(UC_ARM_REG_CPSR), "sp": u.reg_read(UC_ARM_REG_SP),
             "vectors": bytes(u.mem_read(0, 0x40)) == bytes(d[:0x40]),
             "ram_zero": not any(u.mem_read(0x1000, 0x100000 - 0x1000)), "writes": writes}
    return stop, screens, [m for m in log if isinstance(m, str)], names, state


# update marker armed, bootflag off, RAM-exec off, word +0xC holding data
FLAGS_BEFORE = struct.pack("<4I", ON, 0, ON, 0x5A5A5A5A)
FLAGS_AFTER = struct.pack("<4I", ON, 0, ON, ON)


def bl6_update_mode(d, ctx):
    good = synthetic_fir(d)
    wrong_id = synthetic_fir(d, model=0x80000235)
    bad_sum = synthetic_fir(d, bad_sum=True)
    bad = []
    stop, screens, msgs, reads, st = update_mode(d, {"30D00106.FIR": good})
    handoff = (st["r0"] == 0 and st["lr"] == JUMP_RET and st["cpsr"] & 0xDF == 0xD3
               and st["vectors"] and st["ram_zero"] and 0x40000000 <= st["sp"] < 0x40001000)
    if stop != "JUMP" or screens != [0] or not handoff or st["writes"] != [(0, FLAGS_AFTER)]:
        bad.append(("one FIR", stop, screens, st))
    _, _, _, _, st = update_mode(d, {})
    if st["writes"] != [(0, FLAGS_AFTER)]:
        bad.append(("flag rewrite without FIR", st["writes"]))
    _, _, _, _, st = update_mode(d, {}, flags=FLAGS_AFTER)          # nothing to change: still rewritten
    if st["writes"] != [(0, FLAGS_AFTER)]:
        bad.append(("flag rewrite when unchanged", st["writes"]))
    stop, screens, msgs, reads, _ = update_mode(d, {"30D00106.FIR": good, "ZZZZZZZZ.FIR": wrong_id})
    order = [n for k, n in reads]
    if stop != "JUMP" or order != ["ZZZZZZZZ.FIR", "30D00106.FIR", "30D00106.FIR"] or \
            msgs.count("ID is different\n") != 1:
        bad.append(("two FIRs", stop, order, msgs))
    stop, screens, msgs, _, _ = update_mode(d, {})
    if stop != "RET" or screens != [0, 1] or "File(*.fir) not found\n" not in msgs:
        bad.append(("no FIR", stop, screens, msgs))
    stop, screens, msgs, _, _ = update_mode(d, {"ZZZZZZZZ.FIR": wrong_id})
    if stop != "RET" or screens != [0, 1] or "Error File(*.fir)\n" not in msgs:
        bad.append(("wrong ModelID", stop, screens, msgs))
    stop, screens, msgs, _, _ = update_mode(d, {"30D00106.FIR": bad_sum})
    if stop != "RET" or screens != [0, 2] or "Error File(*.fir)\n" not in msgs:
        bad.append(("bad checksum", stop, screens, msgs))
    return not bad, ("entry first rewrites flags 0xF8000000-0F (+0xC forced to FFFFFFFF, rest kept) "
                     "with or without a FIR and even when nothing changes; one FIR -> entry 0x%08X (r0=0, lr=0x%X, SVC, IRQ/FIQ off, "
                     "vectors at 0, RAM zeroed, sp in DTCM); highest name tried first; none -> screen 1; "
                     "wrong ID -> screen 1; bad sum -> screen 2" % (FILE_AT + 0x30, JUMP_RET)
                     if not bad else "%r" % (bad[0],))


# ---------------------------------------------------------------------------------------
# Static control flow.
def is_store(w):
    if (w & 0x0C100000) == 0x04000000:            # str/strb
        return True
    return (w & 0x0E1000F0) == 0x000000B0 and (w >> 28) != 15   # strh


def sinks(d, k):
    """Instructions that store a flash command or store into flash, plus the CF writer."""
    out = set(CF_WRITE_LOW) | {CF_WRITE}
    for o in range(0, len(d) - 3, 4):
        a, w = o2a(o), u32(d, o)
        if not is_store(w):
            continue
        regs = k[a]
        base, val = regs.get((w >> 16) & 15), regs.get((w >> 12) & 15)
        if (base is not None and 0xF8000000 <= base < 0xF8800000) or \
                ((w & 0x0E1000F0) == 0x000000B0 and val == 0xA0):
            out.add(a)
    return out


GETS = (0x107558, 0x1075F4)          # line readers: getc until CR/LF, unless called with r1 < 2


def input_functions(d, k):
    """Functions that spin on the UART RX-ready bit (0xC0800014 bit 0) until a byte arrives."""
    polls = set()
    for o in range(0, len(d) - 12, 4):
        a, w = o2a(o), u32(d, o)
        if (w & 0x0FF00FFF) == 0x05900014 and k[a].get((w >> 16) & 15) == 0xC0800000:
            t = u32(d, o + 4)
            if (t & 0x0FF0FFFF) != 0x03100001 and (t & 0x0FF00FFF) != 0x02000001:
                continue                                 # TX-ready (bit 1) polls need no input
            for j in range(1, 4):
                b = u32(d, o + 4 * j)
                if (b & 0x0F000000) == 0x0A000000 and branch_target(b, a + 4 * j) <= a:
                    polls.add(a)
    starts = sorted({branch_target(u32(d, o), o2a(o)) for o in range(0, len(d) - 3, 4)
                     if (u32(d, o) & 0x0F000000) == 0x0B000000})
    funcs = {max(s for s in starts if s <= p and (s >= S2_RAM) == (p >= S2_RAM)) for p in polls}
    calls = [(o2a(o), branch_target(u32(d, o), o2a(o))) for o in range(0, len(d) - 3, 4)
             if (u32(d, o) & 0x0F000000) == 0x0B000000]
    gets = {g for g in GETS if any(g <= a < g + 0x9C and t in funcs for a, t in calls)}
    return funcs, gets


INDIRECT_OK = {0xFFFF0220: "main firmware 0xFF810000", 0xFFFF0238: "RAM execution 0x800000",
               0xFFFF0FE0: "stage 2 at 0x100000 (walked per mode)", 0x10BBFC: "loaded image entry"}


def written_regs(w):
    """Registers an instruction may overwrite (conservative; pc and flags handled by the walker)."""
    if (w & 0x0E000000) == 0x0A000000:                       # b/bl (bl clobbering is the caller's)
        return set()
    if (w & 0x0F0000F0) == 0x00000090:                       # mul/mla/umull/...
        return {(w >> 16) & 15, (w >> 12) & 15}
    if (w & 0x0E000090) == 0x00000090 and (w & 0x60):        # ldrh/strh/ldrsb/ldrsh
        out = {(w >> 12) & 15} if (w >> 20) & 1 else set()
        return out | ({(w >> 16) & 15} if (w >> 21) & 1 or not (w >> 24) & 1 else set())
    if (w & 0x0C000000) == 0x00000000:
        if (w & 0x0D900000) == 0x01000000:                   # msr/mrs/bx space
            return {(w >> 12) & 15} if (w & 0x0FBF0FFF) == 0x010F0000 else set()
        if (w >> 21) & 15 in (8, 9, 10, 11):                 # tst/teq/cmp/cmn
            return set()
        return {(w >> 12) & 15}
    if (w & 0x0C000000) == 0x04000000:                       # ldr/str
        out = {(w >> 12) & 15} if (w >> 20) & 1 else set()
        return out | ({(w >> 16) & 15} if (w >> 21) & 1 or not (w >> 24) & 1 else set())
    if (w & 0x0E000000) == 0x08000000:                       # ldm/stm
        out = {r for r in range(16) if (w >> r) & 1} if (w >> 20) & 1 else set()
        return out | ({(w >> 16) & 15} if (w >> 21) & 1 else set())
    if (w & 0x0F100010) == 0x0E100010:                       # mrc
        return {(w >> 12) & 15}
    return set()


ALL_REGS = frozenset(range(16))
MOV_LR_PC = 0xE1A0E00F


def is_ret(w):
    return (w & 0x0FFFFFFF) in (0x01A0F00E, 0x01B0F00E, 0x012FFF1E) or \
        (w & 0x0FFFF000) == 0x049DF000 or (w & 0x0E108000) == 0x08108000   # ldr pc,[sp],#n / ldm {..pc}


def writes_pc(w):
    misc = (w & 0x0D900000) == 0x01000000                                   # msr/mrs/bx space
    return (w & 0x0FFFFFF0) == 0x012FFF10 or (not misc and (w & 0x0C00F000) == 0x0000F000) or \
        (w & 0x0C10F000) == 0x0410F000


def is_trap(w):
    return (w & 0x0E000010) == 0x06000010 and (w >> 28) != 15             # undefined (abort stub)


def branch_cond(d, a, w):
    """Condition of the instruction at a; `bne x; beq y` makes the second branch unconditional."""
    p = word(d, a - 4)
    if (w & 0x0F000000) == 0x0A000000 and w >> 28 < 14 and p is not None and \
            (p & 0x0F000000) == 0x0A000000 and p >> 28 == (w >> 28) ^ 1:
        return 14
    return w >> 28


def local_body(d, t):
    """Instructions of the function at t (following b, not bl), its bl targets, and whether it
    makes an indirect call or jump."""
    seen, callees, opaque, work = set(), set(), False, [t]
    while work:
        a = work.pop()
        while a not in seen and a2o(a) is not None:
            seen.add(a)
            w = word(d, a)
            cond = branch_cond(d, a, w)
            if (w & 0x0E000000) == 0x0A000000 and cond != 15:
                tt = branch_target(w, a)
                if w & 0x01000000:
                    callees.add(tt)
                elif cond == 14:
                    a = tt
                    continue
                else:
                    work.append(tt)
            elif is_ret(w) or is_trap(w):
                if cond == 14:
                    break
            elif writes_pc(w) and not dead_jump(d, a):
                opaque = True
                if cond == 14 and word(d, a - 4) != MOV_LR_PC:
                    break
            a += 4
    return seen, callees, opaque


def dead_jump(d, a):
    """`ldr rX, =0; cmp rX, #0; movne pc, rX` (C library trap hook, unset): never taken."""
    w, rx = word(d, a), word(d, a) & 15
    lit = word(d, a - 8)
    return ((w & 0xFFFFFFF0) == 0x11A0F000 and word(d, a - 4) == 0xE3500000 | rx << 16 and
            lit is not None and (lit & 0xFFFFF000) == 0xE59F0000 | rx << 12 and
            word(d, a - 8 + 8 + (lit & 0xFFF)) == 0)


def clobbers(d, t, cache, stack=frozenset()):
    """Registers a call to t may change: r0-r3/r12/lr plus anything written and not pushed."""
    if t in cache:
        return cache[t]
    if t in stack or a2o(t) is None:
        return ALL_REGS
    body, callees, opaque = local_body(d, t)
    if opaque:
        cache[t] = ALL_REGS
        return ALL_REGS
    out = set()
    for a in body:
        w = word(d, a)
        if (w & 0x0FFF0000) == 0x08BD0000 or (w & 0x0FFF0FFF) == 0x049D0004:
            continue                                                         # pop restores
        out |= written_regs(w)
    for c in callees:
        out |= clobbers(d, c, cache, stack | {t})
    w0 = word(d, t)
    saved = {r for r in range(13) if (w0 >> r) & 1} if (w0 & 0xFFFF0000) == 0xE92D0000 else \
        {(w0 >> 12) & 15} if (w0 & 0xFFFF0FFF) == 0xE52D0004 else set()
    cache[t] = frozenset((out - saved) | {0, 1, 2, 3, 12, 14})
    return cache[t]


S2_TEXT_END = 0x10BC08                # stage-2 code ends here; strings, cipher tables and flags follow


def is_text(v):
    return not v & 3 and (BASE <= v < BASE + S2_ROM or S2_RAM <= v < S2_TEXT_END)


def address_taken(d, k):
    """Code addresses loaded from a literal pool and then stored to memory: the possible targets
    of an indirect call (`mov lr, pc; ldr pc, [rX, #n]` loads them back from a struct). In this
    image that is exactly sprintf's three output callbacks. adr-built and immediate values are
    strings and sizes; code addresses only passed in r0-r3 are IRQ handlers (vector-dispatched,
    and IRQs stay masked on the automatic paths) or table bases."""
    pool = set()
    for o in range(0, len(d) - 3, 4):
        a, w = o2a(o), u32(d, o)
        if (w & 0x0F7F0000) == 0x051F0000:                                   # ldr rd, [pc, #+-imm]
            v = word(d, a + 8 + ((w & 0xFFF) if (w >> 23) & 1 else -(w & 0xFFF)))
            if v is not None and is_text(v) and not all(0x20 <= c < 0x7F for c in d[a2o(v):a2o(v) + 4]):
                pool.add(v)
    out = set()
    for o in range(0, len(d) - 3, 4):
        a, w = o2a(o), u32(d, o)
        if (w & 0x0C100000) == 0x04000000 and k[a].get((w >> 12) & 15) in pool:  # str/strb
            out.add(k[a][(w >> 12) & 15])
    return out


SPRINTF_CALLBACKS = {0x10AC74, 0x10AC88, 0x10AC90}   # store byte to buffer; two `return 0` stubs


class Walk:
    """Every path from the start addresses, resolving conditions on small constants in registers.

    Constants come only from `mov rd, #imm` / literal loads below 0x100 and register copies on
    the same path, so loops converge. A constant r0-r3 at a bl is carried into the callee, and
    the caller keeps what the callee cannot clobber (pushed or never written). An indirect call
    (`mov lr, pc` then a pc load) may reach any address-taken function. This resolves the
    stage-2 mode dispatch (r0 -> r6) and check-vs-write arguments (r0 -> r5)."""

    def __init__(self, d, k, starts, barriers, block_calls, args=None, atk=None):
        snk = sinks(d, k)
        self.reached, self.hits, self.indirect, self.cp, self.stops = set(), set(), set(), set(), set()
        self.icalls, self.traps, self.entries = set(), set(), set()
        atk = address_taken(d, k) if atk is None else atk
        cache, seen, self.calls = {}, set(), {}          # calls: address -> call chain first seen
        work = [(s, frozenset((args or {}).items()), None, ()) for s in starts]
        while work:
            a, regs, flag, chain = work.pop()
            while True:
                key = (a, regs, flag)
                if key in seen or a2o(a) is None:
                    break
                if a in barriers:
                    self.stops.add((a, dict(regs).get(0), dict(regs).get(1)))
                    break
                seen.add(key)
                self.reached.add(a)
                self.calls.setdefault(a, chain)
                known = dict(regs)
                w = word(d, a)
                cond = branch_cond(d, a, w)
                if flag is not None and cond in (0, 1) and flag != (cond == 0):
                    a += 4                                                     # not executed
                    continue
                if a in snk:
                    self.hits.add(a)
                if (w & 0x0F100010) == 0x0E000010 and ((w >> 8) & 15) == 15:      # mcr p15
                    self.cp.add((a, (w >> 16) & 15, w & 15, (w >> 5) & 7))
                if (w & 0x0FB0F000) == 0x0320F000 or (w & 0x0FB0FFF0) == 0x0120F000:  # msr
                    self.cp.add((a, "msr", 0, 0))
                    flag = None
                if (w & 0x0E000000) == 0x0A000000 and cond != 15:
                    t = branch_target(w, a)
                    if w & 0x01000000:                                         # bl
                        if t in block_calls:
                            break
                        args = frozenset((r, v) for r, v in known.items() if r < 4)
                        self.entries.add((t, args))
                        work.append((t, args, None, chain + (a,)))
                        cl = clobbers(d, t, cache)
                        regs = frozenset((r, v) for r, v in known.items() if r not in cl)
                        flag = None
                        a += 4
                        continue
                    if flag is not None and cond in (0, 1):
                        a = t if flag == (cond == 0) else a + 4
                        continue
                    if cond == 14:
                        a = t
                        continue
                    work.append((t, regs, flag, chain))
                    a += 4
                    continue
                if is_ret(w) or is_trap(w):
                    if is_trap(w):
                        self.traps.add(a)
                    if cond == 14:
                        break
                    a += 4
                    continue
                if writes_pc(w):
                    if word(d, a - 4) == MOV_LR_PC:                            # indirect call
                        self.icalls.add(a)
                        work.extend((t, frozenset(), None, chain + (a,)) for t in atk)
                        regs, flag = frozenset(), None
                        a += 4
                        continue
                    self.indirect.add(a)
                    if cond == 14:
                        break
                # flags: cmp rn, #imm against a known constant (AL, or NE chained), else unknown
                misc = (w & 0x0D900000) == 0x01000000
                if (w & 0x0FF0F000) == 0x03500000 and cond in (14, 1):
                    rn, imm = (w >> 16) & 15, ror(w & 0xFF, 2 * ((w >> 8) & 15))
                    flag = known[rn] == imm if rn in known else None
                elif (w & 0x0C000000) == 0 and not misc and (w >> 20) & 1:
                    flag = None                                                # any other S/test
                # registers
                new = None
                imm8 = ror(w & 0xFF, 2 * ((w >> 8) & 15))
                if cond == 14 and (w & 0x0FEF0000) == 0x03A00000 and imm8 < 0x100:
                    new = imm8                                                 # mov rd, #small
                elif cond == 14 and (w & 0x0FEF0FF0) == 0x01A00000:
                    new = known.get(w & 15)                                    # mov rd, rm
                elif cond == 14 and (w & 0x0F7F0000) == 0x051F0000:            # ldr rd, =literal
                    lit = word(d, a + 8 + ((w & 0xFFF) if (w >> 23) & 1 else -(w & 0xFFF)))
                    new = lit if lit is not None and lit < 0x100 else None
                for r in written_regs(w):
                    known.pop(r, None)
                if new is not None:
                    known[(w >> 12) & 15] = new
                regs = frozenset(known.items())
                a += 4


FLAG_WRITE = 0x103A50                 # (0, buf): erase 0xF8000000, program 8 halfwords; (1, buf): 0xF8002000, 64
FLAG_READ = 0x103B40                  # same areas, flash -> buf
FLASH_PRIMS = (0x1016D0, 0x101740, 0x1017BC, 0x1017CC, 0x1017F4)  # chip erase, sector erase, program, bypass on/off
FOPEN = 0x108620                      # (name, mode): mode 2 creates/writes; the mode is kept in the handle
HANDLE_ALLOC = 0x1092B0               # (mode, ...): stores mode at handle+4, counts mode-2 handles
FCLOSE_FLUSH = 0x108778               # fclose's directory/FAT write-back, entered only for a mode-2 handle


def automatic_paths(d, k):
    """Stage 1 from reset up to its menus, then stage 2 for every mode stage 1 passes it.
    fclose's write-back is a guard (barrier): it depends on the handle's mode in RAM."""
    funcs, gets = input_functions(d, k)
    block = funcs | gets
    atk = address_taken(d, k)
    s1 = Walk(d, k, [BASE + 0x44], {S1_FACTORY, S1_MENU, S1_RUN_S2}, block, atk=atk)
    modes = {r0 for a, r0, _ in s1.stops if a == S1_RUN_S2}
    s2 = {m: Walk(d, k, [S2_RAM], {S2_MENU, FCLOSE_FLUSH}, block, args={0: m}, atk=atk)
          for m in sorted(modes)}
    return s1, s2, block, atk


def bl7_writes(d, ctx):
    """Automatic paths write nothing, except update mode's rewrite of the flag sector at 0xF8000000."""
    k = ctx["consts"]
    s1, s2, block, atk = automatic_paths(d, k)
    snk = sinks(d, k)
    ind = s1.indirect.union(*(w.indirect for w in s2.values()))
    unknown = sorted(a for a in ind if a not in INDIRECT_OK)
    silent = {m: sorted(w.hits) for m, w in s2.items() if m != 5 and w.hits}
    # update mode with the flag writer as a barrier too: every other write sink is unreachable
    m5 = Walk(d, k, [S2_RAM], {S2_MENU, FCLOSE_FLUSH, FLAG_WRITE}, block, args={0: 5}, atk=atk) \
        if 5 in s2 else None
    m5_rest = sorted(m5.hits) if m5 else ["mode 5 not reached"]
    m5_calls = sorted({r0 for a, r0, _ in m5.stops if a == FLAG_WRITE}, key=str) if m5 else []
    fw = Walk(d, k, [FLAG_WRITE], set(), block, args={0: 0}, atk=atk)
    fw_prims = {t for t in FLASH_PRIMS if any(word(d, a) == enc_bl(a, t) for a in fw.reached)}
    # fclose writes back only handles opened with mode 2; every automatic fopen uses mode 1
    fopen_modes = set().union(*({dict(args).get(1) for t, args in w.entries if t == FOPEN}
                                for w in s2.values()))
    alloc_callers = {o2a(o) for o in range(0, len(d) - 3, 4) if u32(d, o) == enc_bl(o2a(o), HANDLE_ALLOC)}
    guarded = sorted(m for m, w in s2.items() if any(a == FCLOSE_FLUSH for a, _, _ in w.stops))
    icalls = set().union(*(w.icalls for w in s2.values()))
    # The two menus act only after a UART read: walk each up to its first input call.
    menu_hits = set()
    for entry in (S1_MENU, S2_MENU):
        menu_hits |= Walk(d, k, [entry], set(), block, atk=atk).hits
    gets_ok = all(1 < k[o2a(o)].get(1, 0) < 0x10000 for o in range(0, len(d) - 3, 4)
                  if (u32(d, o) & 0x0F000000) == 0x0B000000 and
                  branch_target(u32(d, o), o2a(o)) in GETS)   # r1 < 2 would return without input
    ok = (set(s2) == {0, 1, 5, 6} and not s1.hits and not silent and not unknown and not m5_rest
          and m5_calls == [0] and fw_prims == {0x101740, 0x1017BC, 0x1017CC, 0x1017F4}
          and fopen_modes == {1} and alloc_callers == {0x10870C} and not menu_hits
          and atk == SPRINTF_CALLBACKS
          and gets_ok and block == {0xFFFF1F70, 0x107508} | set(GETS) and len(snk) >= 8)
    if ok:
        return ok, ("stage 1 passes modes %s; stage 1 and modes 0/1/6 reach none of %d write sinks; "
                    "mode 5 writes only via 0x%X(r0=0) = erase+program 0xF8000000; every fopen is "
                    "mode 1 so fclose write-back (modes %s) stays off; %d indirect calls -> %d "
                    "address-taken targets; exits: %s; menus read UART before any write" % (
                        sorted(s2), len(snk), FLAG_WRITE, guarded, len(icalls), len(atk),
                        ", ".join(INDIRECT_OK[a] for a in sorted(ind) if a in INDIRECT_OK)))
    return ok, ("modes %s s1 %s silent %s unknown %s m5 rest %s m5 calls %s prims %s fopen %s "
                "alloc %s menu %s gets %s input %s" % (
                    sorted(s2), [hex(x) for x in sorted(s1.hits)],
                    {m: [hex(x) for x in h] for m, h in silent.items()}, [hex(x) for x in unknown],
                    [hex(x) for x in m5_rest], m5_calls, [hex(x) for x in sorted(fw_prims)],
                    fopen_modes, [hex(x) for x in alloc_callers], [hex(x) for x in menu_hits],
                    gets_ok, [hex(x) for x in sorted(block)]))


def bl8_no_mpu_sio(d, ctx):
    """The bootloader drives SIO channels 0/1 (LCD panel); never SIO3, the MPU link."""
    k = ctx["consts"]
    bad = [hex(a) for a, regs in k.items() for v in regs.values() if 0xC0820300 <= v < 0xC0820400]
    chans = set()
    for o in range(0, len(d) - 3, 4):
        a, w = o2a(o), u32(d, o)
        if (w & 0x0F000000) == 0x0B000000 and branch_target(w, a) == 0x103014:
            chans.add(k[a].get(0))
    ok = not bad and chans <= {0, 1} and chans
    return ok, "SIO config 0x103014 channels %s; constants in SIO3 0xC0820300-3FF: %s" % (
        sorted(c if c is not None else -1 for c in chans), bad or "none")


def bl9_flag_agreement(d, ctx):
    """EnableBootDisk stores 0xFFFFFFFF into the flag the bootloader tests with cmn #1."""
    main = ctx["main"]
    mb = 0xFF810000
    stored = {}
    for name, fn in (("Enable", 0xFF9373C8), ("Disable", 0xFF9374AC)):
        for i in range(0, 0xE0, 4):
            w = u32(main, fn - mb + i)
            if (w & 0x0FFFFFFF) == 0x07873002:                               # str r3, [r7, r2]
                p = u32(main, fn - mb + i - 4)
                r6 = u32(main, fn - mb + 4) == 0xE3A0624F and u32(main, fn - mb + 8) == 0xE2866302
                stored[name] = {0xE3E03000: ON, 0xE3A03000: 0}.get(p) if r6 else None  # r6 = 0xF8000004
                break
    reader = (word(d, 0xFFFF01E4) == 0xE5901000 and word(d, 0xFFFF01E8) == 0xE3710001 and
              ctx["consts"][0xFFFF01E4].get(0) == FLAG_BOOT and word(d, 0xFFFF01EC) == 0x1A000002)
    ok = stored == {"Enable": ON, "Disable": 0} and reader
    return ok, "EnableBootDisk writes %s, DisableBootDisk writes %s; bootloader enters the card check on 0xFFFFFFFF: %s" % (
        hex(stored.get("Enable", -1)), hex(stored.get("Disable", -1)), reader)


def bl10_handoff_cp15(d, ctx):
    """Automatic stage-2 paths keep stage 1's PU/cache/TCM set-up; only V and cache ops change."""
    s1w, s2w, _, _ = automatic_paths(d, ctx["consts"])
    s1 = sorted((a, c) for a, c, _, _ in s1w.cp if c != "msr")
    s2 = sorted(set().union(*(w.cp for w in s2w.values())))
    s2_cfg = [x for x in s2 if x[1] not in (1, 7, "msr")]
    s2_c1 = [x[0] for x in s2 if x[1] == 1]
    v_only = all(word(d, a - 4) in (0xE3C44A02, 0xE3844A02) for a in s2_c1)
    s1_regs = sorted({c for _, c in s1})
    ok = not s2_cfg and v_only and s1_regs == [1, 2, 3, 5, 6, 9]
    return ok, "stage 1 writes c%s; stage 2 (automatic) writes only c1.V and c7 cache ops (%d) %s" % (
        "/c".join(str(c) for c in s1_regs), len(s2), "" if ok else s2_cfg)


AUTOEXEC_NAME = 0x1003C8              # "AUTOEXEC.BIN", passed to the loader by mode 6 only


def boot_disk_mode(d, files, power=0):
    """Stage 2 mode 6 (what stage 1 runs after a successful card check), files stubbed."""
    log, screens = [], []
    hooks = dict(text_hooks(log))
    hooks.update(file_hooks(files, log))

    def screen(uc):
        screens.append(uc.reg_read(UC_ARM_REG_R0))
        uc.reg_write(UC_ARM_REG_R0, 0)

    def ret(v):
        return lambda uc: uc.reg_write(UC_ARM_REG_R0, v)
    hooks.update({FAT_INIT: ret(0), CF_POWER: ret(power), SCREEN: screen,
                  FLAG_WRITE: lambda uc: "FLAG_WRITE", CF_WRITE: lambda uc: "CF_WRITE",
                  S2_MENU: lambda uc: "MENU", RAM_EXEC: lambda uc: "JUMP"})
    hooks.update({a: (lambda uc: "FLASH") for a in FLASH_PRIMS})

    def setup(u):
        u.mem_write(0x1000, b"\xA5" * (0x100000 - 0x1000))
    u, stop = call(d, S2_RAM, (6,), hooks, setup)
    state = {"r0": u.reg_read(UC_ARM_REG_R0), "r1": u.reg_read(UC_ARM_REG_R1),
             "lr": u.reg_read(UC_ARM_REG_LR), "cpsr": u.reg_read(UC_ARM_REG_CPSR),
             "sp": u.reg_read(UC_ARM_REG_SP), "vectors": bytes(u.mem_read(0, 0x40)) == bytes(d[:0x40]),
             "ram_zero": not any(u.mem_read(0x1000, 0x100000 - 0x1000)),
             "file": bytes(u.mem_read(FILE_AT, 0x2000))}
    return stop, screens, [m for m in log if isinstance(m, tuple)], state


def bl11_autoexec(d, ctx):
    """Mode 6: AUTOEXEC.BIN entry state, and what happens when it is missing or CF power fails."""
    payload = bytes((i * 7 + 3) & 0xFF for i in range(0x1648))      # autoload footprint, 5,704 B
    bad = []
    stop, screens, reads, st = boot_disk_mode(d, {"AUTOEXEC.BIN": payload})
    handoff = (st["r0"] == 0 and st["r1"] == RAM_EXEC and st["lr"] == JUMP_RET
               and st["cpsr"] & 0xDF == 0xD3 and st["vectors"] and st["ram_zero"]
               and 0x40000000 <= st["sp"] < 0x40001000 and st["file"][:len(payload)] == payload)
    if stop != "JUMP" or screens or not handoff or reads != [("READ_FULL", "AUTOEXEC.BIN")]:
        bad.append(("present", stop, screens, reads, {k: v for k, v in st.items() if k != "file"}))
    stop, screens, reads, _ = boot_disk_mode(d, {"30D00106.FIR": ctx["fir"]})
    if stop != "MENU" or screens or reads:
        bad.append(("missing", stop, screens, reads))
    stop, screens, reads, _ = boot_disk_mode(d, {"AUTOEXEC.BIN": payload}, power=1)
    if stop != "MENU" or screens or reads:
        bad.append(("no CF power", stop, screens, reads))
    k = ctx["consts"]
    f9 = [o2a(o) for o in range(0, len(d) - 3, 4) if u32(d, o) == 0x00810000] + \
        [a for a, regs in k.items() if 0x00810000 in regs.values()]
    if f9:
        bad.append(("0x00810000 formed", [hex(a) for a in f9]))
    return not bad, ("AUTOEXEC.BIN read whole, written via 0x%08X, entered at 0x%08X with r0=0, "
                     "lr=0x%X (a return reaches the UART menu), SVC, IRQ/FIQ off, vectors at 0, "
                     "RAM 0x1000-0xFFFFF zeroed, no LCD screen, no flash or card write; missing file "
                     "or no CF power -> UART menu 0x%X, no screen; 0x00810000 formed nowhere" % (
                         FILE_AT, RAM_EXEC, JUMP_RET, S2_MENU) if not bad else "%r" % (bad[0],))


PU_SETUP = 0xFFFF1E04                 # called first from reset (0xFFFF0158), before any decision
TCM_SETUP = (0xFFFF015C, 0xFFFF01B4)  # ITCM, vectors to 0, V off, DTCM


def cp15_writes(d, k, start, end):
    """[(CRn, CRm, opc2, value)] for each `mcr p15` in [start, end). For c1 the value is the
    pair (bits set, bits cleared) applied to what the preceding `mrc c1` read."""
    out, sets, clears, loc = [], None, 0, {}
    for a in range(start, end, 4):
        w = word(d, a)
        imm = ror(w & 0xFF, 2 * ((w >> 8) & 15))
        if (w & 0x0FEF0FF0) == 0x01E00000:                                   # mvn rd, rm
            v = loc.get(w & 15, k[a].get(w & 15))
            if v is not None:
                loc[(w >> 12) & 15] = ~v & 0xFFFFFFFF
        elif (w & 0x0F100F10) == 0x0E100F10 and (w >> 16) & 15 == 1:         # mrc c1
            sets, clears = 0, 0
        elif sets is not None and (w & 0x0FFFF000) == 0x03800000:            # orr r0, r0, #imm
            sets |= imm
        elif sets is not None and (w & 0x0FFFF000) == 0x03C00000:            # bic r0, r0, #imm
            clears |= imm
        elif sets is not None and (w & 0x0FFFFFF0) == 0x00000000:            # and r0, r0, rm
            m = loc.get(w & 15, k[a].get(w & 15))
            clears |= ~m & 0xFFFFFFFF if m is not None else 0xFFFFFFFF
        elif (w & 0x0F100F10) == 0x0E000F10:                                 # mcr p15
            crn, crm, op2 = (w >> 16) & 15, w & 15, (w >> 5) & 7
            out.append((crn, crm, op2, (sets, clears) if crn == 1 else k[a].get((w >> 12) & 15)))
            if crn == 1:
                sets = None
        if is_ret(w) and w >> 28 == 14:
            break
    return out


def pu_regions(writes):
    regs = {}
    for crn, crm, op2, v in writes:
        if crn == 6 and op2 == 0 and v is not None and v & 1:
            regs[crm] = (v & 0xFFFFF000, 1 << (((v >> 1) & 0x1F) + 1))
    return regs


def attributes(writes, addr):
    """(region, data-cacheable, instruction-cacheable, access bits) under the highest region."""
    regs, vals = pu_regions(writes), {(crn, crm, op2): v for crn, crm, op2, v in writes if crn != 1}
    hit = max((r for r, (b, s) in regs.items() if b <= addr < b + s), default=None)
    if hit is None:
        return None
    return (hit, (vals.get((2, 0, 0), 0) >> hit) & 1, (vals.get((2, 0, 1), 0) >> hit) & 1,
            (vals.get((5, 0, 0), 0) >> (2 * hit)) & 3)


def bl12_reset_pu(d, ctx):
    """Stage 1's protection-unit and TCM set-up: the state the main firmware, a FIR and
    AUTOEXEC.BIN all inherit (stage 2's automatic paths change only c1.V and caches, BL10)."""
    k = ctx["consts"]
    pu = cp15_writes(d, k, PU_SETUP, PU_SETUP + 0x80)
    tcm = cp15_writes(d, k, *TCM_SETUP)
    want_regions = {0: (0, 1 << 32), 1: (0, 1 << 30), 2: (0xF8000000, 1 << 27),
                    3: (0xC0000000, 1 << 29), 4: (0xFF800000, 1 << 23), 5: (0, 1 << 27)}
    want_other = [(2, 0, 0, 0x30), (3, 0, 0, 0x30), (2, 0, 1, 0x30), (5, 0, 0, 0xFFF), (5, 0, 1, 0xFFF),
                  (1, 0, 0, (0xC001107D, 0))]
    want_tcm = [(9, 1, 1, 6), (1, 0, 0, (0x40000, 0)), (1, 0, 0, (0, 0x2000)), (9, 1, 0, 0x40000006),
                (1, 0, 0, (0x10000, 0))]
    first = word(d, 0xFFFF0158) == enc_bl(0xFFFF0158, PU_SETUP)
    vec = (k[0xFFFF017C].get(0), k[0xFFFF017C].get(1), k[0xFFFF017C].get(2)) == (BASE, 0, 0x10)
    probes = {"window 0xF87F0000": (0xF87F0000, (2, 0, 0, 3)), "flags 0xF8000000": (0xF8000000, (2, 0, 0, 3)),
              "main 0xFF810000": (0xFF810000, (4, 1, 1, 3)), "RAM 0x800000": (RAM_EXEC, (5, 1, 1, 3)),
              "alias 0x10800000": (FILE_AT, (1, 0, 0, 3)), "MMIO 0xC0000000": (0xC0000000, (3, 0, 0, 3))}
    got = {n: attributes(pu, a) for n, (a, _) in probes.items()}
    ok = (pu_regions(pu) == want_regions and [w for w in pu if w[0] != 6] == want_other
          and tcm == want_tcm and first and vec and all(got[n] == w for n, (_, w) in probes.items()))
    if ok:
        return ok, ("reset calls 0x%X first: PU on, I+D caches on, 6 regions (4G/1G at 0, flash "
                    "0xF8000000 128M, MMIO 0xC0000000 512M, ROM 0xFF800000 8M, RAM 0 128M), only "
                    "ROM and RAM cacheable, all full access; ITCM 4K at 0 with vectors copied, "
                    "V=0, DTCM 4K at 0x40000000. Flash window/flags uncached, 0x1080xxxx an "
                    "uncached view" % PU_SETUP)
    return ok, "pu %r tcm %r first %s vec %s attrs %r" % (pu, tcm, first, vec, got)


CHECKS = (("BL1 identity", bl1_identity), ("BL2 layout", bl2_layout),
          ("BL3 decision", bl3_decision), ("BL4 card markers", bl4_markers),
          ("BL5 file loader", bl5_loader), ("BL6 update mode", bl6_update_mode),
          ("BL7 automatic writes", bl7_writes), ("BL8 no MPU SIO", bl8_no_mpu_sio),
          ("BL9 bootflag value", bl9_flag_agreement), ("BL10 handoff CP15", bl10_handoff_cp15),
          ("BL11 AUTOEXEC handoff", bl11_autoexec), ("BL12 reset PU map", bl12_reset_pu))


def run_all(d, ctx, skip_identity=False):
    ctx = dict(ctx)
    ctx["consts"] = constants(d)
    out = {}
    for name, fn in CHECKS:
        if skip_identity and fn is bl1_identity:
            continue
        try:
            out[name] = fn(d, ctx)
        except Exception as e:  # a control may crash the emulation; that is a failure
            out[name] = (False, "error %s: %s" % (type(e).__name__, e))
    return out


# ---------------------------------------------------------------------------------------
# Negative controls: each mutation must trip exactly its target.
def m_identity(d):
    d[0xFFF0] ^= 0x01                                    # erased tail byte


def m_layout(d):
    o = a2o(0xFFFF0FF4)
    struct.pack_into("<I", d, o, S2_END + 4)             # stage-2 copy end literal


def m_decision(d):
    patch(d, 0xFFFF0218, 0x1A000012)                     # update-marker test beq -> bne


def m_markers(d):
    patch(d, 0x101E48, 0xE284002C)                       # EOS_DEVELOP compare at 0x2C


def m_loader(d):
    patch(d, 0x102090, 0xE1500000)                       # cmn r0,#1 -> cmp r0,r0: stored board ID ignored


def m_update(d):
    patch(d, 0x1001CC, 0xE1A00000)                       # never mark a tried FIR as done


def m_write(d):
    patch(d, 0x100050, enc_bl(0x100050, 0x101740))       # mode 1 calls the sector erase (static only:
                                                         # mode 1 is not emulated, mode 6 is, BL11)


def m_sio(d):
    for o in range(0, len(d) - 3, 4):
        a = o2a(o)
        if u32(d, o) == enc_bl(a, 0x103014) and u32(d, o - 4) == 0xE3A00001:
            struct.pack_into("<I", d, o - 4, 0xE3A00003)   # channel 1 -> 3
            return


def m_main(ctx):
    main = bytearray(ctx["main"])
    for i in range(0, 0xE0, 4):
        o = 0xFF9373C8 - 0xFF810000 + i
        if u32(main, o) == 0xE3E03000:
            struct.pack_into("<I", main, o, 0xE3A03000)  # EnableBootDisk would write 0
            break
    ctx = dict(ctx)
    ctx["main"] = bytes(main)
    return ctx


def m_handoff(d):
    patch(d, 0x100050, enc_bl(0x100050, 0x10BA00))       # mode 1 re-runs the PU set-up


def m_autoexec(d):
    d[a2o(AUTOEXEC_NAME) + 11] = ord("X")                 # mode 6 asks for AUTOEXEC.BIX


def m_pu(d):
    patch(d, 0xFFFF1E34, 0xE3A00034)                     # cacheable mask 0x30 -> 0x34 (flash cached)


CONTROLS = (("identity", m_identity, None, "BL1 identity"),
            ("stage-2-size", m_layout, None, "BL2 layout"),
            ("flag-polarity", m_decision, None, "BL3 decision"),
            ("marker-offset", m_markers, None, "BL4 card markers"),
            ("board-id-ignored", m_loader, None, "BL5 file loader"),
            ("fir-retry", m_update, None, "BL6 update mode"),
            ("erase-in-mode-1", m_write, None, "BL7 automatic writes"),
            ("sio3", m_sio, None, "BL8 no MPU SIO"),
            ("enable-writes-0", None, m_main, "BL9 bootflag value"),
            ("pu-reset-in-mode-1", m_handoff, None, "BL10 handoff CP15"),
            ("autoexec-name", m_autoexec, None, "BL11 AUTOEXEC handoff"),
            ("flash-cacheable", m_pu, None, "BL12 reset PU map"))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image", nargs="?", default=DEFAULTS["image"])
    ap.add_argument("--fir", default=DEFAULTS["fir"])
    ap.add_argument("--dec", default=DEFAULTS["dec"])
    ap.add_argument("--main", default=DEFAULTS["main"])
    ap.add_argument("--extra-fir", action="append", default=[])
    ap.add_argument("--no-controls", action="store_true")
    args = ap.parse_args()
    for key in ("image", "fir", "dec", "main"):
        if not os.path.exists(getattr(args, key)):
            print("FAIL: %s input %s not found (Canon data stays outside git)" % (key, getattr(args, key)))
            return 2
    d = bytearray(open(args.image, "rb").read())
    ctx = {"fir": open(args.fir, "rb").read(), "dec": open(args.dec, "rb").read(),
           "main": open(args.main, "rb").read(), "extra": args.extra_fir}
    print("inputs: image %s… fir %s… dec %s… main %s…" % tuple(
        hashlib.sha256(x).hexdigest()[:12] for x in (d, ctx["fir"], ctx["dec"], ctx["main"])))
    failures = []
    for name, (ok, detail) in run_all(d, ctx).items():
        print("%s %-20s %s" % ("PASS" if ok else "FAIL", name, detail))
        if not ok:
            failures.append(name)
    print("positive: %s" % ("PASS" if not failures else "FAIL"))
    if not args.no_controls:
        for cname, mut_img, mut_ctx, target in CONTROLS:
            buf = bytearray(d)
            if mut_img:
                mut_img(buf)
            c = mut_ctx(ctx) if mut_ctx else ctx
            res = run_all(buf, c, skip_identity=target != "BL1 identity")
            tripped = [n for n, (ok, _) in res.items() if not ok]
            if tripped == [target]:
                print("control %-20s rejected (trips %s)" % (cname, target))
            else:
                print("control %-20s NOT isolated (trips %s, expected [%s])" % (cname, tripped, target))
                failures.append("control:" + cname)
    print("RESULT: %s" % ("PASS" if not failures else "FAIL"))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
