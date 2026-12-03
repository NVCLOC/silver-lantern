#!/usr/bin/env python3
"""Exercise the offline R-78 panel against EOS 30D 1.0.6 MAIN_FIRMWARE.

Usage (WSL): python3 tools/r78_check.py /path/to/item1_MAIN_FIRMWARE.bin
Builds the offline native R-78 image via payload/r78/build.sh and verifies it in Unicorn.
GPLv2. Part of Silver Lantern.
"""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile

from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE, UC_PROT_EXEC, UC_PROT_READ, UcError
from unicorn.arm_const import UC_ARM_REG_CPSR, UC_ARM_REG_LR, UC_ARM_REG_PC
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2
from unicorn.arm_const import UC_ARM_REG_R3, UC_ARM_REG_R4, UC_ARM_REG_R8, UC_ARM_REG_SP

import normal_input_check as keys
import verify_native_gui as gui
import startup_lifecycle_emu as startup

ROOT = Path(__file__).resolve().parent.parent
ROM_HASH = "0eb3bf7f0138d5f3398e1e4436b284537685efff2ac7549960da9402d88488e3"
LOAD = 0x800000
WINDOW = 0x220000
CAPTURE = 0x110000
DISPLAY_POWER = 0x110040
SCRATCH = 0x130000
TASK_STACK = 0x160000
CTRL_SLOT, CTRL_DEFAULT = 0x13C4C, 0xFF90FE94
BACKGROUND_DRAW = 0xFF825D18
CREATE, SHOW, DELETE = 0xFF92FD38, 0xFF930130, 0xFF92F0DC
SLEEP, TASK_DELAY = 0xFFB21D50, 0xFFB363C0
WINDOW_HEAD, WINDOW_TAIL = 0x5C48, 0x5C4C
GUI_MODE, MAIN_STATE = 0x1E90, 0x27160
PANEL_X, PANEL_Y, PANEL_W, PANEL_H = 64, 84, 192, 48
COLS = gui.LCD_STRIDE // 2
FB_BYTES = COLS * gui.LCD_H
BG = b"\x77" * FB_BYTES
JUMP = 0x810


def build(out, mutant=None):
    env = dict(os.environ, OUT=str(out))
    env.pop("R78_TEST_SOURCE", None)
    if mutant:
        before, after = mutant
        code = (ROOT / "runtime/sl_r78_30d.c").read_text()
        assert code.count(before) == 1, before
        source = out / "mutant.c"
        source.write_text(code.replace(before, after))
        env["R78_TEST_SOURCE"] = str(source)
    subprocess.run(["bash", "payload/r78/build.sh"], cwd=ROOT, env=env, check=True, timeout=30)
    return (out / "r78.bin").read_bytes(), startup.read_syms(out / "r78.syms")


def boot(rom, built, create_rc=startup.CANON_TASK_HANDLE):
    code, symbols = built
    m, err = startup.payload_trace(rom, code, symbols, LOAD, create_rc)
    assert not err and m.returned and not m.refused, "native root did not return"
    assert not m.entered and not m.rom_writes, "invalid native startup"
    assert m.kernel[:3] == (symbols["sl_root"], startup.POOL_START, symbols["_start"])
    canon, guest = m.calls
    assert canon == ("Startup", 25, 0x2000, startup.STARTUP)
    assert guest == ("SilverLantern", 30, 0x1000, symbols["sl_task"]), "incorrect guest registration"
    blinks = startup.lamp_edges([v for a, v in m.io_writes if a == startup.CF_LAMP])
    created = create_rc != 0 and not create_rc & 1
    assert blinks == (1 if created else 2), "incorrect task creation signal"
    m, err = startup.startup_trace(rom, m)
    assert not err and [(n, p, s) for n, p, s, _ in m.calls] == [
        ("ShootMain", 21, 0), ("MainCtrl", 21, 0x4000)], "stock Startup task set changed"
    m.u.hook_del(m.code_hook)
    return m.u, guest[3] if created else None


