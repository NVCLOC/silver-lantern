#!/usr/bin/env python3
"""coexist_check.py -- main-firmware facts behind docs/COEXISTENCE_ARCHITECTURE.md.

Re-derives, from Canon's EOS 30D 1.0.6 MAIN_FIRMWARE on every run, the facts that the guest
policy (runtime/sl_coexist.h) relies on, and checks the policy's constants against them:

  K1 startup     usrRoot -> 0xFF8104B0 -> 0xFF8112E4: heap [0x200000,0x800000), then
                 CreateTask("Startup", 25, 0x2000, 0xFF810F9C); the hook-free root wrapper site.
  K2 tasks       name/priority/stack of the shooting, GUI, watchdog and power tasks (static decode
                 of their CreateTask call sites).
  K3 CreateTask  [EMU] accepts priority 1..32 with a non-zero entry, else returns 3 without
                 creating; a valid call goes on to the interrupt-context check.
  K4 watchdog    [EMU] WDTResetCounterTask writes 0xAA55 to 0xC0410004, then SleepTask(1000), forever.
  K5 keys        [EMU] MPU classes 0xA0..0xBF reach the key callback 0xFF81DA68 (registered at
                 0xFF81D9F8); it stores {2, class, param} in a 101-slot ring at 0xFA20 and posts the
                 slot to MainCtrl's queue *0x2AF20 ("MainMessQueue", 100 messages); a failed
                 post asserts (MainControl.c).
  K6 MainCtrl    MainCtrl (21, 0x4000) receives from *0x2AF20 and runs types 1..5 (keys = 2)
                 through 0xFF823010.
  K7 GUI         GuiMainTask's entry receives from queue *0x2A000 (GUI.c).
  K8 power       MainCtrl type 1 dispatches MPU classes 0x50..0x62 through 0xFF822920 and
                0xFF823F74 to table 0xFF823E98; class 0x5C (TERMINATE/power switch) is
                0xFF824340, a synchronous function that returns to its caller.
  K9 no-yield    the 0x5C handler's direct body calls no SleepTask/msgQReceive; it can run to
                completion inside MainCtrl (21), so a lower-priority SL task cannot clean up
                between the switch and the power cut.
  K10 capture    capture is an event flag, not an MPU key: SCap_Power waits on
                CaptureEventFlag (0x286E0) bits 1/0xE; the capture-trigger poll reads
                0xC0220098, SleepTask(10), then sets that flag (0xFF816B98). No 0xA0..0xBF
                key does this. The poll is the only capture trigger found; that it is the
                shutter switch is inferred from function, not from a wiring trace.
  P  policy      runtime/sl_coexist.h constants equal K2/K4/K5, and SL's task priority is
                 below every shooting, GUI and watchdog task and within CreateTask's range.

Every fact has a negative control: a one-word mutation of Canon's image (or of the header)
that must make it fail. Exit status is non-zero if a fact fails or a control is accepted.

Usage: python3 tools/coexist_check.py [item1_MAIN_FIRMWARE.bin] [runtime/sl_coexist.h]
Needs unicorn 2.x and capstone 5.x. GPLv2. Part of Silver Lantern.
"""
import os, re, struct, sys
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE
from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
                               UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_CPU_ARM_946)

ROM = 0xFF810000
DATA_SRC, DATA_DST, DATA_LEN = 0xFFB58FD0, 0x1900, 0xD5F0   # cold-boot .data copy [RE] HARDWARE_MAP
CREATE_TASK, SLEEP_TASK, ASSERT = 0xFFB171C0, 0xFFB17020, 0xFFB286F4
RECV_QUEUE, POST_QUEUE = 0xFFB15800, 0xFFB15EE4
KEY_CB, KEY_SLOT, KEY_POST = 0xFF81DA68, 0xB9A4, 0xFF81B5E4
RING, RING_IDX, MAIN_Q, GUI_Q = 0xFA20, 0x1C78, 0x2AF20, 0x2A000
RING_SLOTS, MAIN_Q_DEPTH = 101, 100       # index wraps after 100; queue created with 100
WDT_REG = 0xC0410004
RET = 0x01FFF000                       # sentinel return address (mapped RAM)

