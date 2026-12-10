#!/usr/bin/env python3
"""normal_input_check.py -- EOS 30D normal-operation key path, re-derived and emulated.

Canon's normal firmware (1.0.6 MAIN_FIRMWARE) receives every MPU key as {class, param}:

  MPU dispatcher 0xFFA6684C -> key callback 0xFF81DA68 -> ring[101] at 0xFA20
  -> MainMessQueue *0x2AF20 -> MainCtrl 0xFF81B470, type 2 -> 0xFF823010
  -> 0xFF822E84 (class switch) -> 0xFF81B8A4 (GUI key map) -> 0xFF82A954(event)
  -> GUI queue *0x2A000 -> GuiMainTask -> 0xFF8252C8(event) -> 0xFF90F0F4(command)
  -> command handler 0xFF8249E8 -> mode request 0xFF825930.

JUMP, Silver Lantern's open/close key, is class 0xA2: MainCtrl 0xFF822FCC sends MPU 0x72 and
calls the GUI key map, whose handler 0xFF81B9C4 posts event 0x08 (one per message, parameter
ignored); event 0x08 is command 0x810, and Canon's playback command switch 0xFF82D6A8 opens its
jump dialog (0xFF854920, "[GUI] StartPlJumpNApp") on 0x810.  F5/E5 check that chain and that
no other class or event reaches it.

The tool checks the addresses and tables that carry that path, then runs Canon's real code
under Unicorn: the callback + MainCtrl dispatch for every class and edge parameter, the
event -> command table, and the command -> mode requests.  docs/NORMAL_INPUT_30D.md records
the evidence and what each class is (and is not) known to be.

Each check has a one-word negative control that must make it fail.

Usage: python3 tools/normal_input_check.py [item1_MAIN_FIRMWARE.bin]
Needs unicorn 2.x and capstone 5.x.  The firmware is a git-ignored local artifact.
GPLv2. Part of Silver Lantern.
"""
import os
import struct
import sys

from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
                               UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_CPU_ARM_946)

ROM = 0xFF810000
DATA_SRC, DATA_DST, DATA_LEN = 0xFFB58FD0, 0x1900, 0xD5F0
RET = 0x01FFF000

KEY_DISPATCH = 0xFFA6684C
KEY_CB, KEY_SLOT = 0xFF81DA68, 0xB9A4
RING, RING_IDX = 0xFA20, 0x1C78
MAIN_Q = 0x2AF20
MAINCTRL = 0xFF81B470
TYPE2, CLASS_SWITCH, GUI_MAP = 0xFF823010, 0xFF822E84, 0xFF81B8A4
EVENT_SINK, EVENT_TABLE, GUI_HANDLER = 0xFF82A954, 0xFF825368, 0xFF8252C8
CMD_SEND, CMD_HANDLER, MODE_SET = 0xFF90F0F4, 0xFF8249E8, 0xFF825930
POST, ASSERT = 0xFFB15EE4, 0xFFB286F4

# Mode byte used by the SET handler and the GUI command path; 2 is a normal shooting mode
# in which SET maps to event 2 (probe value, not a hardware measurement).
MODE = 0x1C7C
A5_FLAG = 0xFEE4                 # 0xA5 -> event 0x0C when this word is 2
B0_X = 0x265E0                   # 0xB0/0xB5 guard reads [B0_X + 0x94]

md = Cs(CS_ARCH_ARM, CS_MODE_ARM)


def u32(img, a):
    return struct.unpack_from("<I", img, a - ROM)[0]


def ins(img, a):
    i = next(md.disasm(img[a - ROM:a - ROM + 4], a), None)
    return (i.mnemonic + " " + i.op_str) if i else "?"


def cstr(img, a):
    o = a - ROM
    return img[o:img.find(b"\0", o, o + 64)].decode("latin1")