class Fixture:
    """Run Canon window/dispatch/flag code; stand in for kernel and display device I/O."""

    def __init__(self, rom, built):
        code, self.symbols = built
        uc, self.task_entry = boot(rom, built)
        m = self.m = gui.base_machine(rom, uc=uc)
        m.u.mem_protect(gui.ROM, 0x400000, UC_PROT_READ | UC_PROT_EXEC)
        assert bytes(uc.mem_read(self.symbols["_start"], len(code))) == code, "relocation mismatch"
        for i in range(16):
            m.u.mem_write(gui.YUV_TABLE + i * 4, bytes((0, 16 * i, 128, 128)))
        m.u.mem_write(gui.FB, BG)
        self.next_alloc = WINDOW
        self.freed = []
        self.live = set()
        self.fail_alloc = False
        self.stock = []
        self.jumps = []
        self.held = set()
        self.guest_context = None
        self.sleep_ms = None
        self.sleep_ticks = None
        self.on_alloc = lambda: None
        self.reject_window_lock = False

        for addr in (0xFFB21A10, 0xFFB21CD8, 0xFFB21D08,
                     0xFFB15C88, 0xFFB16408, 0xFFB1F4C0, 0xFFB162E0, 0xFF8120DC):
            m.stubs[addr] = lambda _: 0
        m.stubs[0xFFB2B7F0] = lambda _: 100  # fixture clock, not a 30D timing measurement
        m.u.hook_add(UC_HOOK_CODE, self.note_sleep, begin=SLEEP, end=SLEEP)
        m.u.hook_add(UC_HOOK_CODE, self.pause_guest, begin=TASK_DELAY, end=TASK_DELAY)
        m.stubs[0xFFB1E6B0] = self.allocate
        m.stubs[0xFFB17F1C] = self.allocate
        m.stubs[0xFFB17F38] = self.free
        m.stubs[gui.LOCK_ACQUIRE] = self.acquire
        m.stubs[gui.LOCK_RELEASE] = self.release
        m.stubs[gui.LOW_BOX_FILL] = self.repaint
        m.stubs[0xFFB1604C] = lambda _: self.wr(self.reg(UC_ARM_REG_R1), 0)
        m.stubs[0xFF928770] = lambda _: 0
        m.stubs[0xFF854920] = lambda _: self.jumps.append(self.reg(UC_ARM_REG_R0))
        m.stubs[0xFF90F5B4] = self.end_dispatch
        m.wr(0x5950, 0x110100)  # CtrlSrv controller-list semaphore
        m.wr(0x5978, 0x110104)  # CtrlSrv command semaphore
        m.wr(0x5958, SCRATCH + 0x30)
        m.wr(SCRATCH + 0x30, 0xFF8249E8)   # Canon IDLE handler
        m.wr(gui.CTX + 0x14, 0x110200)
        m.wr(gui.GUI_WIN, 7)
        m.wr(gui.GUI_TASK, 7)
        m.wr(0x5C54, 0x110204)
        m.wr(0x5C50, 0x1234)
        m.wr(0x5C64, 0xFF928770)
        m.wr(CTRL_SLOT, CTRL_DEFAULT)
        m.wr(0x8D68, 1)
        m.wr(0x1175C, DISPLAY_POWER)
        m.wr(DISPLAY_POWER, 5)
        m.wr(DISPLAY_POWER + 0x10, DISPLAY_POWER + 0xC)
        m.call(0xFF8496F4)                 # stock display power request
        assert m.rd(0x8E78) == 1 and m.rd(DISPLAY_POWER + 8) == 2
        m.wr(0x286E0, CAPTURE)
        m.wr(CAPTURE, 5)
        m.wr(CAPTURE + 8, 0x10C)
        m.wr(CAPTURE + 0x10, CAPTURE + 0xC)
        m.call(0xFF81168C)                 # stock capture reset calls 0xFF816B70
        assert m.rd(CAPTURE + 8) == 0x10D
        self.bg_window = m.call(CREATE, (0, 0, 320, 240), (BACKGROUND_DRAW, 0))
        assert self.bg_window == WINDOW
        m.wr(0x1EA0, self.bg_window)
        assert m.call(SHOW, (self.bg_window,)) == 0
        self.stock.clear()

    def wr(self, addr, value):
        self.m.wr(addr, value)

    def reg(self, register):
        return self.m.u.reg_read(register)

    def allocate(self, _):
        assert self.reg(UC_ARM_REG_R0) == 0x30
        self.on_alloc()
        if self.fail_alloc:
            return 0
        result = self.next_alloc
        assert result not in self.live
        self.live.add(result)
        self.next_alloc += 0x40
        return result

    def free(self, _):
        record = self.reg(UC_ARM_REG_R0)
        assert record in self.live, "free of foreign or released window"
        self.live.remove(record)
        self.freed.append(record)
        self.m.u.mem_write(record, bytes([0xa5]) * 0x30)

    def acquire(self, _):
        lock = self.reg(UC_ARM_REG_R0)
        if lock == 0x110204 and self.reject_window_lock:
            return 1
        assert lock not in self.held
        self.held.add(lock)
        return 0

    def release(self, _):
        lock = self.reg(UC_ARM_REG_R0)
        if lock in (0x110104, 0x110200, 0x110204):
            self.held.remove(lock)
        return 0

    def repaint(self, m):
        assert self.reg(UC_ARM_REG_R0) == gui.CTX
        x, y, w = (self.reg(reg) for reg in (UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3))
        h = m.rd(self.reg(UC_ARM_REG_SP))
        assert not (x & 1 or w & 1) and x + w <= 320 and y + h <= 240
        self.stock.append((x, y, w, h))
        for j in range(y, y + h):
            m.u.mem_write(gui.FB + j * COLS + x // 2, b"\x77" * (w // 2))
        return 0

    def end_dispatch(self, _):
        # The following block handles the next queued message. Return this slice.
        self.m.u.reg_write(UC_ARM_REG_LR, gui.RET)
        return 0

    def note_sleep(self, *_):
        self.sleep_ms = self.reg(UC_ARM_REG_R0)

    def pause_guest(self, uc, *_):
        self.sleep_ticks = self.reg(UC_ARM_REG_R0)
        uc.reg_write(UC_ARM_REG_PC, self.reg(UC_ARM_REG_LR))
        uc.reg_write(UC_ARM_REG_R0, 0)
        uc.emu_stop()

    def step(self):
        uc = self.m.u
        if self.guest_context is None:
            uc.reg_write(UC_ARM_REG_SP, TASK_STACK)
            uc.reg_write(UC_ARM_REG_CPSR, self.reg(UC_ARM_REG_CPSR) & ~0x80)
            pc = self.task_entry
        else:
            uc.context_restore(self.guest_context)
            pc = self.reg(UC_ARM_REG_PC)
        self.sleep_ms = self.sleep_ticks = None
        uc.emu_start(pc, 0, count=600_000)
        assert self.sleep_ms in (100, 1000) and self.sleep_ticks == self.sleep_ms // 10, \
            "guest task did not yield through Canon msleep"
        assert self.reg(UC_ARM_REG_CPSR) & 0x80 == 0, "guest left IRQs masked"
        assert not self.held, "window or context lock leaked"
        self.guest_context = uc.context_save()
        return self.sleep_ms

    def send(self, command):
        m = self.m
        m.wr(SCRATCH, command)
        m.wr(SCRATCH + 8, 0x8877)
        m.u.reg_write(UC_ARM_REG_R4, 0)
        m.u.reg_write(UC_ARM_REG_R8, SCRATCH + 0x80)
        try:
            m.call(0xFF90F424, stack=(SCRATCH, 0, 0, 0))
        except UcError as err:
            raise RuntimeError(f"CtrlSrv failed at {self.reg(UC_ARM_REG_PC):#010x}") from err
        assert self.reg(UC_ARM_REG_PC) == gui.RET, "CtrlSrv dispatch did not return"
        assert not self.held

    def press_jump(self):
        """Pump the stock physical JUMP packet through both queues on this CPU."""
        m = self.m
        messages, commands = [], []
        previous = m.stubs.copy()
        try:
            for addr in (0xFF93557C, 0xFF81AFCC, 0xFF81AECC, 0xFF82113C,
                         0xFF81EE78, 0xFF8214B8, 0xFF811780, 0xFF82151C,
                         0xFFA66A18, 0xFF82289C, 0xFFB1EBFC, 0xFFB1ED50,
                         0xFFB1EFA0, 0xFFB14FA4):
                m.stubs[addr] = lambda _: 0
            m.stubs[keys.POST] = lambda _: messages.append(self.reg(UC_ARM_REG_R1))
            m.stubs[keys.CMD_SEND] = lambda _: commands.append(self.reg(UC_ARM_REG_R0))
            m.stubs[0xFFB17F1C] = lambda _: SCRATCH + 0x200
            m.stubs[0xFFB17F38] = lambda _: 0
            m.wr(keys.KEY_SLOT, keys.KEY_CB)
            m.wr(keys.MODE, 2)
            packet = SCRATCH + 0x240
            m.u.mem_write(packet, bytes([3, 0xA2, 1]))
            m.call(keys.KEY_DISPATCH, (0, packet))
            index, = messages
            slot = keys.RING + 12 * index
            assert [m.rd(slot + i) for i in (0, 4, 8)] == [2, 0xA2, 1]
            messages.clear()
            m.call(keys.TYPE2, (slot,))
            event, = messages
            assert (m.rd(event), m.rd(event + 4)) == (1, 8)
            m.call(keys.GUI_HANDLER, (m.rd(event + 4), 0))
            assert commands == [JUMP], "stock key did not produce exactly one JUMP"
        finally:
            m.stubs = previous
        self.send(commands[0])

    def install(self):
        assert self.step() == 100
        assert self.m.rd(CTRL_SLOT) == self.symbols["observe_command"], "observer missing"
        assert self.m.rd(WINDOW_HEAD) == self.bg_window and self.frame() == BG

    def open(self):
        self.send(JUMP)
        self.step()
        assert self.m.rd(WINDOW_HEAD) != self.bg_window, "no guest window"
        return self.m.rd(WINDOW_HEAD)

    def frame(self):
        return bytes(self.m.u.mem_read(gui.FB, FB_BYTES))

    def redraw(self, window, x=PANEL_X, y=PANEL_Y, w=PANEL_W, h=PANEL_H):
        self.m.call(gui.GUI_REDRAW, (window, x, y, w), (h,), count=600_000)
        assert not self.held
        assert self.m.rd(gui.GUI_TASK) == self.m.rd(gui.GUI_WIN) == 7


def jump_and_restore(rom, built):
    bad, _ = keys.f5_jump(rom)
    assert not bad, bad
    event, = keys.class_events(rom, 0xA2, 1)
    command = keys.event_command(rom, event)
    assert command == JUMP
    f = Fixture(rom, built)
    f.install()
    f.send(command)
    assert 0xFF8249E8 in f.m.executed, "Canon IDLE handler did not receive JUMP"
    f.step()
    guest = f.m.rd(WINDOW_HEAD)
    assert guest != f.bg_window, "no guest window"
    assert f.m.rd(guest + 0x2C) == f.bg_window and f.m.rd(WINDOW_TAIL) == f.bg_window
    frame = f.frame()
    assert any(value == 0xFF for value in frame[PANEL_Y * COLS:(PANEL_Y + 1) * COLS])
    assert any(value == 0 for value in frame[(PANEL_Y + 8) * COLS:(PANEL_Y + 9) * COLS])
    for i, (actual, original) in enumerate(zip(frame, BG)):
        y, x = divmod(i, COLS)
        if not (PANEL_Y <= y < PANEL_Y + PANEL_H and PANEL_X // 2 <= x < (PANEL_X + PANEL_W) // 2):
            assert actual == original, "paint escaped its window"

    # Odd left and right edges: the two adjacent nibbles retain the stock value.
    f.m.u.mem_write(gui.FB, BG)
    f.redraw(guest, PANEL_X + 1, PANEL_Y, 2, 1)
    offset = PANEL_Y * COLS + PANEL_X // 2
    assert f.frame()[offset:offset + 3] == b"\xf7\x7f\x77"
    f.send(command)
    f.step()
    assert f.freed == [guest]
    assert f.m.rd(WINDOW_HEAD) == f.m.rd(WINDOW_TAIL) == f.bg_window
    assert f.frame() == BG, "stock compositor failed to restore the underlying LCD"


def playback(rom, built):
    f = Fixture(rom, built)
    f.install()
    f.wr(GUI_MODE, 1)
    # Trim to Canon's single-image command handler. A shim supplies the controller
    # object's command argument in r0, as the stock wrappers do.
    f.m.wr(SCRATCH + 0x30, SCRATCH + 0x40)
    f.m.wr(SCRATCH + 0x40, 0xE1A00001)  # mov r0, r1
    f.m.wr(SCRATCH + 0x44, 0xE59FF000)  # ldr pc, [pc]
    f.m.wr(SCRATCH + 0x4C, 0xFF82D6A8)
    f.send(JUMP)
    f.step()
    assert f.jumps == [1] and f.m.rd(WINDOW_HEAD) == f.bg_window, "stock PLAY JUMP changed"

    # Factory return 1 preserves CtrlSrv's command hold check. Zero skips it and
    # sends JUMP to Canon even while the hold is set.
    f.wr(0x597C, 1)
    f.send(JUMP)
    assert f.jumps == [1], "observer bypassed Canon's playback command hold"
    f.m.wr(CTRL_SLOT, SCRATCH + 0x60)
    f.m.wr(SCRATCH + 0x60, 0xE3A00000)  # mov r0, #0
    f.m.wr(SCRATCH + 0x64, 0xE12FFF1E)  # bx lr
    f.send(JUMP)
    assert f.jumps == [1, 1]


def capture(rom, built):
    f = Fixture(rom, built)
    f.install()
    guest = f.open()
    f.m.call(0xFF816B98)                 # Canon clears bit 1 and sets bit 2
    assert f.m.rd(CAPTURE + 8) == 0x10E
    f.m.u.mem_write(gui.FB, BG)
    f.redraw(guest)
    assert f.frame() == BG, "draw while capture flag was active"
    f.step()
    assert not f.freed and f.m.rd(CAPTURE + 8) == 0x10E, "capture object changed"
    f.m.call(0xFF816B70)
    f.step()
    assert f.freed == [guest], "window did not retire after capture"
    f.step()
    assert f.m.rd(WINDOW_HEAD) == f.bg_window, "capture end reopened the menu"
    f.open()


def draw_preemption(rom, built):
    f = Fixture(rom, built)
    f.install()
    guest = f.open()
    f.m.u.mem_write(gui.FB, BG)
    row_end = gui.FB + PANEL_Y * COLS + (PANEL_X + PANEL_W) // 2 - 1

    def start_capture(_uc, _access, _addr, _size, _value, _data):
        # Interrupt the draw at the end of its first row. The stock flag transition
        # itself is executed in capture(); here this is a scheduler seam.
        f.wr(CAPTURE + 8, 0x10E)

    hook = f.m.u.hook_add(UC_HOOK_MEM_WRITE, start_capture, begin=row_end, end=row_end)
    f.redraw(guest)
    f.m.u.hook_del(hook)
    assert f.frame()[row_end - gui.FB] == 0xFF
    assert f.frame()[(PANEL_Y + 1) * COLS:] == BG[(PANEL_Y + 1) * COLS:], "later rows drew after capture"
    f.m.call(0xFF816B70)
    f.step()
    assert f.freed == [guest], "a capture observed only during draw did not dismiss the panel"
    assert f.frame() == BG


def shutdown(rom, built):
    f = Fixture(rom, built)
    f.install()
    guest = f.open()
    stock_shutdown(f)


def stock_shutdown(f):
    guest = f.m.rd(WINDOW_HEAD)
    # Execute MainCtrl's direct 0x5C body while stubbing its unrelated service calls.
    for addr in (0xFF81CDD0, 0xFF823128, 0xFF81F17C, 0xFF811630, 0xFF811780,
                 0xFF82103C, 0xFF81B5E4):
        f.m.stubs[addr] = lambda _: 0
    f.m.call(0xFF824340)
    assert f.m.rd(MAIN_STATE) == 0x40
    f.m.call(0xFF8243E0)
    assert f.m.rd(MAIN_STATE) == 0x4000
    f.m.u.mem_write(gui.FB, BG)
    f.redraw(guest)
    assert f.frame() == BG, "draw during stock shutdown"
    assert f.step() == 1000 and not f.freed, "shutdown called guest cleanup"
    f.wr(MAIN_STATE, 0)
    assert f.step() == 1000, "power-off retirement was reversed"


def guards_and_ownership(rom, built):
    f = Fixture(rom, built)
    f.wr(CTRL_SLOT, 0xFF8249E8)
    assert f.step() == 100 and f.m.rd(CTRL_SLOT) == 0xFF8249E8, "foreign prefilter overwritten"
    f.wr(CTRL_SLOT, CTRL_DEFAULT)
    f.install()
    for addr, value in ((0x8D68, 0), (0x8E78, 0), (0x5C74, 1), (0x5C2C, 1), (0x597C, 1),
                        (0x286E0, 7), (GUI_MODE, 2)):
        canon = f.m.rd(addr)
        f.wr(addr, value)
        f.send(JUMP)
        f.step()
        assert f.next_alloc == WINDOW + 0x40, f"opened with guard {addr:#x} false"
        f.wr(addr, canon)
    guest = f.open()
    f.wr(CTRL_SLOT, 0xFF8249E8)
    f.reject_window_lock = True
    assert f.step() == 100 and not f.freed, "retired task lost its window handle"
    f.reject_window_lock = False
    assert f.step() == 100 and f.freed == [guest], "lost prefilter left a guest window behind"
    assert f.step() == 1000, "lost prefilter did not park the task"
    assert f.frame() == BG and f.m.rd(CTRL_SLOT) == 0xFF8249E8, "retirement changed stock ownership"


def registration_race(rom, built):
    f = Fixture(rom, built)
    foreign = 0xFF8249E8

    def preempt_install(*_):
        # A stock owner arrives before the private task enters the critical section.
        if f.symbols["_start"] <= f.reg(UC_ARM_REG_LR) < f.symbols["_image_end"]:
            f.wr(CTRL_SLOT, foreign)

    hook = f.m.u.hook_add(UC_HOOK_CODE, preempt_install, begin=0xFFB219E8, end=0xFFB219E8)
    f.step()
    f.m.u.hook_del(hook)
    assert f.m.rd(CTRL_SLOT) == foreign, "lost registration race overwrote stock"


def background_replacement(rom, built):
    f = Fixture(rom, built)
    f.install()
    guest = f.open()
    # Stock may destroy and replace its own background without resetting the
    # window manager or the CtrlSrv callback table.
    assert f.m.call(DELETE, (f.bg_window,)) == 0
    f.wr(0x1EA0, 7)
    f.step()
    assert f.freed == [f.bg_window, guest], "stock background replacement orphaned guest window"
    assert f.m.rd(WINDOW_HEAD) == f.m.rd(WINDOW_TAIL) == 0
    f.bg_window = f.m.call(CREATE, (0, 0, 320, 240), (BACKGROUND_DRAW, 0))
    f.wr(0x1EA0, f.bg_window)
    assert f.m.call(SHOW, (f.bg_window,)) == 0
    f.step()
    assert f.m.rd(WINDOW_HEAD) == f.bg_window, "stock background replacement reopened the panel"
    f.open()

    # A distinct manager epoch invalidates the pointer, even if memory still
    # contains a record with the same callback.
    f.wr(0x5C50, 0x1235)
    assert f.step() == 1000 and len(f.freed) == 2, "stale window deleted after manager reset"
    assert f.m.rd(CTRL_SLOT) == CTRL_DEFAULT, "manager reset left the guest observer installed"


def stock_modal(rom, built):
    f = Fixture(rom, built)
    f.install()
    guest = f.open()
    modal = f.m.call(CREATE, (PANEL_X, PANEL_Y, PANEL_W, PANEL_H), (BACKGROUND_DRAW, 0))
    assert f.m.call(SHOW, (modal,)) == 0 and f.m.rd(WINDOW_HEAD) == modal
    frame = f.frame()
    assert frame == BG, "stock modal failed to paint over the guest"
    f.step()
    assert f.m.rd(WINDOW_HEAD) == modal and f.freed == [guest], "guest disturbed stock modal ownership"
    f.send(JUMP)
    f.step()
    assert f.next_alloc == modal + 0x40, "JUMP while modal allocated a guest window"
    assert f.frame() == frame, "guest changed modal pixels"
    assert f.m.call(DELETE, (modal,)) == 0
    f.step()
    assert f.m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "guest reopened over Canon"
    f.open()


def interleaving(rom, built):
    f = Fixture(rom, built)
    f.install()
    f.send(JUMP)
    f.send(JUMP)
    f.step()
    assert f.m.rd(WINDOW_HEAD) == f.bg_window, "two pending JUMPs opened the menu"
    f.send(JUMP)
    f.on_alloc = lambda: f.wr(GUI_MODE, 2)
    f.step()
    assert f.frame() == BG, "late Canon takeover still drew"
    assert f.m.rd(WINDOW_HEAD) == f.bg_window, "late Canon takeover published a window"
    f.reject_window_lock = True
    f.step()
    assert f.live == {f.bg_window}, "cancelled allocation leaked"
    f.reject_window_lock = False
    f.step()
    assert f.freed == [WINDOW + 0x40], "busy window lock did not retry delete"
    f.wr(GUI_MODE, 0)
    f.on_alloc = lambda: None
    guest = f.open()
    f.send(0x812)                       # stock SET dismisses the panel and is forwarded
    f.step()
    assert f.freed == [WINDOW + 0x40, guest]


def native_session(rom, built):
    f = Fixture(rom, built)
    m = f.m
    m.wr(CTRL_SLOT, 0)
    assert f.step() == 100 and m.rd(CTRL_SLOT) == 0 and f.frame() == BG
    m.wr(CTRL_SLOT, CTRL_DEFAULT)
    f.install()

    # Exhaust a small real Canon partition; retain the stock window fixture.
    heap = 0x200000
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (heap, heap + 4096)) == 0
    baseline = m.rd(heap + 0x20)
    pressure = m.call(0xFFB17F1C, (baseline - 12,))
    assert pressure and m.rd(heap + 0x20) == 0
    m.executed.clear()
    f.press_jump()
    f.step()
    assert 0xFFB18640 in m.executed, "guest missed real allocation exhaustion"
    assert 0xFFB1E6B0 not in m.executed and 0xFFB1E270 not in m.executed, "fatal allocator"
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "OOM published a window"
    m.call(0xFFB17F38, (pressure,))
    f.step()
    assert m.rd(heap + 0x20) == baseline and m.rd(WINDOW_HEAD) == f.bg_window

    # Post-create SHOW_WINDOW failure must leave the screen intact and reclaim the record.
    def fail_show_once(*_):
        f.reject_window_lock = True

    show_hook = m.u.hook_add(UC_HOOK_CODE, fail_show_once, begin=SHOW, end=SHOW)
    f.press_jump()
    f.step()
    m.u.hook_del(show_hook)
    assert f.frame() == BG, "failed show still drew"
    assert m.rd(heap + 0x20) == baseline - 60 and m.rd(WINDOW_HEAD) != f.bg_window
    f.reject_window_lock = False
    f.step()
    assert m.rd(heap + 0x20) == baseline, "failed show leaked native window"
    assert m.rd(WINDOW_HEAD) == m.rd(WINDOW_TAIL) == f.bg_window and f.frame() == BG

    prior = None
    for cycle in range(8):
        f.press_jump()
        f.step()
        guest = m.rd(WINDOW_HEAD)
        assert heap <= guest < heap + 4096 and m.rd(heap + 0x20) == baseline - 60
        assert f.frame() != BG and m.rd(guest + 0x2c) == f.bg_window
        token = m.rd(guest + 0x24)
        if prior:
            old_handle, old_token = prior
            assert guest == old_handle and token != old_token
            # Reissue an old callback with even the current compositor identity.
            m.u.mem_write(gui.FB, BG)
            m.wr(gui.GUI_WIN, guest)
            m.wr(gui.GUI_TASK, 0x99)
            m.call(f.symbols["draw_panel"], (guest, old_token, 0, 0), (PANEL_W, 1))
            assert f.frame() == BG, "stale callback painted a recycled window"
            m.wr(gui.GUI_WIN, 7)
            m.wr(gui.GUI_TASK, 7)
            f.redraw(guest)
            assert f.frame() != BG
        prior = guest, token
        if cycle % 2:
            m.call(0xFF816B98)
            assert m.rd(CAPTURE + 8) == 0x10E
            f.step()
            assert m.rd(WINDOW_HEAD) == guest
            m.call(0xFF816B70)
        else:
            f.press_jump()
        f.step()
        assert m.rd(heap + 0x20) == baseline, "native window allocation leaked"
        assert m.rd(WINDOW_HEAD) == m.rd(WINDOW_TAIL) == f.bg_window and f.frame() == BG
    f.press_jump()
    f.step()
    assert f.frame() != BG
    stock_shutdown(f)
    assert 0xFFB1E270 not in m.executed


def failed_start(rom, built):
    for result in (0, 3, 5):
        _, entry = boot(rom, built, result)
        assert entry is None, "scheduled a failed task creation"


def require_rejection(case, name, rom, built):
    try:
        case(rom, built)
    except AssertionError as failure:
        if not str(failure):
            raise  # A broken fixture is not a successful control.
        print(f"REJECTED {name}: {failure}")
    else:
        raise AssertionError(f"accepted control for {name}")


def main():
    if not __debug__:
        raise SystemExit("run without Python optimization so assertions are active")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("main_firmware", type=Path)
    args = parser.parse_args()
    rom = args.main_firmware.read_bytes()
    assert hashlib.sha256(rom).hexdigest() == ROM_HASH, "requires the pinned Canon 30D 1.0.6 image"

    with tempfile.TemporaryDirectory(prefix="sl-r78-") as tmp:
        directory = Path(tmp)
        cases = (jump_and_restore, playback, capture, draw_preemption, shutdown,
                 guards_and_ownership, registration_race, background_replacement,
                 stock_modal, interleaving, native_session, failed_start)
        controls = [
            ("recycled_handle_token", native_session, ("user != pending", "((void)user, 0)")),
            ("fatal_allocator", native_session,
             ("ROM(SL_MM_FN_ALLOC,", "ROM(SL_MM_FN_ALLOC_MEMORY,")),
            ("show_failure_leak", native_session,
             ("window = created;\n        window_request = pending;\n"
              "        if (pending == request && stock_allows_panel() && capture_idle() &&\n"
              "            ROM(SHOW_WINDOW, window_op_t)(created) == 0) return 0;",
              "if (pending == request && stock_allows_panel() && capture_idle() &&\n"
              "            ROM(SHOW_WINDOW, window_op_t)(created) == 0) {\n"
              "            window = created;\n            window_request = pending;\n"
              "            return 0;\n        }")),
            ("playback", playback, ("return 1;\n}", "return 0;\n}")),
            ("capture", capture, ("(bits & 0x0Fu) == 0x0Du", "(bits & 0x0Fu) != 0")),
            ("draw_preemption", draw_preemption, ("if (!may_draw(pending, owned)) {", "if (0) {")),
            ("shutdown", shutdown, ("0x4040u", "0u")),
            ("guards_and_ownership", guards_and_ownership,
             ("!retired && (!manager_alive()", "0 && (!manager_alive()")),
            ("registration_race", registration_race,
             ("WORD(CTRL_PREFILTER) == (uintptr_t)expected", "((void)expected, 1)")),
            ("background_replacement", background_replacement,
             ("!powering_off() && capture_idle() && manager_alive() &&",
              "shooting_background(WORD(GUI_WINDOW_TAIL)) &&")),
            ("stock_modal", stock_modal,
             ("(head == background || (head == window && ram_object(head, 0x30) &&\n"
              "                                    WORD(head + 0x2C) == background))",
              "(head != 0)")),
            ("interleaving", interleaving,
             ("pending != request || !stock_allows_panel() || !capture_idle() ||",
              "pending != request || !capture_idle() ||")),
        ]
        dirs = [directory / f"build{i}" for i in range(len(controls) + 2)]
        for path in dirs:
            path.mkdir()
        built = build(dirs[0])
        assert built == build(dirs[1]), "ARM fixture build did not reproduce"
        for case in cases:
            case(rom, built)
            print(f"PASS {case.__name__}")

        # Mutate only the mapped copies. The source firmware file stays read-only.
        require_rejection(jump_and_restore, "dispatch bypasses the observer",
                          keys.patch(rom, 0xFF90F438, 0xE3A00001), built)
        require_rejection(jump_and_restore, "window deletion skips stock repaint",
                          keys.patch(rom, 0xFF92F14C, 0xE1A00000), built)
        for path, (name, case, mutation) in zip(dirs[2:], controls, strict=True):
            require_rejection(case, name, rom, build(path, mutation))
        code, symbols = built
        version = subprocess.check_output([os.getenv("CROSS", "arm-none-eabi-") + "gcc",
                                           "--version"], text=True, timeout=10).splitlines()[0]
        print(f"{version}")
        print(f"reproduced {len(code)} B, load + BSS {symbols['_bss_end'] - symbols['_start']} B")
        print(f"SHA-256 {hashlib.sha256(code).hexdigest()}")
        print(f"PASS {len(cases)} scenario groups, {len(controls) + 2} controls rejected")


if __name__ == "__main__":
    main()