# K2: CreateTask call site -> (name, priority, stack or None when computed at run time)
TASKS = {
    0xFF811328: ("Startup", 25, 0x2000),
    0xFF8114EC: ("ShootMain", 21, None),
    0xFF816A2C: ("SCap_Power", 19, None),
    0xFF816A54: ("SCap_1stCapture", 19, None),
    0xFF816A78: ("SCap_2ndCapture", 19, None),
    0xFF818ACC: ("SDev_Develop", 23, 0x2000),
    0xFF81A824: ("SRec_Cf", 25, None),
    0xFF81B3A8: ("MainCtrl", 21, 0x4000),
    0xFF82943C: ("tGraphics", 24, 0x2000),
    0xFF82ADE8: ("GuiMainTask", 24, 0x2000),
    0xFFB2A5A4: ("WDTResetCounterTask", 25, None),
    0xFFB296F4: ("PowerMgr", 32, 0x400),
}
# Header constant -> task name (policy check P)
HEADER_PRIO = {
    "SL_CX_30D_PRIO_SCAP": "SCap_1stCapture", "SL_CX_30D_PRIO_MAINCTRL": "MainCtrl",
    "SL_CX_30D_PRIO_SDEV": "SDev_Develop", "SL_CX_30D_PRIO_GUI": "GuiMainTask",
    "SL_CX_30D_PRIO_SREC": "SRec_Cf", "SL_CX_30D_PRIO_WDT": "WDTResetCounterTask",
    "SL_CX_30D_PRIO_POWERMGR": "PowerMgr",
}
MUST_OUTRANK = ("SCap_Power", "SCap_1stCapture", "SCap_2ndCapture", "ShootMain", "MainCtrl",
                "SDev_Develop", "tGraphics", "GuiMainTask", "SRec_Cf", "WDTResetCounterTask")

md = Cs(CS_ARCH_ARM, CS_MODE_ARM)


def u32(img, a):
    return struct.unpack_from("<I", img, a - ROM)[0]


def ins(img, a):
    i = next(md.disasm(img[a - ROM:a - ROM + 4], a), None)
    return (i.mnemonic + " " + i.op_str) if i else "?"


def bl_target(img, a):
    w = u32(img, a)
    if (w & 0x0E000000) != 0x0A000000:
        return None
    off = w & 0xFFFFFF
    off -= 0x1000000 if off & 0x800000 else 0
    return a + 8 + off * 4


def cstr(img, a):
    if not ROM <= a < ROM + len(img):
        return None
    o = a - ROM
    return img[o:img.find(b"\0", o, o + 64)].decode("latin1")


def call_args(img, site):
    """Static decode of r0..r3 set by mov #imm / ldr =lit in the 12 words before a call."""
    regs = {}
    for i in md.disasm(img[site - ROM - 48:site - ROM], site - 48):
        ops = i.op_str.split(", ")
        if i.mnemonic == "ldr" and "[pc, #" in i.op_str:
            regs[ops[0]] = u32(img, i.address + 8 + int(i.op_str.split("#")[1].rstrip("]"), 0))
        elif i.mnemonic == "mov" and len(ops) == 2 and ops[1].startswith("#"):
            regs[ops[0]] = int(ops[1][1:], 0)
        elif i.mnemonic in ("mov", "ldr", "add", "sub") and ops[0] in regs:
            regs.pop(ops[0])
    return regs


# ------------------------------------------------------------------ emulation
class Machine:
    """Canon's ROM, RAM with Canon's initial .data, MMIO; stubs return r0 or stop."""
    STOP = object()

    def __init__(s, img):
        s.u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        s.u.ctl_set_cpu_model(UC_CPU_ARM_946)
        s.u.mem_map(0, 0x02000000)
        s.u.mem_map(ROM, 0x00800000)
        s.u.mem_write(ROM, img)
        s.u.mem_map(0xC0000000, 0x01000000)
        s.u.mem_write(DATA_DST, img[DATA_SRC - ROM:DATA_SRC - ROM + DATA_LEN])
        s.stubs, s.seen, s.io = {}, [], []
        s.u.hook_add(UC_HOOK_CODE, s._code)
        s.u.hook_add(UC_HOOK_MEM_WRITE, s._io, begin=0xC0000000, end=0xC0FFFFFF)

    def _io(s, uc, acc, addr, size, val, ud):
        s.io.append((addr, val))

    def _code(s, uc, addr, size, ud):
        if addr == RET:
            uc.emu_stop()
            return
        f = s.stubs.get(addr)
        if f is None:
            return
        s.seen.append(addr)
        r = f(s)
        if r is Machine.STOP:
            uc.emu_stop()
            return
        uc.reg_write(UC_ARM_REG_R0, r & 0xFFFFFFFF)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    def reg(s, r):
        return s.u.reg_read(r)

    def rd(s, a):
        return struct.unpack("<I", s.u.mem_read(a, 4))[0]

    def wr(s, a, v):
        s.u.mem_write(a, struct.pack("<I", v))

    def call(s, entry, args=(), count=200000):
        for r, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
            s.u.reg_write(r, v)
        s.u.reg_write(UC_ARM_REG_SP, 0x01F00000)
        s.u.reg_write(UC_ARM_REG_LR, RET)
        s.u.emu_start(entry, 0, count=count)
        return s.reg(UC_ARM_REG_R0)


