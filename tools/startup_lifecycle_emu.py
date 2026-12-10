#!/usr/bin/env python3
"""startup_lifecycle_emu.py -- normal-startup lifecycle against Canon's real 1.0.6 code.

This is not a scheduler model and not a mock: every address below is executed by Unicorn
from Canon's decrypted MAIN_FIRMWARE, and the payload under test is the real built ARM image.

What runs:
  1. the payload's entry, relocation loop and integrity gate (payload/startup, built by
     payload/startup/build.sh) at the FIR-observed load layout: file at 0x00800000, code at
     0x00800030;
  2. the payload copies Canon's real usrInit into RAM, applies exactly its two documented
     changes, and reaches kernelInit with memPoolEnd = 0x0017E000 (the 8 KB reserve);
  3. Canon's real usrRoot runs to its first-task site (0xFF810B40 -> 0xFF8112E4), and Canon's
     own instructions call CreateTask("Startup", 25, 0x2000, 0xFF810F9C);
  4. the payload creates "SilverLantern" at priority 30 with a 0x1000 stack;
  5. Canon's real Startup body runs to its shooting-task wrappers and Canon's own
     instructions call CreateTask("ShootMain", 21, ...) and CreateTask("MainCtrl", 21, ...);
  6. the SL task runs one real policy step and makes no platform call in WAIT_CANON;
  7. the root routine reads CreateTask's result as Canon does (the task object on success, an
     odd code 3/5 on failure; the convention is re-derived from the ROM), signals once or twice
     through Canon's own CF-lamp routines, never runs SL code in the priority-0 root task, and
     leaves a lamp that Canon holds lit (docs/NATIVE_STARTUP_REVIEW_30D.md).

Deliberately stubbed (and named in the output): driver/library init inside usrInit,
usrRoot and Startup, VxWorks kernelInit's scheduler body, CreateTask's scheduler tail (the
intercept returns an even object pointer, as Canon's success path does), and the imaging
runtime behind sl_rt_*. No timing is claimed. A failing check or an accepted control exits
non-zero.

Usage:
  python3 tools/startup_lifecycle_emu.py \
      --rom artifacts/.../item1_MAIN_FIRMWARE.bin \
      --payload /tmp/sl_startup/sl_startup.bin \
      --symbols /tmp/sl_startup/sl_startup.syms

Requires unicorn 2.x and capstone 5.x. GPLv2. Part of Silver Lantern.
"""
import argparse
import os
import struct
import sys

from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
from unicorn import (Uc, UcError, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE,
                     UC_HOOK_MEM_WRITE)
from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                               UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR,
                               UC_ARM_REG_PC, UC_CPU_ARM_946)

ROM        = 0xFF810000
RET        = 0x01FFF000
LOAD_BASE  = 0x00800030          # FIR layout observed on this body (0x800000 + 0x30 header)
DATA_SRC, DATA_DST, DATA_LEN = 0xFFB58FD0, 0x1900, 0xD5F0
DMA_COPY   = 0xFF8100BC
CREATE_TASK = 0xFFB171C0
MSLEEP      = 0xFFB21D50
KERNEL_INIT = 0xFFB3B104
USRROOT     = 0xFF810A10
PRE_TASK    = 0xFF8112E4
STARTUP     = 0xFF810F9C
SHOOT_WRAP  = 0xFF811460
MAINCTRL_WRAP = 0xFF81B308
SYS_MEM_TOP = 0xFF8103A0
TASK_ACCEPT = 0xFFB21A10

SYS_MEM_TOP_VALUE = 0x00180000
RESERVE_END = 0x0017E000
POOL_START  = 0x0002CE70
STARTUP_ENTRY = 0xFF810F9C
WAIT_CANON = 0