class Machine:
    """Canon's ROM and RAM with the .data copy; stubs return 0 or stop."""
    STOP = object()

    def __init__(self, img):
        self.u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        self.u.ctl_set_cpu_model(UC_CPU_ARM_946)
        self.u.mem_map(0, 0x02000000)
        self.u.mem_map(ROM, 0x00800000)
        self.u.mem_write(ROM, img)
        self.u.mem_map(0xC0000000, 0x01000000)
        self.u.mem_write(DATA_DST, img[DATA_SRC - ROM:DATA_SRC - ROM + DATA_LEN])
        self.stubs, self.seen, self.posts = {}, [], []
        self.u.hook_add(UC_HOOK_CODE, self._code)

    def _code(self, uc, addr, size, ud):
        if addr == RET:
            uc.emu_stop()
            return
        f = self.stubs.get(addr)
        if f is None:
            return
        self.seen.append(addr)
        r = f(self)
        if r is Machine.STOP:
            uc.emu_stop()
            return
        uc.reg_write(UC_ARM_REG_R0, (0 if r is None else r) & 0xFFFFFFFF)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    def reg(self, r):
        return self.u.reg_read(r)

    def rd(self, a):
        return struct.unpack("<I", self.u.mem_read(a, 4))[0]

    def wr(self, a, v):
        self.u.mem_write(a, struct.pack("<I", v))

    def call(self, entry, args=(), count=300000):
        for r, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
            self.u.reg_write(r, v)
        self.u.reg_write(UC_ARM_REG_SP, 0x01F00000)
        self.u.reg_write(UC_ARM_REG_LR, RET)
        self.u.emu_start(entry, 0, count=count)
        return self.reg(UC_ARM_REG_R0)


def quiet(m):
    return 0


# ---------------------------------------------------------------- emulation

def class_events(img, code, param, mode=2, extra=None):
    """Run Canon's callback and MainCtrl type-2 dispatch; return the GUI event codes."""
    m = Machine(img)
    for a in (0xFFB1F4C0, 0xFFB153D4, 0xFFB153E0, 0xFFB219E8, 0xFFB219F4, 0xFFB17F1C,
              0xFFB17F38, 0xFF93557C, 0xFF81AFCC, 0xFF81AECC, 0xFF82113C, 0xFF81EE78,
              0xFF8214B8, 0xFF811780, 0xFF82151C, 0xFFA66A18, 0xFF82289C):
        m.stubs[a] = quiet
    m.stubs[ASSERT] = lambda m: Machine.STOP
    m.stubs[POST] = lambda m: (m.posts.append((m.reg(UC_ARM_REG_R0), m.reg(UC_ARM_REG_R1))), 0)[1]

    m.wr(KEY_SLOT, KEY_CB)
    m.wr(RING_IDX, 7)
    m.u.mem_write(0x1E00000, bytes([3, code & 0xFF, param & 0xFF]))
    m.call(KEY_DISPATCH, (0, 0x1E00000))
    if not m.posts:
        return None                       # callback never posted: path broken
    _, idx = m.posts[0]
    slot = RING + 12 * idx
    msg = [m.rd(slot), m.rd(slot + 4), m.rd(slot + 8)]
    if msg != [2, code & 0xFF, param & 0xFF]:
        return None

    m.posts.clear()
    m.wr(0x1C80, 0)                       # last-key gate
    m.wr(0x27160, 0)                      # 0xC0 status gate
    m.wr(0x1CA4, 0)                       # mode gate
    m.wr(MODE, mode)
    for a, v in (extra or {}).items():
        m.wr(a, v)
    m.call(TYPE2, (slot,))
    return [ev for _, p in m.posts for ev in [m.rd(p + 4)] if m.rd(p) == 1]


def handler_events(img, entry, extra=None):
    """Call one GUI key handler directly, with the state its guard reads, and return events."""
    m = Machine(img)
    for a in (0xFFB1F4C0, 0xFFB153D4, 0xFFB153E0, 0xFFB219E8, 0xFFB219F4, 0xFFB17F1C,
              0xFFB17F38, 0xFF93557C, 0xFF81AFCC, 0xFF81AECC, 0xFF82113C, 0xFF81EE78,
              0xFF8214B8, 0xFF811780, 0xFF82151C, 0xFFA66A18, 0xFF82289C):
        m.stubs[a] = quiet
    m.stubs[ASSERT] = lambda m: Machine.STOP
    m.stubs[POST] = lambda m: (m.posts.append((m.reg(UC_ARM_REG_R0), m.reg(UC_ARM_REG_R1))), 0)[1]
    m.wr(MODE, 2)
    for a, v in (extra or {}).items():
        m.wr(a, v)
    m.call(entry, ())
    return [ev for _, p in m.posts for ev in [m.rd(p + 4)] if m.rd(p) == 1]