# ------------------------------------------------------------------ facts
def k1_startup(img):
    bad = []
    if bl_target(img, 0xFF810B40) != 0xFF8104B0:
        bad.append("usrRoot 0xFF810B40 does not call 0xFF8104B0")
    if ins(img, 0xFF8104B8) != "b #0xff8112e4":
        bad.append("0xFF8104B0 does not tail-call 0xFF8112E4")
    if ins(img, 0xFF8112E8) != "mov r1, #0x800000" or ins(img, 0xFF8112EC) != "mov r0, #0x200000":
        bad.append("heap bounds not [0x200000, 0x800000)")
    a = call_args(img, 0xFF811328)
    if (bl_target(img, 0xFF811328), cstr(img, a.get("r0", 0)), a.get("r1"), a.get("r2"), a.get("r3")) != \
            (CREATE_TASK, "Startup", 25, 0x2000, 0xFF810F9C):
        bad.append("Startup CreateTask args %r" % a)
    if ins(img, 0xFF811330) != "pop {pc}":
        bad.append("0xFF8112E4 does not return after creating Startup")
    return bad, "usrRoot -> 0xFF8112E4: heap [0x200000,0x800000), Startup(25, 0x2000), returns"


def k2_tasks(img):
    bad = []
    for site, (name, prio, stack) in TASKS.items():
        a = call_args(img, site)
        got = (bl_target(img, site), cstr(img, a.get("r0", 0)), a.get("r1"))
        if got != (CREATE_TASK, name, prio) or (stack is not None and a.get("r2") != stack):
            bad.append("%08x %s: got %r stack %r" % (site, name, got, a.get("r2")))
    return bad, "%d task sites decoded" % len(TASKS)


def task_prios(img):
    return {TASKS[s][0]: call_args(img, s).get("r1") for s in TASKS}


def k3_createtask(img):
    bad = []
    for prio, entry, want in ((0, 0x1000, "rej"), (33, 0x1000, "rej"), (30, 0, "rej"),
                              (1, 0x1000, "ok"), (30, 0x1000, "ok"), (32, 0x1000, "ok")):
        m = Machine(img)
        m.stubs[0xFFB21A10] = lambda m: Machine.STOP       # interrupt-context check: valid call
        r = m.call(CREATE_TASK, (0x1E00000, prio, 0x1000, entry))
        got = "ok" if 0xFFB21A10 in m.seen else ("rej" if r == 3 else "r0=%d" % r)
        if got != want:
            bad.append("prio %d entry %#x: %s, want %s" % (prio, entry, got, want))
    return bad, "priority 1..32 and entry != 0 accepted; else returns 3"


def k4_watchdog(img):
    m = Machine(img)
    log = []
    m.stubs[0xFFB17590] = lambda m: 0
    def sleep(m):
        log.append(("sleep", m.reg(UC_ARM_REG_R0)))
        return Machine.STOP if len(log) >= 6 else 0
    m.stubs[SLEEP_TASK] = sleep
    hook = m.u.hook_add(UC_HOOK_MEM_WRITE, lambda uc, acc, a, sz, v, ud: log.append(("kick", v)),
                        begin=WDT_REG, end=WDT_REG + 3)
    m.call(0xFFB2A71C)
    kicks = [x for x in log if x[0] == "kick"]
    want = [("kick", 0xAA55), ("sleep", 1000)] * 3
    bad = [] if log == want else ["sequence %r" % log]
    return bad, "%d x (0xAA55 -> 0x%08X, SleepTask(1000))" % (len(kicks), WDT_REG)