# CreateTask's results (RESEARCH.md §4t): odd codes on failure, the new task object on success.
# The intercept returns an even object pointer in Canon's pool, as the success path does.
CREATE_RESULT_WORDS = {0xFFB171F8: 0xE3A00003,   # mov r0, #3    bad priority or entry
                       0xFFB17258: 0xE2505000,   # subs r5, r0, #0   the 0x68-byte task object
                       0xFFB1725C: 0x03A00005,   # moveq r0, #5  no object
                       0xFFB17320: 0xE3A00005,   # mov r0, #5    not started
                       0xFFB17380: 0xE1A00005}   # mov r0, r5    success: the object
CANON_TASK_HANDLE = 0x0003F2A8
CREATE_FAILED = 5
# Canon's CF-lamp routines and their hold word (HARDWARE_MAP.md; payload/runtime/rom30d.h)
CF_LAMP, LAMP_HOLD = 0xC02200A0, 0x0000D254
LAMP_ON, LAMP_OFF = 0xFFACD70C, 0xFFACD6D0
LAMP_OFF_HOLD_TEST = 0xFFACD6F4                     # cmp r2, #0: off only while unheld

md = Cs(CS_ARCH_ARM, CS_MODE_ARM)


def bl_targets(img, lo, hi):
    """Targets of every bl/blx in [lo, hi), decoded from the original image."""
    out = set()
    for i in md.disasm(img[lo - ROM:hi - ROM], lo):
        if i.mnemonic in ("bl", "blx") and i.op_str.startswith("#0x"):
            out.add(int(i.op_str[1:], 16))
    return out


def read_syms(path):
    syms = {}
    with open(path) as f:
        for line in f:
            p = line.split()
            if len(p) >= 3:
                try:
                    syms[p[2]] = int(p[0], 16)
                except ValueError:
                    pass
    return syms


