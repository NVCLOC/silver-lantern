#!/usr/bin/env python3
"""Q7 CF interlock (R-29) against Canon EOS 30D 1.0.6 kernel and recorder code in Unicorn.

Usage (WSL): python3 tools/q7_rom_check.py /path/to/item1_MAIN_FIRMWARE.bin

What runs as real Canon code: CreateEventFlag 0xFFB149D0, CreateMessageQueue 0xFFB15440,
AttachTask 0xFFB17B64 (wait records, hash 0x273DC), ReceiveMessageQueue 0xFFB15800,
PostMessageQueue 0xFFB15C88, WaitForEventFlag 0xFFB14DA4, SetEventFlag 0xFFB14FA4,
TestEventFlag 0xFFB14CF4, CfProtectOn 0xFF81A8C0, CfProtectOff 0xFF81A8A4, Canon's
protect handler 0xFF812570, and the SRec_Cf task body 0xFF818EB0. What runs as the
real resident: card_lock / card_session_held / card_unlock from the AUTOEXEC.BIN that
payload/r78/build.sh produces. Stubbed: VxWorks semTake/semGive/semBCreate, malloc,
taskIdSelf/priority, the debug logger, ClockSaver, CancelWriteOperation, and
SyncWriteDcfFile (where the recorder is held, as if waiting on CF DMA).

Tasks are scheduled by priority as on the uniprocessor camera: SRec_Cf (25) runs as soon
as it becomes ready, before the poster or Silver Lantern (30) continue. The only stand-in
for the resident is that its GUI preconditions stock_allows_panel/capture_idle answer 1,
because the GUI fixture is tools/r78_check.py's job. Each scenario has a source mutant of
the resident that the same scenario must reject. GPLv2. Part of Silver Lantern.
"""
import argparse
import hashlib
from pathlib import Path
import subprocess
import tempfile

from unicorn.arm_const import (UC_ARM_REG_CPSR, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0,
                               UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_SP)
from unicorn import UC_HOOK_CODE, UC_PROT_EXEC, UC_PROT_READ

from verify_native_gui import Machine, ROM, RET
import r78_check

CREATE_FLAG, CREATE_QUEUE = 0xFFB149D0, 0xFFB15440
POST, SET_FLAG = 0xFFB15C88, 0xFFB14FA4
CF_PROTECT_ON, CF_PROTECT_OFF, CANON_PROTECT = 0xFF81A8C0, 0xFF81A8A4, 0xFF812570
SREC_CF, REC_GATE_RET, SYNC_WRITE = 0xFF818EB0, 0xFF818F7C, 0xFFA9EC68
CANCEL_WRITE = 0xFF81A5B8
SEM_TAKE, SEM_GIVE, SEM_CREATE = 0xFFB2D4A4, 0xFFB2D2D0, 0xFFB3A008
MALLOC, FREE = 0xFFB43DE4, 0xFFB43DCC
RECORD_CF_FLAG, RECORD_CF_QUEUE, CF_GEN = 0x280E0, 0x27700, 0x1BEC
PROTECT_EVENT_QUEUE = 0x29AC0
NAMES = 0x0F0000
JOB = 0x150000
STACKS = {"SL": 0x1F0000, "CAP": 0x1D0000, "REC": 0x1E0000}
TASK_IDS = {"SL": 0x7100, "CAP": 0x7200, "REC": 0x7300}