def k5_keys(img):
    bad = []
    # registration: 0xFF81D9EC loads the callback, 0xFF81D9F8 calls the slot setter
    if ins(img, 0xFF81D9EC) != "ldr r0, [pc, #0x34]" or u32(img, 0xFF81D9EC + 8 + 0x34) != KEY_CB or \
            bl_target(img, 0xFF81D9F8) != 0xFFA66B74 or u32(img, 0xFFA66B74 + 12) != KEY_SLOT:
        bad.append("key callback registration")
    # MainCtrl's queue: CreateMessageQueue("MainMessQueue", 100) -> *0x2AF20
    if (ins(img, 0xFF81B36C), cstr(img, u32(img, 0xFF81B370 + 8 + 0xC4)), bl_target(img, 0xFF81B374),
            u32(img, 0xFF81B378 + 8 + 0xC0), ins(img, 0xFF81B380)) != \
            ("mov r1, #0x64", "MainMessQueue", 0xFFB15440, MAIN_Q, "str r0, [r3]"):
        bad.append("MainMessQueue(100) creation")
    # dispatcher: every key class reaches the callback, a data class does not
    for cls in list(range(0xA0, 0xC0)) + [0x52]:
        m = Machine(img)
        m.wr(KEY_SLOT, KEY_CB)
        m.stubs[KEY_POST] = lambda m: Machine.STOP
        m.u.mem_write(0x1E00000, bytes([3, cls, 0x01]))
        m.call(0xFFA6684C, (0, 0x1E00000))
        hit = KEY_POST in m.seen and m.reg(UC_ARM_REG_R0) == 2 and m.reg(UC_ARM_REG_R1) == cls
        if hit != (cls != 0x52):
            bad.append("class %#x: key post %s" % (cls, "reached" if hit else "not reached"))
    # callback: ring slot {2, class, param}, index mod 100, post to MainCtrl's queue
    for idx, post_ret in ((7, 0), (100, 0), (7, 1)):
        m = Machine(img)
        posted = []
        for a in (0xFFB219E8, 0xFFB219F4, 0xFFB1F4C0):
            m.stubs[a] = lambda m: 0
        m.stubs[POST_QUEUE] = lambda m: (posted.append((m.reg(UC_ARM_REG_R0), m.reg(UC_ARM_REG_R1))), post_ret)[1]
        m.stubs[ASSERT] = lambda m: Machine.STOP
        m.wr(MAIN_Q, 0x00C0FFEE)
        m.wr(RING_IDX, idx)
        m.call(KEY_CB, (0xAA, 0x01))
        slot = [m.rd(RING + 12 * idx + k) for k in (0, 4, 8)]
        ok = slot == [2, 0xAA, 1] and posted == [(0x00C0FFEE, idx)] and m.rd(RING_IDX) == (idx + 1) % RING_SLOTS
        if not ok or ((ASSERT in m.seen) != bool(post_ret)):
            bad.append("idx %d post %d: slot %r posted %r next %d assert %s" %
                       (idx, post_ret, slot, posted, m.rd(RING_IDX), ASSERT in m.seen))
    return bad, "32 key classes -> 0xFF81DA68 -> ring[101] -> MainMessQueue(100); failed post asserts"


def k6_mainctrl(img):
    bad = []
    seq = {0xFF81B480: "ldr r3, [pc, #0xfc]", 0xFF81B490: "bl #0xffb15800",
           0xFF81B4C4: "sub r3, r2, #1", 0xFF81B4C8: "cmp r3, #4", 0xFF81B4D4: "bl #0xff823010"}
    for a, t in seq.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    if u32(img, 0xFF81B480 + 8 + 0xFC) != MAIN_Q or u32(img, 0xFF81B670 + 8 + 0x3C) != MAIN_Q:
        bad.append("MainCtrl receive and key post do not share queue *0x%X" % MAIN_Q)
    return bad, "MainCtrl receives *0x%X; types 1..5 (key = 2) -> 0xFF823010" % MAIN_Q