class Machine:
    """Canon 1.0.6 RAM/ROM/MMIO plus optional payload at the FIR load address."""

    def __init__(self, img, payload=None, load=LOAD_BASE):
        self.img = img
        self.u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        self.u.ctl_set_cpu_model(UC_CPU_ARM_946)
        self.u.mem_map(0, 0x02000000)
        self.u.mem_map(ROM, 0x00800000)
        self.u.mem_write(ROM, img)
        self.u.mem_map(0xC0000000, 0x01000000)
        self.u.mem_write(DATA_DST, img[DATA_SRC - ROM:DATA_SRC - ROM + DATA_LEN])
        if payload is not None:
            self.u.mem_write(load, payload)
        self.stubs = set()
        self.stop_at = set()
        self.calls = []
        self.msleeps = []
        self.io_writes = []
        self.rom_writes = []
        self.kernel = None
        self.refused = False
        self.refuse = None
        self.stop_on_msleep = False
        self.stop_after_calls = None
        self.stopped_at = None
        self.intercept_create = True
        self.create_rc = CANON_TASK_HANDLE  # what the CreateTask intercept returns
        self.hold_at_create = False         # Canon holds the lit CF lamp when SL signals
        self.watch = set()                  # addresses whose execution is recorded
        self.entered = set()
        self.returned = False               # the run reached the RET sentinel
        self.code_hook = self.u.hook_add(UC_HOOK_CODE, self._code)
        self.u.hook_add(UC_HOOK_MEM_WRITE, self._write)

    def _write(self, uc, acc, addr, size, val, ud):
        if addr >= 0xF0000000 or ROM <= addr < ROM + 0x00800000:
            self.rom_writes.append((addr, size, val))
        elif 0xC0000000 <= addr < 0xC1000000:
            self.io_writes.append((addr, val))

    def _code(self, uc, addr, size, ud):
        if addr == RET:
            self.returned = True
            uc.emu_stop()
            return
        if addr in self.watch:
            self.entered.add(addr)
        if addr in self.stop_at:
            self.stopped_at = addr
            uc.emu_stop()
            return
        if self.refuse is not None and addr == self.refuse:
            self.refused = True
            uc.emu_stop()
            return
        w = int.from_bytes(uc.mem_read(addr, 4), "little")
        if (w & 0x0F000F10) == 0x0E000F10:          # CP15: no architectural effect here
            uc.reg_write(UC_ARM_REG_PC, addr + 4)
            return
        if addr == SYS_MEM_TOP:
            uc.reg_write(UC_ARM_REG_R0, SYS_MEM_TOP_VALUE)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            return
        if addr == DMA_COPY:
            s = uc.reg_read(UC_ARM_REG_R0)
            d = uc.reg_read(UC_ARM_REG_R1)
            n = uc.reg_read(UC_ARM_REG_R2) * 4
            uc.mem_write(d, bytes(uc.mem_read(s, n)))
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            return
        if addr == KERNEL_INIT:
            root = uc.reg_read(UC_ARM_REG_R0)
            start = uc.reg_read(UC_ARM_REG_R2)
            end = uc.reg_read(UC_ARM_REG_R3)
            self.kernel = (root, start, end, uc.reg_read(UC_ARM_REG_R1))
            # kernelInit calls rootRtn(memPoolStart, memPoolEnd - memPoolStart).
            uc.reg_write(UC_ARM_REG_R0, start)
            uc.reg_write(UC_ARM_REG_R1, end - start)
            uc.reg_write(UC_ARM_REG_SP, 0x01F00000)
            uc.reg_write(UC_ARM_REG_LR, RET)
            uc.reg_write(UC_ARM_REG_PC, root)
            return
        if addr == CREATE_TASK and self.intercept_create:
            self.calls.append((self.cstr(uc.reg_read(UC_ARM_REG_R0)),
                               uc.reg_read(UC_ARM_REG_R1),
                               uc.reg_read(UC_ARM_REG_R2),
                               uc.reg_read(UC_ARM_REG_R3)))
            rc = self.create_rc if self.calls[-1][0] == "SilverLantern" else CANON_TASK_HANDLE
            uc.reg_write(UC_ARM_REG_R0, rc)
            if self.hold_at_create:                 # a Canon card access holds the lamp lit
                uc.mem_write(LAMP_HOLD, struct.pack("<I", 1))
                lamp = struct.unpack("<I", uc.mem_read(CF_LAMP, 4))[0]
                uc.mem_write(CF_LAMP, struct.pack("<I", lamp | 2))
            if self.stop_after_calls and len(self.calls) >= self.stop_after_calls:
                uc.emu_stop()
                return
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            return
        if addr == MSLEEP:
            self.msleeps.append(uc.reg_read(UC_ARM_REG_R0))
            if self.stop_on_msleep:
                uc.emu_stop()
                return
            uc.reg_write(UC_ARM_REG_R0, 0)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            return
        if addr in self.stubs:
            uc.reg_write(UC_ARM_REG_R0, 0)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            return

    def cstr(self, a):
        try:
            b = bytes(self.u.mem_read(a, 64))
        except UcError:
            return "0x%08x" % a
        e = b.find(b"\0")
        return b[:e if e >= 0 else 64].decode("latin1")

    def rd(self, a):
        return struct.unpack("<I", self.u.mem_read(a, 4))[0]

    def run(self, pc, args=(), sp=0x01F00000, count=4000000):
        for r, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
            self.u.reg_write(r, v)
        self.u.reg_write(UC_ARM_REG_SP, sp)
        self.u.reg_write(UC_ARM_REG_LR, RET)
        try:
            self.u.emu_start(pc, 0, count=count)
        except UcError as e:
            return "uc-error: %s at 0x%08x" % (e, self.u.reg_read(UC_ARM_REG_PC))
        return None