def event_command(img, ev):
    """Run the GUI event handler; return the command it sends, or None."""
    m = Machine(img)
    for a in (0xFFB1F4C0, 0xFFB1EBFC, 0xFFB1ED50, 0xFFB1EFA0, 0xFFB14FA4):
        m.stubs[a] = quiet
    m.stubs[0xFFB286F4] = lambda m: Machine.STOP
    sent = []
    m.stubs[CMD_SEND] = lambda m: (sent.append(m.reg(UC_ARM_REG_R0)), 0)[1]
    m.wr(MODE, 2)
    m.call(GUI_HANDLER, (ev, 0))
    return sent[0] if len(sent) == 1 else None


def command_mode(img, cmd, current=0):
    """Run the GUI command handler; return the mode it requests, or None."""
    m = Machine(img)
    m.stubs[0xFFB1F4C0] = quiet
    m.stubs[0xFF82A954] = quiet
    m.stubs[ASSERT] = lambda m: Machine.STOP
    modes = []
    m.stubs[MODE_SET] = lambda m: (modes.append(m.reg(UC_ARM_REG_R0)), 0)[1]
    m.wr(0x1E90, current)
    m.call(CMD_HANDLER, (0x18, cmd, 0, 0))
    return modes[0] if len(modes) == 1 else None


# ---------------------------------------------------------------- static facts

def f1_path(img):
    bad = []
    want = {
        0xFF823048: "cmp r2, #2",
        0xFF82304C: "bne #0xff823058",
        0xFF823050: "bl #0xff822e84",
        0xFF822EA8: "ldr r3, [r4, #4]",
        0xFF822EAC: "sub r3, r3, #0xa2",
        0xFF822EB0: "cmp r3, #0x15",
        0xFF822EB4: "ldrls pc, [pc, r3, lsl #2]",
        0xFF822FE4: "ldmib r4, {r0, r1}",
        0xFF822FE8: "bl #0xff81b8a4",
        0xFF81B4CC: "add r0, r4, r5",
        0xFF81B4D4: "bl #0xff823010",
    }
    for a, t in want.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    if u32(img, 0xFF822EBC) != 0xFF822FCC or u32(img, 0xFF822EBC + 4 * 0x15) != 0xFF822FB4:
        bad.append("class switch table bounds")
    return bad, "MPU -> callback -> MainMessQueue -> MainCtrl type 2 -> 0xFF822E84 -> 0xFF81B8A4"


def f2_keys(img):
    bad = []
    tbl = 0xFF81B904
    want = {
        0xA0: 0xFF81B9AC, 0xA1: 0xFF81B9B8, 0xA2: 0xFF81B9C4, 0xA3: 0xFF81BAFC,
        0xA4: 0xFF81B9DC, 0xA5: 0xFF81B9E8, 0xA6: 0xFF81BA44, 0xA7: 0xFF81BA8C,
        0xA8: 0xFF81BAAC, 0xA9: 0xFF81B968, 0xAA: 0xFF81B968, 0xAB: 0xFF81BB60,
        0xAC: 0xFF81BACC, 0xAD: 0xFF81BB60, 0xAE: 0xFF81BB60, 0xAF: 0xFF81BB60,
        0xB0: 0xFF81BB38, 0xB1: 0xFF81BB60, 0xB2: 0xFF81BB60, 0xB3: 0xFF81BB60,
        0xB4: 0xFF81BB60, 0xB5: 0xFF81BB38, 0xB6: 0xFF81BB60, 0xB7: 0xFF81BB60,
        0xB8: 0xFF81BB2C,
    }
    for c, target in want.items():
        if u32(img, tbl + 4 * (c - 0xA0)) != target:
            bad.append("class 0x%02X handler %08x" % (c, u32(img, tbl + 4 * (c - 0xA0))))
    # 10-position selector: params 0..9 -> events 0x30..0x39, one table at 0xFF81B87C.
    if u32(img, 0xFF81BB84) != 0xFF81B87C:
        bad.append("0xA3 table pointer")
    for p in range(10):
        if u32(img, 0xFF81B87C + 4 * p) != 0x30 + p:
            bad.append("0xA3 param %d" % p)
    # named events from the handlers themselves
    for a, t in {0xFF81B9AC: "mov r0, #4", 0xFF81B9B8: "mov r0, #6",
                 0xFF81B9DC: "mov r0, #0xa", 0xFF81BA58: "mov r0, #2",
                 0xFF81BA94: "mov r0, #0x20", 0xFF81BAA0: "mov r0, #0x21",
                 0xFF81BAB4: "mov r0, #0x22", 0xFF81BAC0: "mov r0, #0x23",
                 0xFF81BB2C: "mov r0, #0x3e", 0xFF81BB58: "mov r0, #0x3f"}.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    # dials: >0x7F is the previous sign, 1..0x7F the next sign
    if ins(img, 0xFF81B968) != "cmp r5, #0x7f" or ins(img, 0xFF81B978) != "mov r0, #0" or \
            ins(img, 0xFF81B998) != "mov r0, #1":
        bad.append("dial sign decode")
    return bad, "GUI key map: 0xA0 MENU, 0xA1 INFO, 0xA4 PLAY, 0xA6 SET, 0xA9/0xAA dials; 0xA3 10-position"