def k7_gui(img):
    bad = []
    a = call_args(img, 0xFF82ADE8)
    if a.get("r3") != 0xFF8245D8:
        bad.append("GuiMainTask entry %r" % a.get("r3"))
    if u32(img, 0xFF8245F0 + 8 + 0x1D4) != GUI_Q or bl_target(img, 0xFF824600) != RECV_QUEUE:
        bad.append("GuiMainTask does not receive from *0x%X" % GUI_Q)
    if cstr(img, u32(img, 0xFF824614 + 8 + 0x1B8)) != "../GUI/GUI.c":
        bad.append("source path")
    return bad, "GuiMainTask 0xFF8245D8 receives from *0x%X (GUI.c)" % GUI_Q


def k8_power(img):
    bad = []
    # MainCtrl type 1 (0xFF822C10) dispatches class 0x50..0x62 through 0xFF822920.
    if bl_target(img, 0xFF823040) != 0xFF822C10:
        bad.append("MainCtrl type 1 is not 0xFF822C10")
    if bl_target(img, 0xFF822DC8) != 0xFF822920:
        bad.append("type 1 does not call the class dispatcher 0xFF822920")
    if ins(img, 0xFF822938) != "sub r3, r2, #0x50" or ins(img, 0xFF822940) != "cmp r3, #0x12":
        bad.append("class window is not 0x50..0x62")
    if bl_target(img, 0xFF822950) != 0xFF823F74:
        bad.append("class window does not call 0xFF823F74")
    # The second dispatcher indexes table 0xFF823E98 by class - 0x50.
    if ins(img, 0xFF823F8C) != "ldr r1, [pc, #0x34]" or u32(img, 0xFF823FC8) != 0xFF823E98:
        bad.append("power table literal is not 0xFF823E98")
    if ins(img, 0xFF823FAC) != "sub r5, r5, #0x50" or ins(img, 0xFF823FB8) != "ldr pc, [r4, r5, lsl #2]":
        bad.append("power table index is not class - 0x50")
    if u32(img, 0xFF823E98 + (0x5C - 0x50) * 4) != 0xFF824340:
        bad.append("class 0x5C does not map to 0xFF824340")
    # The handler is a normal function; it returns.
    if ins(img, 0xFF824340) != "push {r4, r5, lr}" or ins(img, 0xFF8243D0) != "pop {r4, r5, pc}":
        bad.append("0x5C handler shape")
    return bad, "MPU 0x5C -> MainCtrl type 1 -> 0xFF822920 -> 0xFF823F74 -> 0xFF824340"


def k9_power_no_yield(img):
    bad = []
    blocking = {SLEEP_TASK: "SleepTask", RECV_QUEUE: "msgQReceive", 0xFFB15AAC: "msgQReceive2"}
    for a in range(0xFF824340, 0xFF8243D4, 4):
        w = u32(img, a)
        if (w & 0x0E000000) != 0x0A000000:
            continue
        off = w & 0xFFFFFF
        off -= 0x1000000 if off & 0x800000 else 0
        t = a + 8 + off * 4
        if t in blocking:
            bad.append("%08x calls %s (%08x) in the 0x5C body" % (a, blocking[t], t))
    if ins(img, 0xFF8243D4) != "mov pc, lr":
        bad.append("0x5C handler does not return at 0xFF8243D4")
    return bad, "0x5C direct body: no SleepTask/msgQReceive; returns to MainCtrl"