# --------------------------------------------------------------------------- scenarios
def payload_trace(img, payload, syms, load=LOAD_BASE, create_rc=CANON_TASK_HANDLE, hold=False):
    """Run the payload from its load address through the first-task creation and the root
    routine's return. create_rc is CreateTask's result; hold makes Canon hold the lit lamp."""
    m = Machine(img, payload, load)
    m.create_rc = create_rc
    m.hold_at_create = hold
    m.watch = {syms["sl_task"]} if "sl_task" in syms else set()
    m.refuse = syms.get("refuse")
    m.stubs |= bl_targets(img, USRROOT, 0xFF810B40)
    m.stubs |= bl_targets(img, PRE_TASK, 0xFF811328)
    m.stubs |= bl_targets(img, 0xFF810B6C, 0xFF810C64) - {SYS_MEM_TOP, KERNEL_INIT}
    m.stubs.discard(KERNEL_INIT)
    m.stubs.discard(USRROOT)
    err = m.run(load)
    return m, err


def startup_trace(img, m=None):
    """Run Canon's real Startup body up to the two shooting-task CreateTask calls.

    When m is given, it is the machine that already ran the payload; the Startup body then
    executes against the post-payload RAM, which is the stronger stock-preservation check.
    """
    if m is None:
        m = Machine(img)
    m.stop_after_calls = 2
    m.calls = []
    m.msleeps = []
    m.stubs |= bl_targets(img, STARTUP, 0xFF8110C8) - {SHOOT_WRAP, MAINCTRL_WRAP}
    m.stubs |= bl_targets(img, SHOOT_WRAP, 0xFF81151C) - {CREATE_TASK}
    m.stubs |= bl_targets(img, MAINCTRL_WRAP, 0xFF81B3C0) - {CREATE_TASK}
    err = m.run(STARTUP)
    return m, err


def sl_task_step(img, payload, syms, load=LOAD_BASE):
    """Run one real SL task step after the payload's own cold-start replay."""
    m, err = payload_trace(img, payload, syms, load)
    if err or m.refused:
        return m, err
    m.stop_on_msleep = True
    m.msleeps = []
    err = m.run(syms["sl_task"])
    return m, err


def createtask_convention(img):
    """CreateTask's result words, and the callers that test bit 0 of it (Canon's own check)."""
    words_ok = all(struct.unpack_from("<I", img, a - ROM)[0] == w for a, w in CREATE_RESULT_WORDS.items())
    bit0 = 0
    for o in range(0, len(img) - 16, 4):
        w = struct.unpack_from("<I", img, o)[0]
        if (w & 0x0F000000) != 0x0B000000 or (w >> 28) == 0xF:
            continue
        off = w & 0xFFFFFF
        off -= 0x1000000 if off & 0x800000 else 0
        if ROM + o + 8 + 4 * off != CREATE_TASK:
            continue
        regs = {0}                               # r0 and the registers it is copied to
        for k in range(1, 4):
            x = struct.unpack_from("<I", img, o + 4 * k)[0]
            if (x & 0x0FFF0FF0) == 0x01A00000 and (x & 15) in regs:      # mov rd, rm
                regs.add((x >> 12) & 15)
            elif ((x & 0x0FF0F000) == 0x03100000 or (x & 0x0FE00000) == 0x02000000) \
                    and (x & 0xFFF) == 1 and ((x >> 16) & 15) in regs:      # tst/and(s) rn, #1
                bit0 += 1
                break
    return words_ok, bit0


def lamp_edges(writes):
    """Number of off->on transitions of bit 1 in a sequence of CF-lamp register writes."""
    prev, n = 0, 0
    for v in writes:
        if v & 2 and not prev & 2:
            n += 1
        prev = v
    return n


def root_signal(img, payload, syms, load, create_rc, hold=False):
    """(blinks, sl_task entered by the root task, root returned, lamp lit at the end, error)."""
    m, err = payload_trace(img, payload, syms, load, create_rc, hold)
    lamp = [v for a, v in m.io_writes if a == CF_LAMP]
    lit = bool(m.rd(CF_LAMP) & 2)
    return lamp_edges(lamp), bool(m.entered), m.returned, lit, err or ("refused" if m.refused else None)