class Camera:
    """Canon kernel objects and SRec_Cf, plus the resident image, in one Unicorn machine."""

    def __init__(self, rom, resident, thumb):
        m = self.m = Machine(rom)
        m.u.mem_protect(ROM, 0x400000, UC_PROT_READ | UC_PROT_EXEC)
        m.u.mem_write(0x17E000, resident)
        self.fn = thumb
        self.cur = None
        self.state, self.ctx, self.waits = {}, {}, {}
        self.next_sem, self.heap = 0x5E000001, 0x100000
        self.writes, self.cancels, self.preempt = [], 0, None
        # Kernel resource counters (negative = unlimited) and empty global object lists.
        for addr in (0x273C0, 0x273C8, 0x273CC):
            m.wr(addr, 0xFFFFFFFF)
        for head in (0x2758C, 0x27594, 0x2759C):
            m.wr(head, head)
            m.wr(head + 4, head)
        m.stubs.update({
            0xFFB21A10: lambda _: 0,                       # not in interrupt context
            0xFFB21EBC: lambda _: TASK_IDS[self.cur],      # taskIdSelf
            0xFFB21CD8: lambda _: 0, 0xFFB21D08: lambda _: 0,
            0xFFB362D4: lambda _: 0,
            0xFFB36B0C: self._priority,
            MALLOC: self._malloc, FREE: lambda _: 0,
            SEM_CREATE: self._sem_create, SEM_TAKE: self._sem_take, SEM_GIVE: self._sem_give,
            0xFFB21BA0: self._fatal,
            0xFFB1F4C0: lambda _: 0, 0xFFB27068: lambda _: 0, 0xFFB27104: lambda _: 0,
            SYNC_WRITE: self._sync_write, CANCEL_WRITE: self._cancel_write,
        })
        stock, capture = thumb["stock_allows_panel"], thumb["capture_idle"]
        m.stubs[stock & ~1] = lambda _: 1
        m.stubs[capture & ~1] = lambda _: 1
        m.u.hook_add(UC_HOOK_CODE, self._preempt_hook, begin=CF_PROTECT_ON, end=CF_PROTECT_ON)
        m.u.mem_write(NAMES, b"RecordCfEventFlag\0RecForCfMessageQueue\0")
        m.u.mem_write(JOB, bytes(0x400))
        flag = self.run("SL", CREATE_FLAG, (NAMES, 1))
        queue = self.run("SL", CREATE_QUEUE, (NAMES + 18, 16))
        assert m.rd(flag) == 5 and m.rd(flag + 8) == 1, "CreateEventFlag layout"
        assert m.rd(queue) == 4 and m.rd(queue + 0x18) == 0, "CreateMessageQueue layout"
        m.wr(RECORD_CF_FLAG, flag)
        m.wr(RECORD_CF_QUEUE, queue)
        # Canon's protect handler ends by posting 0xFFFFFFnn to [0x29AC0]; give it its own
        # receiver-less queue so the post only enqueues.
        m.wr(PROTECT_EVENT_QUEUE, self.run("SL", CREATE_QUEUE, (NAMES + 18, 16)))
        self.flag, self.queue = flag, queue
        self.start("REC", SREC_CF)
        assert self.state["REC"] == "blocked", "SRec_Cf did not park in ReceiveMessageQueue"
        assert self.queue_waiters() == 1 and self.flag_waiters() == 0

    # --- VxWorks primitives beneath Canon's kernel layer ----------------------------
    def _priority(self, m):
        m.wr(m.u.reg_read(UC_ARM_REG_R1), 25)
        return 0

    def _malloc(self, m):
        size = (m.u.reg_read(UC_ARM_REG_R0) + 7) & ~7
        block, self.heap = self.heap, self.heap + size
        m.u.mem_write(block, bytes(size))
        assert self.heap < JOB, "kernel object heap overflow"
        return block

    def _sem_create(self, _):
        self.next_sem += 1
        return self.next_sem

    def _sem_take(self, m):
        self.state[self.cur] = "blocked"
        self.waits[self.cur] = m.u.reg_read(UC_ARM_REG_R0)
        m.u.emu_stop()
        return 0

    def _sem_give(self, m):
        sem = m.u.reg_read(UC_ARM_REG_R0)
        for task, state in self.state.items():
            if state == "blocked" and self.waits.get(task) == sem:
                self.state[task] = "ready"
                self.waits.pop(task)
        return 0

    def _fatal(self, m):
        raise AssertionError(f"Canon kernel fatal error from {m.u.reg_read(UC_ARM_REG_LR):#x}")

    def _sync_write(self, m):
        # SRec_Cf passed the gate: it now owns the card until CF DMA completes.
        assert self.cur == "REC"
        self.writes.append(m.rd(RECORD_CF_FLAG + 0))
        self.state["REC"] = "writing"
        m.u.emu_stop()
        return 0

    def _cancel_write(self, _):
        self.cancels += 1
        return 0

    def _preempt_hook(self, uc, addr, _size, _):
        if self.cur == "SL" and self.preempt:
            self.state["SL"] = "preempted"
            uc.reg_write(UC_ARM_REG_PC, addr)
            uc.emu_stop()

    # --- Priority scheduling -----------------------------------------------------------
    def start(self, task, entry, args=()):
        u = self.m.u
        for reg, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
            u.reg_write(reg, value & 0xFFFFFFFF)
        u.reg_write(UC_ARM_REG_SP, STACKS[task])
        u.reg_write(UC_ARM_REG_LR, RET)
        u.reg_write(UC_ARM_REG_CPSR, 0xD3)  # SVC, IRQ/FIQ masked as at task level in the fixture
        self.state[task] = "running"
        return self._go(task, entry)

    def resume(self, task):
        u = self.m.u
        assert self.state[task] in ("ready", "preempted"), (task, self.state[task])
        u.context_restore(self.ctx.pop(task))
        self.state[task] = "running"
        pc = u.reg_read(UC_ARM_REG_PC) | ((u.reg_read(UC_ARM_REG_CPSR) >> 5) & 1)
        return self._go(task, pc)

    def _go(self, task, pc):
        u = self.m.u
        prev, self.cur = self.cur, task
        u.emu_start(pc, 0, count=2_000_000)
        result = u.reg_read(UC_ARM_REG_R0)
        if u.reg_read(UC_ARM_REG_PC) == RET and self.state[task] == "running":
            self.state[task] = "done"
        else:
            assert self.state[task] in ("blocked", "writing", "preempted"), \
                f"{task} stopped at {u.reg_read(UC_ARM_REG_PC):#x} in state {self.state[task]}"
            self.ctx[task] = u.context_save()
        self.cur = prev
        self.dispatch()
        return result

    def dispatch(self):
        """SRec_Cf (25) runs first whenever ready; nothing at 30 runs before it blocks."""
        if self.state.get("REC") == "ready":
            self.resume("REC")

    def run(self, task, entry, args=()):
        result = self.start(task, entry, args)
        assert self.state[task] == "done", f"{task} did not return ({self.state[task]})"
        return result

    def sl(self, name):
        return self.run("SL", self.fn[name])

    # --- Kernel object observations -------------------------------------------------------
    def _ring(self, head):
        n, node = 0, self.m.rd(head)
        while node != head:
            n += 1
            node = self.m.rd(node)
            assert n < 16
        return n

    def queue_waiters(self):
        return self._ring(self.queue + 0x10)

    def flag_waiters(self):
        return self._ring(self.flag + 0x0C)

    def bits(self):
        return self.m.rd(self.flag + 8)

    def gen(self):
        return self.m.u.mem_read(CF_GEN, 1)[0]

    def post_job(self):
        return self.run("CAP", POST, (self.queue, JOB, 0))

    def set_bits(self, bits):
        return self.run("CAP", SET_FLAG, (self.flag, bits))