def k10_capture(img):
    bad = []
    # CaptureEventFlag: created at 0xFF816A04, stored at 0x286E0.
    if ins(img, 0xFF816A04) != "ldr r0, [pc, #0x90]" or u32(img, 0xFF816A9C) != 0xFF816940:
        bad.append("CaptureEventFlag literal")
    if cstr(img, 0xFF816940) != "CaptureEventFlag" or bl_target(img, 0xFF816A08) != 0xFFB149D0:
        bad.append("CaptureEventFlag is not created by 0xFFB149D0")
    if u32(img, 0xFF816AA0) != 0x286E0:
        bad.append("CaptureEventFlag global is not 0x286E0")
    # SCap_Power: CreateTask("SCap_Power", 19, 0, 0xFF8164B0, ...)
    if bl_target(img, 0xFF816A2C) != CREATE_TASK or ins(img, 0xFF816A18) != "mov r1, #0x13" or \
            u32(img, 0xFF816AA4) != 0xFF8164B0 or cstr(img, u32(img, 0xFF816AA8)) != "SCap_Power":
        bad.append("SCap_Power CreateTask args")
    # SCap_Power waits on the event flag: bit 1, then 0xE.
    if ins(img, 0xFF8164D0) != "ldr r4, [pc, #0x48]" or u32(img, 0xFF816520) != 0x286E0:
        bad.append("SCap_Power event-flag literal")
    if ins(img, 0xFF8164D8) != "mov r1, #1" or bl_target(img, 0xFF8164E4) != 0xFFB14F94 or \
            ins(img, 0xFF8164F8) != "mov r1, #0xe" or bl_target(img, 0xFF816504) != 0xFFB14F94:
        bad.append("SCap_Power does not wait on bits 1/0xE")
    # The shutter poll: 0xC0220098, SleepTask(10), then 0xFF816B98 sets the flag.
    if ins(img, 0xFF822138) != "mov r4, #0x98" or ins(img, 0xFF82213C) != "add r4, r4, #0xc0000000" or \
            ins(img, 0xFF822140) != "add r4, r4, #0x220000" or ins(img, 0xFF822144) != "tst r3, #0x200":
        bad.append("shutter poll is not 0xC0220098 bit 0x200")
    if ins(img, 0xFF822154) != "mov r0, #0xa" or bl_target(img, 0xFF822158) != SLEEP_TASK or \
            bl_target(img, 0xFF822164) != 0xFF816B98:
        bad.append("shutter poll does not SleepTask(10) then set the capture flag")
    # The key callback does not reach the shutter poll.
    for a in range(0xFF81DA68, 0xFF81DB40, 4):
        w = u32(img, a)
        if (w & 0x0E000000) == 0x0A000000:
            off = w & 0xFFFFFF
            off -= 0x1000000 if off & 0x800000 else 0
            if a + 8 + off * 4 == 0xFF822100:
                bad.append("key callback reaches the shutter poll")
    return bad, "capture: CaptureEventFlag 0x286E0 (bits 1/0xE); trigger poll 0xC0220098 -> SleepTask(10) -> 0xFF816B98; not a key"


def header_consts(text):
    return {k: int(v, 0) for k, v in re.findall(r"#define\s+(SL_CX_\w+)\s+\(?(0x[0-9A-Fa-f]+|\d+)", text)}


def p_policy(img, header):
    bad = []
    c = header_consts(header)
    prios = task_prios(img)
    for k, name in HEADER_PRIO.items():
        if c.get(k) != prios[name]:
            bad.append("%s = %r, ROM %s = %r" % (k, c.get(k), name, prios[name]))
    sl = c.get("SL_CX_TASK_PRIO", 0)
    top = max(prios[n] for n in MUST_OUTRANK)
    if not top < sl <= 32:
        bad.append("SL_CX_TASK_PRIO %d not in (%d, 32]" % (sl, top))
    if c.get("SL_CX_30D_MAINCTRL_QUEUE") != MAIN_Q_DEPTH or c.get("SL_CX_30D_WDT_PERIOD_MS") != 1000:
        bad.append("queue/watchdog constants %r %r" % (c.get("SL_CX_30D_MAINCTRL_QUEUE"),
                                                       c.get("SL_CX_30D_WDT_PERIOD_MS")))
    return bad, "header matches ROM; SL priority %d below Canon's lowest required (%d)" % (sl, top)


FACTS = [("K1", k1_startup), ("K2", k2_tasks), ("K3", k3_createtask), ("K4", k4_watchdog),
         ("K5", k5_keys), ("K6", k6_mainctrl), ("K7", k7_gui), ("K8", k8_power),
         ("K9", k9_power_no_yield), ("K10", k10_capture)]


def bl_word(addr, target):
    off = (target - (addr + 8)) >> 2
    return (0xEB000000 | (off & 0xFFFFFF)) & 0xFFFFFFFF


def patch(img, a, fn):
    b = bytearray(img)
    struct.pack_into("<I", b, a - ROM, fn(u32(img, a)) & 0xFFFFFFFF)
    return bytes(b)