def createtask_accepts(img, prio, entry):
    """Execute Canon's real CreateTask far enough to observe its bounds check."""
    m = Machine(img)
    m.stop_at = {TASK_ACCEPT}
    m.intercept_create = False       # we are entering CreateTask itself, not a caller
    m.run(CREATE_TASK, (0x1E00000, prio, 0x1000, entry), count=20000)
    return m.stopped_at == TASK_ACCEPT


# --------------------------------------------------------------------------- checks
class Result:
    def __init__(self):
        self.fails = []
        self.notes = []

    def check(self, name, ok, detail=""):
        self.notes.append(("%-26s %s  %s" % (name, "ok  " if ok else "FAIL", detail)).rstrip())
        if not ok:
            self.fails.append(name)
        return ok


def evaluate(img, payload, syms, res, verbose=True, load=LOAD_BASE, create_rc=CANON_TASK_HANDLE):
    m, err = payload_trace(img, payload, syms, load, create_rc)
    trace = m.calls
    sl = syms.get("sl_task", 0)
    want = [("Startup", 25, 0x2000, STARTUP_ENTRY), ("SilverLantern", 30, 0x1000, sl)]

    res.check("payload-entry", err is None and not m.refused, err or "relocation completed")
    k = m.kernel
    res.check("kernel-reserve", k is not None and k[0] == syms.get("sl_root", -1)
              and k[1] == POOL_START and k[2] == RESERVE_END,
              "root=%s pool=[0x%x,0x%x)" % (hex(k[0]) if k else "?", k[1] if k else 0,
                                             k[2] if k else 0))
    res.check("canon-startup-task", len(trace) >= 1 and trace[0] == want[0],
              "first CreateTask = %r" % ((trace[0] if trace else None),))
    res.check("sl-task", len(trace) >= 2 and trace[1] == want[1],
              "second CreateTask = %r" % ((trace[1] if len(trace) > 1 else None),))
    res.check("sl-below-shooting", len(trace) >= 2 and trace[0][1] < trace[1][1] <= 32,
              "SL priority %s runs after Startup %s" % (
                  trace[1][1] if len(trace) > 1 else "?", trace[0][1] if trace else "?"))
    res.check("payload-no-rom-write", not m.rom_writes,
              "%d writes to ROM/flash" % len(m.rom_writes))
    res.check("createtask-accepts-sl", sl != 0 and createtask_accepts(img, 30, sl),
              "real CreateTask accepts prio 30, entry 0x%08x" % sl)
    res.check("createtask-rejects-bad", not createtask_accepts(img, 0, sl)
              and not createtask_accepts(img, 33, sl) and not createtask_accepts(img, 30, 0),
              "real CreateTask rejects prio 0/33 and entry 0")

    # The root routine against CreateTask's real result convention and Canon's lamp protocol.
    words_ok, bit0 = createtask_convention(img)
    res.check("createtask-result", words_ok and bit0 >= 5,
              "returns 3/5 (odd) on failure, the task object (r5) on success; %d callers test bit 0"
              % bit0)
    blinks = lamp_edges([v for a, v in m.io_writes if a == CF_LAMP])
    in_root, returned = bool(m.entered), m.returned
    res.check("root-created", err is None and not m.refused and blinks == 1 and not in_root and returned,
              "CreateTask -> 0x%X: %d blink(s), sl_task %s in the root task, root %s" % (
                  create_rc, blinks, "RUN" if in_root else "not run",
                  "returned" if returned else "did NOT return"))
    blinks, in_root, returned, _, rerr = root_signal(img, payload, syms, load, CREATE_FAILED)
    res.check("root-not-created", rerr is None and blinks == 2 and not in_root and returned,
              "CreateTask -> %d: %d blink(s), sl_task %s in the root task, root %s" % (
                  CREATE_FAILED, blinks, "RUN" if in_root else "not run",
                  "returned" if returned else "did NOT return"))
    _, in_root, returned, lit, rerr = root_signal(img, payload, syms, load, create_rc, hold=True)
    res.check("root-honours-hold", rerr is None and lit and not in_root and returned,
              "Canon holds the lit lamp ([0x%X] = 1) while SL signals: lamp %s at the end" % (
                  LAMP_HOLD, "lit" if lit else "DARK"))

    # Stock Startup body: same two shooting tasks, before and after the payload ran.
    base, berr = startup_trace(img)
    guest, gerr = startup_trace(img, m)
    want_shoot = [("ShootMain", 21, 0x0), ("MainCtrl", 21, 0x4000)]
    got = [(c[0], c[1], c[2]) for c in base.calls]
    res.check("stock-shooting-tasks", berr is None and gerr is None and got == want_shoot,
              "Startup body CreateTask trace = %r" % (got,))
    res.check("stock-after-payload", got == [(c[0], c[1], c[2]) for c in guest.calls],
              "same trace against post-payload RAM")

    # One real policy step: WAIT_CANON, no platform call, 100 ms delay.
    sm, serr = sl_task_step(img, payload, syms, load)
    pf_calls = sm.rd(syms["sl_start_pf_calls"]) if "sl_start_pf_calls" in syms else -1
    state = sm.rd(syms["sl_start_state"]) if "sl_start_state" in syms else -1
    delay = sm.rd(syms["sl_start_last_delay"]) if "sl_start_last_delay" in syms else -2
    res.check("sl-wait-canon", serr is None and state == WAIT_CANON,
              "state=%d (WAIT_CANON=0)" % state)
    res.check("sl-no-platform-call", pf_calls == 0,
              "%d platform calls before CANON_READY" % pf_calls)
    probe = syms.get("sl_start_probe_platform")
    live = False
    if probe and "sl_start_pf_calls" in syms:
        before = sm.rd(syms["sl_start_pf_calls"])
        perr = sm.run(probe)
        live = perr is None and sm.rd(syms["sl_start_pf_calls"]) == before + 1
    res.check("pf-counter-live", live, "probe moves the platform-call counter by one")
    res.check("sl-idle-delay", delay == 100 and sm.msleeps[:1] == [100],
              "first step returns %d ms, slept %r" % (delay, sm.msleeps[:1]))

    if verbose:
        for n in res.notes:
            print(n)
    return m, sm