def scenario_parked_gate(cam):
    """Lock while SRec_Cf waits for a job; a job posted under the lock stops at the gate,
    and the unlock is what lets SRec_Cf reach SyncWriteDcfFile."""
    gen = cam.gen()
    assert cam.sl("card_lock") == 1, "parked recorder: lock refused"
    assert cam.bits() & 1 == 0 and cam.gen() == gen
    assert cam.sl("card_session_held") == 1
    cam.post_job()
    assert cam.state["REC"] == "blocked" and cam.flag_waiters() == 1 and not cam.writes, \
        "job under the lock did not park at RecordCfEventFlag"
    assert cam.sl("card_session_held") == 1, "recorder parked at the gate not recognised"
    cam.set_bits(2)                        # image data ready: still gated by bit 0
    assert cam.state["REC"] == "blocked" and not cam.writes
    cam.sl("card_unlock")
    assert cam.bits() & 1 == 1, "unlock did not return bit 0 to Canon"
    assert cam.state["REC"] == "writing" and len(cam.writes) == 1, \
        "released job did not reach SyncWriteDcfFile"


def scenario_mid_write(cam):
    """SRec_Cf is inside SyncWriteDcfFile: the lock must refuse and hand bit 0 back."""
    cam.set_bits(2)
    cam.post_job()
    assert cam.state["REC"] == "writing", "fixture: recorder should be writing"
    gen = cam.gen()
    assert cam.sl("card_lock") == 0, "locked the card while SRec_Cf was writing"
    assert cam.bits() & 1 == 1, "refused lock left Canon's CF permit bit clear"
    assert cam.gen() == gen and cam.sl("card_session_held") == 0