AL = lambda w: (w & 0x0FFFFFFF) | 0xE0000000
CONTROLS = [   # (fact, what, address, word mutation)
    ("K1", "Startup priority 25 -> 24", 0xFF811314, lambda w: w ^ 1),
    ("K2", "WDTResetCounterTask call site moved", 0xFFB2A5A4, lambda w: w + 1),
    ("K3", "priority bound 0x1f -> 0x3f", 0xFFB171E4, lambda w: (w & ~0xFF) | 0x3F),
    ("K4", "watchdog value 0xAA55 -> 0xAA54", 0xFFB2A70C, lambda w: w ^ 1),
    ("K4", "SleepTask(1000) -> SleepTask(1004)", 0xFFB2A748, lambda w: w | 1),
    ("K5", "key ring type 2 -> 3", 0xFF81DA70, lambda w: w ^ 1),
    ("K5", "failed key post no longer asserts", 0xFF81B690, AL),
    ("K5", "MainMessQueue depth 100 -> 101", 0xFF81B36C, lambda w: w ^ 1),
    ("K6", "MainCtrl type range 1..5 -> 1..6", 0xFF81B4C8, lambda w: w ^ 1),
    ("K7", "GuiMainTask queue literal", 0xFF8245F0 + 8 + 0x1D4, lambda w: w + 4),
    ("K8", "power table entry 0x5C moved", 0xFF823E98 + (0x5C - 0x50) * 4, lambda w: w + 4),
    ("K8", "power class window 0x50..0x62 -> 0x50..0x61", 0xFF822940, lambda w: w ^ 1),
    ("K9", "0x5C handler yields in SleepTask", 0xFF824348, lambda w: bl_word(0xFF824348, SLEEP_TASK)),
    ("K9", "0x5C handler no longer returns", 0xFF8243D4, lambda w: w ^ 1),
    ("K10", "CaptureEventFlag literal moved", 0xFF816A9C, lambda w: w + 4),
    ("K10", "shutter poll register 0x98 -> 0x99", 0xFF822138, lambda w: w ^ 1),
    ("K10", "shutter poll skips the flag set", 0xFF822164, lambda w: w ^ 1),
]
HEADER_CONTROLS = [
    ("SL above the watchdog task", lambda t: re.sub(r"(#define\s+SL_CX_TASK_PRIO\s+)\d+", r"\g<1>20", t)),
    ("header GUI priority wrong", lambda t: re.sub(r"(#define\s+SL_CX_30D_PRIO_GUI\s+)\d+", r"\g<1>23", t)),
]


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    rom_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        here, "..", "artifacts", "recovered_scratchpad", "fw_dl", "30d106", "item1_MAIN_FIRMWARE.bin")
    hdr_path = sys.argv[2] if len(sys.argv) > 2 else os.path.join(here, "..", "runtime", "sl_coexist.h")
    if not os.path.exists(rom_path):
        print("SKIP: MAIN_FIRMWARE.bin not present (git-ignored)")
        return 0
    img = open(rom_path, "rb").read()
    header = open(hdr_path).read()
    fails = 0
    for name, fn in FACTS:
        bad, note = fn(img)
        print("%-3s %s  %s" % (name, "ok  " if not bad else "FAIL", note))
        for b in bad:
            print("      " + b)
        fails += bool(bad)
    bad, note = p_policy(img, header)
    print("P   %s  %s" % ("ok  " if not bad else "FAIL", note))
    for b in bad:
        print("      " + b)
    fails += bool(bad)
    print("Canon task priorities (VxWorks: lower number runs first):")
    for n, p in sorted(task_prios(img).items(), key=lambda x: x[1]):
        print("      %3d  %s" % (p, n))
    rejected = 0
    facts = dict(FACTS)
    for fact, what, a, fn in CONTROLS:
        bad, _ = facts[fact](patch(img, a, fn))
        print("ctl %-3s %s  %s" % (fact, "rejected" if bad else "ACCEPTED", what))
        rejected += bool(bad)
    for what, fn in HEADER_CONTROLS:
        mutated = fn(header)
        bad, _ = p_policy(img, mutated) if mutated != header else (["sub did not apply"], "")
        print("ctl P   %s  %s" % ("rejected" if bad and mutated != header else "ACCEPTED", what))
        rejected += bool(bad) and mutated != header
    total = len(CONTROLS) + len(HEADER_CONTROLS)
    ok = fails == 0 and rejected == total
    print("RESULT: %s (%d/%d facts, %d/%d controls rejected)" %
          ("PASS" if ok else "FAIL", len(FACTS) + 1 - fails, len(FACTS) + 1, rejected, total))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