def f3_events(img):
    bad = []
    tbl = EVENT_TABLE
    want = {0x00: 0xFF82550C, 0x01: 0xFF82551C, 0x02: 0xFF82552C, 0x04: 0xFF825558,
            0x06: 0xFF82556C, 0x08: 0xFF825544, 0x0A: 0xFF825564, 0x20: 0xFF825588,
            0x3E: 0xFF825580, 0x3F: 0xFF82572C}
    for e, target in want.items():
        if u32(img, tbl + 4 * e) != target:
            bad.append("event 0x%02X handler %08x" % (e, u32(img, tbl + 4 * e)))
    for a, t in {0xFF82552C: "mov r0, #0x810", 0xFF825534: "b #0xff825744",
                 0xFF825558: "mov r0, #0x800", 0xFF82555C: "add r0, r0, #0xf",
                 0xFF82556C: "mov r0, #0x820", 0xFF825570: "add r0, r0, #9",
                 0xFF825564: "mov r0, #0x10000000", 0xFF82557C: "b #0xff825744"}.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    return bad, "event 4 -> 0x80F, 6 -> 0x829, 0x0A -> 0x10000000, 2 -> 0x812"


def f4_mode(img):
    bad = []
    want = {0xFF824A24: "mov r2, #0x800", 0xFF824A28: "add r3, r2, #0xf",
            0xFF824A30: "beq #0xff824bec", 0xFF824A50: "mov r3, #0x820",
            0xFF824A54: "add r3, r3, #9", 0xFF824A5C: "beq #0xff824c2c",
            0xFF824A60: "cmp r4, #0x10000000", 0xFF824A64: "beq #0xff824c6c",
            0xFF824BEC: "ldr r2, [pc, #0x448]", 0xFF824C2C: "ldr r2, [pc, #0x410]",
            0xFF824C6C: "ldr r2, [pc, #0x3d4]"}
    for a, t in want.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    strings = {0xFF82503C: "[GUI] request MENU mode", 0xFF825044: "[GUI] request INFO mode",
               0xFF825048: "[GUI] request PLAY mode"}
    for a, s in strings.items():
        got = cstr(img, u32(img, a))
        if got != s:
            bad.append("%08x string %r" % (a, got))
    return bad, "command 0x80F -> MENU mode, 0x829 -> INFO mode, 0x10000000 -> PLAY mode"


# ---------------------------------------------------------------- expectations

def expected(code, param, mode=2):
    if code == 0xA0: return [4]
    if code == 0xA1: return [6]
    if code == 0xA2: return [8]
    if code == 0xA3: return [0x30 + param] if 0 <= param <= 9 else None
    if code == 0xA4: return [0x0A]
    if code == 0xA5: return []
    if code == 0xA6: return [2] if mode >= 2 else []
    if code == 0xA7: return [0x20] if param == 1 else [0x21]
    if code == 0xA8: return [0x22] if param == 1 else [0x23]
    if code in (0xA9, 0xAA):
        if param == 0: return []
        return [1] * param if param <= 0x7F else [0] * (256 - param)
    if code in (0xAB, 0xAC, 0xAD, 0xAE, 0xAF): return []
    if code in (0xB0, 0xB5): return [0x3F]
    if code == 0xB6 or code == 0xB7: return []
    if code == 0xB8: return [0x3E]
    return []          # 0xB1..0xB4, 0xB9..0xBF


CASES = ([(c, 1) for c in range(0xA0, 0xC0)] +
         [(0xA3, p) for p in range(10)] +
         [(0xA6, 0), (0xA7, 0), (0xA8, 0), (0xB0, 0), (0xB5, 0), (0xB8, 0)] +
         [(0xA9, p) for p in (1, 2, 3, 0x7F, 0x80, 0xFE, 0xFF, 0)] +
         [(0xAA, p) for p in (1, 2, 3, 0x7F, 0x80, 0xFE, 0xFF, 0)])