def scenario_preempted_lock(cam):
    """A capture posts a job and SRec_Cf starts writing between the resident's precheck and
    CfProtectOn; the re-check after CfProtectOn must refuse and restore bit 0."""
    cam.set_bits(2)
    cam.preempt = True
    result = cam.start("SL", cam.fn["card_lock"])
    assert cam.state["SL"] == "preempted", "preemption point not reached"
    cam.preempt = False
    cam.post_job()
    assert cam.state["REC"] == "writing"
    result = cam.resume("SL")
    assert cam.state["SL"] == "done"
    assert result == 0, "lock accepted after SRec_Cf started writing"
    assert cam.bits() & 1 == 1, "refused lock left Canon's CF permit bit clear"


def scenario_canon_takes_card(cam):
    """While the lock is held, Canon's own protect handler (card door) runs. The session is
    lost, and the unlock must not clear Canon's protection."""
    assert cam.sl("card_lock") == 1
    gen = cam.gen()
    cam.m.wr(JOB + 0x204, 1)               # handler argument: protect request
    cam.run("CAP", CANON_PROTECT, (JOB + 0x200,))
    assert cam.gen() == (gen + 1) & 0xFF and cam.cancels == 1
    assert cam.sl("card_session_held") == 0, "session survived Canon's protect handler"
    cam.sl("card_unlock")
    assert cam.bits() & 1 == 0, "unlock cleared Canon's own CF protection"


def scenario_already_protected(cam):
    """Canon already holds the card (bit 0 clear): refuse without touching the bit."""
    cam.run("CAP", CF_PROTECT_ON)
    assert cam.bits() & 1 == 0
    assert cam.sl("card_lock") == 0, "locked a card Canon had already protected"
    assert cam.bits() & 1 == 0, "refusal released Canon's protection"


SCENARIOS = [
    ("parked_gate", scenario_parked_gate,
     ("    S.cf_gen = gen;\n    rc0(R_CF_PROTECT_ON);\n", "    S.cf_gen = gen;\n")),
    ("mid_write", scenario_mid_write,
     ("        prev = node;\n        node = WORD(node);\n    }\n    return 0;\n}",
      "        prev = node;\n        node = WORD(node);\n    }\n    return 1;\n}")),
    ("preempted_lock", scenario_preempted_lock,
     ("(WORD(flag + 8u) & 1u) == 0u && recorder_parked_locked(flag, q);\n    if (ok) S.cf_locked = 1;",
      "(WORD(flag + 8u) & 1u) == 0u;\n    if (ok) S.cf_locked = 1;")),
    ("canon_takes_card", scenario_canon_takes_card,
     ("    int restore = BYTE(CF_PROTECT_GEN) == S.cf_gen;\n", "    int restore = 1;\n")),
    ("already_protected", scenario_already_protected,
     ("(WORD(flag + 8u) & 1u) != 0u;\n    unlock_irq(irq);\n    if (!pre) return 0;",
      "1;\n    unlock_irq(irq);\n    if (!pre) return 0;")),
    ("refusal_restores_bit", scenario_preempted_lock,
     ("        if (same) rc0(R_CF_PROTECT_OFF);\n", "        (void)same;\n")),
]