# --------------------------------------------------------------------------- controls
def patch_u32(data, addr, base, value):
    b = bytearray(data)
    struct.pack_into("<I", b, addr - base, value)
    return bytes(b)


def patch_bytes(data, old, new):
    i = data.find(old)
    if i < 0:
        return None
    return data[:i] + new + data[i + len(old):]


def root_controls(img, payload, load):
    """Controls for the root-routine checks: (name, rom, payload, load, note, harness)."""
    return [
        ("createtask-returns-0", img, payload, load,
         "the pre-review intercept (CreateTask -> 0) must not read as a created task",
         {"create_rc": 0}),
        ("rom-lamp-ignores-hold", patch_u32(img, LAMP_OFF_HOLD_TEST, ROM, 0xE1500000), payload, load,
         "Canon's lamp-off made to ignore its hold: the held lamp must be seen going dark", {}),
    ]


def control(img, payload, syms, load=LOAD_BASE, **harness):
    """A control is rejected when at least one positive check fails."""
    res = Result()
    try:
        evaluate(img, payload, syms, res, verbose=False, load=load, **harness)
        return bool(res.fails), res.fails[:3]
    except Exception as e:                     # a crash is a rejection, not a pass
        return True, ["exception: %s" % e]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rom", default=os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "artifacts",
        "recovered_scratchpad", "fw_dl", "30d106", "item1_MAIN_FIRMWARE.bin"))
    ap.add_argument("--payload", default="/tmp/sl_startup/sl_startup.bin")
    ap.add_argument("--symbols", default="/tmp/sl_startup/sl_startup.syms")
    ap.add_argument("--load-base", type=lambda s: int(s, 0), default=LOAD_BASE,
                    help="address of the first payload byte (default: the FIR layout 0x800030)")
    args = ap.parse_args()

    for p in (args.rom, args.payload, args.symbols):
        if not os.path.exists(p):
            print("SKIP: %s not present" % p)
            return 2
    img = open(args.rom, "rb").read()
    payload = open(args.payload, "rb").read()
    syms = read_syms(args.symbols)
    for need in ("sl_task", "sl_root", "sl_start_pf_calls", "sl_start_state",
                 "sl_start_last_delay"):
        if need not in syms:
            print("FAIL: symbol %s missing from %s" % (need, args.symbols))
            return 1

    print("input: MAIN_FIRMWARE %d B, payload %d B, load 0x%08x" %
          (len(img), len(payload), args.load_base))
    res = Result()
    evaluate(img, payload, syms, res, verbose=True, load=args.load_base)
    positive = not res.fails

    rejected = 0
    total = 0
    pending = []

    # 1. SL priority 30 -> 20 (the payload's own mov r1, #0x1e).
    mp = patch_bytes(payload, b"\x1e\x10\xa0\xe3", b"\x14\x10\xa0\xe3")
    pending.append(("sl-priority-20", img, mp, args.load_base,
                    "SL at 20 would outrank MainCtrl"))
    # 2. Canon's Startup priority 25 -> 24 in the ROM the payload executes.
    pending.append(("rom-startup-prio-24", patch_u32(img, 0xFF811314, ROM, 0xE3A01018),
                    payload, args.load_base, "Startup priority word mutated"))
    # 3. Corrupt the usrInit root literal: the payload's gate must refuse.
    pending.append(("rom-root-literal", patch_u32(img, 0xFF810C60, ROM, 0xFF810A14),
                    payload, args.load_base, "payload integrity gate must refuse"))
    # 4. Remove the 8 KB reserve: sub r3,r0,#0x2000 -> mov r3,r0.
    pending.append(("no-8k-reserve", img,
                    patch_bytes(payload, b"\x02\x3a\x40\xe2", b"\x00\x30\xa0\xe1"),
                    args.load_base, "SL image would sit inside the VxWorks pool"))
    # 5. Give SL's task a different name: the recorded task set must notice.
    pending.append(("sl-name-wrong", img,
                    patch_bytes(payload, b"SilverLantern\0", b"SilverLanterN\0"),
                    args.load_base, "SL task name mutated"))
    # 6. Remove Canon's own first-task call: the payload must not silently replace it.
    pending.append(("rom-no-first-task", patch_u32(img, 0xFF811328, ROM, 0xE1A00000),
                    payload, args.load_base, "Canon's Startup CreateTask is nop'd"))
    # 7. Break the payload's entry with a branch-to-self: no task may appear.
    pending.append(("payload-bad-entry", img,
                    b"\xfe\xff\xff\xea" + payload[4:], args.load_base,
                    "payload entry replaced by a branch-to-self"))
    # 8-9. Root routine (docs/NATIVE_STARTUP_REVIEW_30D.md D1, D4).
    pending.extend(root_controls(img, payload, args.load_base))

    for item in pending:
        name, mi, mp, load, note = item[:5]
        harness = item[5] if len(item) > 5 else {}
        total += 1
        if mi is None or mp is None:
            # An anchor that no longer matches must fail the run, not shrink its total.
            print("ctl %-28s NOT RUN (anchor missing)  %s" % (name, note))
            continue
        rej, fails = control(mi, mp, syms, load=load, **harness)
        print("ctl %-28s %s  %s" % (name, "rejected" if rej else "ACCEPTED", note))
        if rej:
            rejected += 1
        else:
            print("      still passing: %r" % (fails,))

    print("RESULT: %s (%d positive checks, %d/%d controls rejected)" %
          ("PASS" if positive and rejected == total else "FAIL",
           len(res.notes), rejected, total))
    return 0 if positive and rejected == total else 1


if __name__ == "__main__":
    sys.exit(main())