EVENT_COMMANDS = {0x00: 0x82C, 0x01: 0x82B, 0x02: 0x812, 0x04: 0x80F, 0x06: 0x829,
                  0x08: 0x810, 0x0A: 0x10000000, 0x0C: 0x10000001, 0x20: 0x819,
                  0x21: 0x81A, 0x22: 0x81B, 0x23: 0x81C, 0x30: 0x828, 0x35: 0x826,
                  0x3E: 0x10000002, 0x3F: 0x1000001A}

COMMAND_MODES = {(0x80F, 0): 2, (0x80F, 2): 0, (0x829, 0): 4, (0x10000000, 0): 1}


def f5_jump(img):
    """JUMP's chain, statically: 0xA2 -> event 8; 0x810 -> playback's jump dialog."""
    bad = []
    want = {
        0xFF822FD4: "mov r0, #0x72",          # MainCtrl's MPU notification for 0xA2 ...
        0xFF822FE8: "bl #0xff81b8a4",         # ... before the GUI key map
        0xFF81B9C4: "bl #0xff81afcc",         # guard: the word at 0x1C64
        0xFF81B9D0: "mov r0, #8",
        0xFF81B9D4: "bl #0xff82a954",
        0xFF82D6C0: "mov r1, #0x810",         # playback command switch 0xFF82D6A8
        0xFF82D6D4: "cmp r0, r1",
        0xFF82D6D8: "beq #0xff82d7fc",
        0xFF82D868: "mov r0, #1",
        0xFF82D86C: "bl #0xff854920",         # start the jump dialog
        0xFF8549C4: "ldr r2, [pc, #0x98]",
    }
    for a, t in want.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    if u32(img, 0xFF81B904 + 4 * 2) != 0xFF81B9C4:
        bad.append("0xA2 GUI map entry")
    if u32(img, 0xFF822EBC) != 0xFF822FCC:
        bad.append("0xA2 MainCtrl class entry")
    if u32(img, 0xFF854A64) != 0xFF854908 or cstr(img, 0xFF854908) != "[GUI] StartPlJumpNApp":
        bad.append("StartPlJumpNApp string")
    return bad, "JUMP 0xA2 -> event 8; command 0x810 -> playback StartPlJumpNApp (0xFF854920)"


def e_jump(img):
    """JUMP through Canon's real code, and its uniqueness."""
    bad = []
    for p in (0, 1, 0xFF):
        got = class_events(img, 0xA2, p)
        if got != [8]:
            bad.append("class 0xA2/%02X: got %r want [8]" % (p, got))
    if event_command(img, 8) != 0x810:
        bad.append("event 8 is not command 0x810")
    for ev in range(0x62):
        if ev != 8 and event_command(img, ev) == 0x810:
            bad.append("event 0x%02X also sends 0x810" % ev)
    for c in range(0xA0, 0xC0):
        for p in (0, 1):
            if c != 0xA2 and 8 in (class_events(img, c, p) or []):
                bad.append("class 0x%02X/%d also posts event 8" % (c, p))
    return bad, "0xA2 posts one event 8 per message (params 0/1/FF); only event 8 sends 0x810, " \
                "only 0xA2 posts event 8"


def e_classes(img):
    bad = []
    for code, param in CASES:
        want = expected(code, param)
        got = class_events(img, code, param)
        if got != want:
            bad.append("class 0x%02X/%02X: got %r want %r" % (code, param, got, want))
    return bad, "%d class/parameter cases through Canon's callback and type-2 dispatch" % len(CASES)


def e_conditional(img):
    """The two conditional classes, with their gates set to the documented branch."""
    bad = []
    # 0xA5 -> event 0x0C when [0xFEE4] == 2; nothing in the default state.
    if handler_events(img, 0xFF81B9E8, {A5_FLAG: 2}) != [0x0C]:
        bad.append("0xA5 gate")
    if handler_events(img, 0xFF81B9E8) != []:
        bad.append("0xA5 default")
    # 0xB0 suppressed when [0xFEE4] == 9 and (status & 0xC0) == 0; emitted otherwise.
    if handler_events(img, 0xFF81BB38, {A5_FLAG: 9, 0x27160: 0}) != []:
        bad.append("0xB0 guard did not suppress")
    if handler_events(img, 0xFF81BB38, {A5_FLAG: 9, 0x27160: 0xC0}) != [0x3F]:
        bad.append("0xB0 guarded event")
    if handler_events(img, 0xFF81BB38) != [0x3F]:
        bad.append("0xB0 default")
    return bad, "0xA5 conditional event 0x0C; 0xB0/0xB5 guard"