def recorder_gate(rom):
    """Canon's own gate, without the resident: CfProtectOn before the gate blocks SRec_Cf;
    after the gate it does not (why the resident must prove SRec_Cf is parked)."""
    for protect_first in (True, False):
        m = Machine(rom)
        m.u.mem_protect(ROM, 0x400000, UC_PROT_READ | UC_PROT_EXEC)
        flag = 0x122000
        m.wr(RECORD_CF_FLAG, flag)
        m.wr(flag, 5)
        m.wr(flag + 8, 3)
        m.stubs.update({k: lambda _: 0 for k in (0xFFB21A10, 0xFFB21EBC, 0xFFB1F4C0, 0xFFB27068)})
        sp = 0x155000
        m.u.reg_write(UC_ARM_REG_SP, sp)
        m.wr(sp + 4, 0x122800)

        def protect():
            regs = m.u.context_save()
            assert m.call(CF_PROTECT_ON) == 0 and m.rd(flag + 8) == 2
            m.u.context_restore(regs)

        if protect_first:
            protect()
            m.u.emu_start(0xFF818F68, 0xFFB14E64, count=500)
            assert m.u.reg_read(UC_ARM_REG_PC) == 0xFFB14E64, "expected an unsatisfied wait"
        else:
            m.u.emu_start(0xFF818F68, REC_GATE_RET, count=500)
            protect()
            m.u.emu_start(REC_GATE_RET, SYNC_WRITE, count=500)
            assert m.u.reg_read(UC_ARM_REG_PC) == SYNC_WRITE, "expected SyncWriteDcfFile"


def thumb_symbols(elf, cross):
    out = subprocess.check_output([cross + "readelf", "-sW", str(elf)], text=True)
    syms = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) >= 8 and p[3] == "FUNC":
            syms[p[7]] = int(p[1], 16)
    return syms


def camera(rom, out):
    code = (out / "r78.bin").read_bytes()
    return lambda: Camera(rom, code, thumb_symbols(out / "r78.elf", "arm-none-eabi-"))


def main():
    if not __debug__:
        raise SystemExit("run without Python optimization so assertions are active")
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("rom", type=Path)
    a = ap.parse_args()
    rom = a.rom.read_bytes()
    assert hashlib.sha256(rom).hexdigest() == r78_check.ROM_HASH
    recorder_gate(rom)
    print("PASS recorder_gate: CfProtectOn before the gate blocks SRec_Cf; after it, "
          "SyncWriteDcfFile is reached", flush=True)
    with tempfile.TemporaryDirectory(prefix="sl-q7-interlock-") as tmp:
        tmp = Path(tmp)
        mod = tmp / "mod"
        mod.mkdir()
        r78_check.build_module(mod)
        base = tmp / "base"
        base.mkdir()
        r78_check.build(base, pair_dir=mod)
        fresh = camera(rom, base)
        for name, case, _ in SCENARIOS:
            case(fresh())
            print(f"PASS {name}", flush=True)
        for i, (name, case, mutation) in enumerate(SCENARIOS):
            out = tmp / f"mutant{i}"
            out.mkdir()
            r78_check.build(out, mutation, pair_dir=mod)
            try:
                case(camera(rom, out)())
            except AssertionError as exc:
                print(f"REJECTED {name} mutant: {str(exc).splitlines()[0] if str(exc) else 'assertion'}",
                      flush=True)
            else:
                raise AssertionError(f"mutant {name} was accepted")
    print("PASS q7_rom_check: interlock scenarios and every mutant control", flush=True)


if __name__ == "__main__":
    main()