def e_events(img):
    bad = []
    for ev, want in EVENT_COMMANDS.items():
        got = event_command(img, ev)
        if got != want:
            bad.append("event 0x%02X: got %r want %#X" % (ev, got, want))
    return bad, "%d event -> command cases through Canon's GUI handler" % len(EVENT_COMMANDS)


def e_commands(img):
    bad = []
    for (cmd, cur), want in COMMAND_MODES.items():
        got = command_mode(img, cmd, cur)
        if got != want:
            bad.append("command %#X mode %d: got %r want %d" % (cmd, cur, got, want))
    for cmd in (0x810, 0x812):
        if command_mode(img, cmd, 0) is not None:
            bad.append("command %#X changed mode" % cmd)
    return bad, "%d command -> mode cases through Canon's command handler" % (len(COMMAND_MODES) + 2)


# ---------------------------------------------------------------- controls

def patch(img, a, w):
    b = bytearray(img)
    struct.pack_into("<I", b, a - ROM, w & 0xFFFFFFFF)
    return bytes(b)


CONTROLS = [
    ("0xA0 mapped to 0xA1's handler", 0xFF81B904, 0xFF81B9B8,
     lambda i: class_events(i, 0xA0, 1) != [4]),
    ("SET event 2 -> 3", 0xFF81BA58, 0xE3A00003,
     lambda i: class_events(i, 0xA6, 1) != [2]),
    ("dial CCW sign reversed", 0xFF81B978, 0xE3A00001,
     lambda i: class_events(i, 0xAA, 0x80) != [0] * 128),
    ("event 4 command 0x80F -> 0x80E", 0xFF82555C, 0xE280000E,
     lambda i: event_command(i, 4) != 0x80F),
    ("command 0x80F matcher 0xF -> 0xE", 0xFF824A28, 0xE282300E,
     lambda i: command_mode(i, 0x80F, 0) is None),
    ("0xA4 mapped to MENU's handler", 0xFF81B914, 0xFF81B9AC,
     lambda i: class_events(i, 0xA4, 1) != [0x0A]),
    ("0xA3 position 0 -> event 0x31", 0xFF81B87C, 0x31,
     lambda i: class_events(i, 0xA3, 0) != [0x30]),
    ("JUMP 0xA2 event 8 -> 9", 0xFF81B9D0, 0xE3A00009,
     lambda i: bool(e_jump(i)[0])),
    ("playback JUMP matcher 0x810 -> 0x820", 0xFF82D6C0, 0xE3A01E82,
     lambda i: bool(f5_jump(i)[0])),
]


# ---------------------------------------------------------------- main

def main():
    here = os.path.dirname(os.path.abspath(__file__))
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        here, "..", "artifacts", "recovered_scratchpad", "fw_dl", "30d106",
        "item1_MAIN_FIRMWARE.bin")
    if not os.path.exists(path):
        print("SKIP: MAIN_FIRMWARE.bin not present (git-ignored)")
        return 2
    img = open(path, "rb").read()
    fails = groups = 0
    for name, fn in (("F1", f1_path), ("F2", f2_keys), ("F3", f3_events), ("F4", f4_mode),
                     ("F5", f5_jump)):
        bad, note = fn(img)
        print("%-3s %s  %s" % (name, "ok  " if not bad else "FAIL", note))
        for b in bad:
            print("      " + b)
        fails += bool(bad)
        groups += 1

    # Emulation checks need the conditional gates read by class_events().

    for name, fn in (("E1", e_classes), ("E2", e_conditional), ("E3", e_events),
                     ("E4", e_commands), ("E5", e_jump)):
        bad, note = fn(img)
        print("%-3s %s  %s" % (name, "ok  " if not bad else "FAIL", note))
        for b in bad:
            print("      " + b)
        fails += bool(bad)
        groups += 1

    rejected = 0
    for what, a, w, must_fail in CONTROLS:
        if not must_fail(patch(img, a, w)):
            print("ctl %s  ACCEPTED  %s" % ("FAIL", what))
            fails += 1
        else:
            print("ctl ok        rejected: %s" % what)
            rejected += 1

    ok = fails == 0 and rejected == len(CONTROLS)
    print("RESULT: %s (%d facts/emulation groups, %d/%d controls rejected)" %
          ("PASS" if ok else "FAIL", groups, rejected, len(CONTROLS)))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
