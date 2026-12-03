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
TASK_STACK_SIZE = 0x1000
VX_NAME_RESERVE = 12
CTRL_SLOT, CTRL_DEFAULT = 0x13C4C, 0xFF90FE94
BACKGROUND_DRAW = 0xFF825D18
CREATE, SHOW, DELETE = 0xFF92FD38, 0xFF930130, 0xFF92F0DC
LOCK_WINDOWS = 0xFF930AE0
SLEEP, TASK_DELAY = 0xFFB21D50, 0xFFB363C0
WINDOW_HEAD, WINDOW_TAIL = 0x5C48, 0x5C4C
GUI_MODE, MAIN_STATE = 0x1E90, 0x27160
PANEL_X, PANEL_Y, PANEL_W, PANEL_H = 64, 84, 192, 48
COLS = gui.LCD_STRIDE // 2
FB_BYTES = COLS * gui.LCD_H
BG = b"\x77" * FB_BYTES
JUMP = 0x810
SL_TASK_MAX_STACK = 1024
CTRL_OBSERVER_MAX_STACK = 256
GUI_DRAW_MAX_STACK = 256


def read_su(path):
    out = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        parts = line.strip().split("\t")
        if len(parts) == 3:
            out[parts[0]] = (int(parts[1]), parts[2])
    return out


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
    return ((out / "r78.bin").read_bytes(), (out / "r78.elf").read_bytes(),
            startup.read_syms(out / "r78.syms"), read_su(out / "r78.su"))


def boot(rom, built, create_rc=startup.CANON_TASK_HANDLE):
    code, _, symbols, _ = built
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


STACK_PEAKS = {"sl_task": 0, "ctrl_observer": 0, "gui_draw": 0}


def _track_callback_stack(uc, entry_addr, limit_bytes, peak_key):
    """Track peak SP depth relative to entry SP inside a guest callback."""
    state = {"active": False, "entry_sp": None, "ret_lr": None, "peak": 0}

    def on_entry(u, *_):
        if not state["active"]:
            state["active"] = True
            state["entry_sp"] = u.reg_read(UC_ARM_REG_SP)
            state["ret_lr"] = u.reg_read(UC_ARM_REG_LR)

    def on_code(u, addr, *_):
        if state["active"]:
            if addr == state["ret_lr"]:
                state["active"] = False
                return
            used = state["entry_sp"] - u.reg_read(UC_ARM_REG_SP)
            if used > state["peak"]:
                state["peak"] = used

    h_entry = uc.hook_add(UC_HOOK_CODE, on_entry, begin=entry_addr, end=entry_addr)
    h_all = uc.hook_add(UC_HOOK_CODE, on_code)

    def finish():
        uc.hook_del(h_entry)
        uc.hook_del(h_all)
        if state["peak"] > STACK_PEAKS[peak_key]:
            STACK_PEAKS[peak_key] = state["peak"]
        assert state["peak"] <= limit_bytes, \
            f"{peak_key} stack {state['peak']} B exceeded {limit_bytes} B"
        return state["peak"]

    return finish


class Fixture:
    """Run Canon window/dispatch/flag code; stand in for kernel and display device I/O."""

    def __init__(self, rom, built, lcd_on=True):
        code, _, self.symbols, self.su = built
        uc, self.task_entry = boot(rom, built)
        m = self.m = gui.base_machine(rom, uc=uc)
        m.u.mem_protect(gui.ROM, 0x400000, UC_PROT_READ | UC_PROT_EXEC)
        assert bytes(uc.mem_read(self.symbols["_start"], len(code))) == code, "relocation mismatch"
        # Fill sl_task's 4 KiB stack with VxWorks's 0xEE watermark + 12 B task-name slot.
        m.u.mem_write(TASK_STACK - TASK_STACK_SIZE, b"SilverLanter")
        m.u.mem_write(TASK_STACK - TASK_STACK_SIZE + VX_NAME_RESERVE,
                      b"\xEE" * (TASK_STACK_SIZE - VX_NAME_RESERVE))
        self.task_peak_stack = 0
        self.ctrl_peak_stack = 0
        self.draw_peak_stack = 0
        self.pub_violation = None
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
        m.u.hook_add(UC_HOOK_MEM_WRITE, self._watch_head, begin=WINDOW_HEAD, end=WINDOW_HEAD)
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
        m.wr(0x1175C, DISPLAY_POWER)
        m.wr(DISPLAY_POWER, 5)
        m.wr(DISPLAY_POWER + 8, 0x20)      # TurnDisplayTask display-ready bit 5
        m.wr(DISPLAY_POWER + 0x10, DISPLAY_POWER + 0xC)
        m.call(0xFF849740)                 # [DISPPOW] EnableTurnOnDisplay -> [0x8E78]=0, bit 2 set
        assert m.rd(0x8E78) == 0 and (m.rd(DISPLAY_POWER + 8) & 0x24) == 0x24
        if lcd_on:
            m.call(0xFF8497BC)             # RequestTurnOnDisplay -> sets bit 0, clears bit 1
            m.wr(0x8D68, 1)
        else:
            m.call(0xFF8497E4)             # RequestTurnOffDisplay (real 30D IDLE state)
            m.wr(0x8D68, 0)
        m.wr(0x286E0, CAPTURE)
        m.wr(CAPTURE, 5)
        m.wr(CAPTURE + 8, 0x10C)           # CaptureEventFlag cold-boot idle (0xFF816A08)
        m.wr(CAPTURE + 0x10, CAPTURE + 0xC)
        self.bg_window = m.call(CREATE, (0, 0, 320, 240), (BACKGROUND_DRAW, 0))
        assert self.bg_window == WINDOW
        m.wr(0x1EA0, self.bg_window)
        assert m.call(SHOW, (self.bg_window,)) == 0
        self.stock.clear()

    def service_display_task(self):
        """Model Canon's TurnDisplayTask (0xFF8498A4) transitions on [0x1175C]."""
        flags = self.m.rd(DISPLAY_POWER + 8)
        if self.m.rd(0x8D68) == 0:
            if (flags & 0x25) == 0x25 and self.m.rd(0x8E78) == 0:
                self.m.wr(0x8D68, 1)
                return "on"
        else:
            if flags & 0x12:
                self.m.wr(0x8D68, 0)
                return "off"
        return None

    def _watch_head(self, uc, _access, _addr, _size, value, _data):
        pc = uc.reg_read(UC_ARM_REG_PC)
        if self.symbols["_start"] <= pc < self.symbols["_image_end"]:
            if uc.reg_read(UC_ARM_REG_CPSR) & 0x80 == 0:
                self.pub_violation = "guest updated GUI_WINDOW_HEAD with IRQs enabled"
            elif value and self.m.rd(value + 0x20) == self.symbols["draw_panel"]:
                if (self.m.rd(self.symbols["window"]) != value or
                        self.m.rd(self.symbols["window_request"]) != self.m.rd(value + 0x24)):
                    self.pub_violation = "guest published GUI_WINDOW_HEAD before window handle"

    def stack_used(self, top, size, reserve=0):
        buf = bytes(self.m.u.mem_read(top - size + reserve, size - reserve))
        for idx, b in enumerate(buf):
            if b != 0xEE:
                return (size - reserve) - idx
        return 0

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
        assert self.pub_violation is None, self.pub_violation
        assert self.sleep_ms in (100, 1000) and self.sleep_ticks == self.sleep_ms // 10, \
            "guest task did not yield through Canon msleep"
        assert self.reg(UC_ARM_REG_CPSR) & 0x80 == 0, "guest left IRQs masked"
        assert not self.held, "window or context lock leaked"
        assert bytes(uc.mem_read(TASK_STACK - TASK_STACK_SIZE, VX_NAME_RESERVE)) == b"SilverLanter", \
            "sl_task overwrote VxWorks task-name reserve at bottom of stack"
        used = self.stack_used(TASK_STACK, TASK_STACK_SIZE, VX_NAME_RESERVE)
        self.task_peak_stack = max(self.task_peak_stack, used)
        if used > STACK_PEAKS["sl_task"]:
            STACK_PEAKS["sl_task"] = used
        assert used <= SL_TASK_MAX_STACK, \
            f"sl_task stack watermark {used} B exceeded {SL_TASK_MAX_STACK} B"
        self.guest_context = uc.context_save()
        return self.sleep_ms

    def send(self, command):
        m = self.m
        m.wr(SCRATCH, command)
        m.wr(SCRATCH + 8, 0x8877)
        m.u.reg_write(UC_ARM_REG_R4, 0)
        m.u.reg_write(UC_ARM_REG_R8, SCRATCH + 0x80)
        finish = _track_callback_stack(m.u, self.symbols["observe_command"],
                                       CTRL_OBSERVER_MAX_STACK, "ctrl_observer")
        try:
            m.call(0xFF90F424, stack=(SCRATCH, 0, 0, 0))
        except UcError as err:
            finish()
            raise RuntimeError(f"CtrlSrv failed at {self.reg(UC_ARM_REG_PC):#010x}") from err
        self.ctrl_peak_stack = max(self.ctrl_peak_stack, finish())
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
        finish = _track_callback_stack(self.m.u, self.symbols["draw_panel"],
                                       GUI_DRAW_MAX_STACK, "gui_draw")
        try:
            self.m.call(gui.GUI_REDRAW, (window, x, y, w), (h,), count=600_000)
        finally:
            self.draw_peak_stack = max(self.draw_peak_stack, finish())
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
    f.m.call(0xFF816B70)                 # Canon capture start: clears bit 1, sets bit 0 -> 0x10D
    assert f.m.rd(CAPTURE + 8) == 0x10D
    f.m.u.mem_write(gui.FB, BG)
    f.redraw(guest)
    assert f.frame() == BG, "draw while capture flag was active"
    f.step()
    assert not f.freed and f.m.rd(CAPTURE + 8) == 0x10D, "capture object changed"
    f.m.call(0xFF816B98)                 # Canon capture end: clears bit 0, sets bit 1 -> 0x10E
    assert f.m.rd(CAPTURE + 8) == 0x10E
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
        f.wr(CAPTURE + 8, 0x10D)

    hook = f.m.u.hook_add(UC_HOOK_MEM_WRITE, start_capture, begin=row_end, end=row_end)
    f.redraw(guest)
    f.m.u.hook_del(hook)
    assert f.frame()[row_end - gui.FB] == 0xFF
    assert f.frame()[(PANEL_Y + 1) * COLS:] == BG[(PANEL_Y + 1) * COLS:], "later rows drew after capture"
    f.m.call(0xFF816B98)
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
    for addr, value in ((0x8E78, 1), (CAPTURE + 8, 0x10D), (CAPTURE + 8, 0x104),
                        (0x5C74, 1), (0x5C2C, 1), (0x597C, 1),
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

    # Busy window lock on open must fail cleanly before allocating any heap record.
    f.reject_window_lock = True
    f.press_jump()
    f.step()
    f.reject_window_lock = False
    assert f.frame() == BG, "busy lock on open still drew"
    assert m.rd(heap + 0x20) == baseline and m.rd(WINDOW_HEAD) == f.bg_window, \
        "busy lock on open allocated or published a window"

    # Mid-repaint capture during atomic open_panel must stop after row 0, mark
    # dismissed, and reclaim the record with zero leak on the next idle step.
    row_end = gui.FB + PANEL_Y * COLS + (PANEL_X + PANEL_W) // 2 - 1

    def trigger_capture_once(*_):
        f.wr(CAPTURE + 8, 0x10D)

    cap_hook = m.u.hook_add(UC_HOOK_MEM_WRITE, trigger_capture_once, begin=row_end, end=row_end)
    f.press_jump()
    f.step()
    m.u.hook_del(cap_hook)
    assert f.frame()[(PANEL_Y + 1) * COLS:] == BG[(PANEL_Y + 1) * COLS:], \
        "open_panel kept drawing after mid-repaint capture"
    assert m.rd(heap + 0x20) == baseline - 60 and m.rd(WINDOW_HEAD) != f.bg_window
    m.call(0xFF816B98)
    f.step()
    assert m.rd(heap + 0x20) == baseline, "mid-repaint dismissal leaked native window"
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
            m.call(0xFF816B70)
            assert m.rd(CAPTURE + 8) == 0x10D
            f.step()
            assert m.rd(WINDOW_HEAD) == guest
            m.call(0xFF816B98)
            assert m.rd(CAPTURE + 8) == 0x10E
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


def delete_recycled_window_race(rom, built):
    """Preempt destroy_panel right before LOCK_WINDOWS: Canon deletes the guest
    window and allocates a new stock window at the exact same recycled heap
    address. Atomic ownership verification under GUI_WINDOW_LOCK must leave
    Canon's recycled window intact and retire cleanly."""
    f = Fixture(rom, built)
    m = f.m
    f.install()
    heap = 0x200000
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (heap, heap + 4096)) == 0
    baseline = m.rd(heap + 0x20)
    guest = f.open()
    assert heap <= guest < heap + 4096 and m.rd(heap + 0x20) == baseline - 60

    # Dismiss so the next sl_task step enters destroy_panel -> LOCK_WINDOWS.
    # Pause sl_task right at LOCK_WINDOWS entry (real preemptive context switch),
    # let Canon delete guest and allocate a new stock window at the same recycled
    # heap address, then resume sl_task into destroy_panel -> LOCK_WINDOWS.
    f.send(JUMP)
    raced = {"hit": False}

    def pause_at_lock(uc, *_):
        raced["hit"] = True
        uc.emu_stop()

    hook = m.u.hook_add(UC_HOOK_CODE, pause_at_lock, begin=LOCK_WINDOWS, end=LOCK_WINDOWS)
    m.u.context_restore(f.guest_context)
    m.u.emu_start(f.reg(UC_ARM_REG_PC), 0, count=600_000)
    m.u.hook_del(hook)
    assert raced["hit"] and f.reg(UC_ARM_REG_PC) == LOCK_WINDOWS, \
        "sl_task did not reach LOCK_WINDOWS in destroy_panel"
    f.guest_context = m.u.context_save()

    assert m.call(DELETE, (guest,)) == 0
    # Real Canon LIFO free-list recycles the exact same 48-byte address.
    stock_win = m.call(CREATE, (0, 0, 100, 40), (BACKGROUND_DRAW, 0xCAFE))
    assert stock_win == guest, f"expected recycled handle {guest:#x}, got {stock_win:#x}"
    assert m.call(SHOW, (stock_win,)) == 0

    rc = f.step()
    assert rc == 1000, "guest failed to retire after Canon recycled window address"
    assert m.rd(WINDOW_HEAD) == guest, "destroy_panel unlinked Canon's recycled window"
    assert m.rd(guest) == 0x1234, "destroy_panel zeroed Canon's recycled window tag"
    assert m.rd(guest + 0x20) == BACKGROUND_DRAW and m.rd(guest + 0x24) == 0xCAFE, \
        "destroy_panel corrupted Canon's recycled window"
    assert m.rd(heap + 0x20) == baseline - 60, "destroy_panel freed Canon's recycled window"
    assert m.rd(CTRL_SLOT) == CTRL_DEFAULT, "retired task did not restore factory observer"


def framebuffer_and_rom_guards(rom, built):
    """Reject out-of-SDRAM / kernel / reserve / MMIO / flash framebuffer pointers,
    accept the uncached SDRAM alias, reject invalid lock sentinels, and retire
    without touching CtrlSrv if any R-78 ROM entry word mismatches."""
    f = Fixture(rom, built)
    m = f.m
    # Invalid GUI_WINDOW_LOCK sentinel (7) must prevent observer installation.
    m.wr(0x5C54, 7)
    assert f.step() == 100 and m.rd(CTRL_SLOT) == CTRL_DEFAULT, "installed with sentinel lock"
    m.wr(0x5C54, 0x110204)
    f.install()
    guest = f.open()
    for bad_fb in (0, 7, 0x00001900, 0x0017E000, 0x00179000, 0x1017E000,
                   0x40000000, 0xC0220000, 0xF8000000, 0xFF810000):
        m.wr(gui.CTX + 0x10, bad_fb)
        m.wr(f.symbols["blocked_draw"], 0)
        f.redraw(guest)
        assert m.rd(f.symbols["blocked_draw"]) == m.rd(f.symbols["window_request"]), \
            f"accepted invalid framebuffer {bad_fb:#010x}"
    # Valid uncached SDRAM alias (0x11000000) must draw cleanly.
    uncached_fb = 0x11000000
    m.u.mem_map(uncached_fb, 0x10000)
    m.u.mem_write(uncached_fb, BG)
    m.wr(gui.CTX + 0x10, uncached_fb)
    m.wr(f.symbols["blocked_draw"], 0)
    f.redraw(guest)
    assert bytes(m.u.mem_read(uncached_fb, FB_BYTES)) != BG, "rejected valid uncached SDRAM fb"
    m.wr(gui.CTX + 0x10, gui.FB)

    # Mutated R-78 ROM entry word (NOOP_DRAW, unused during install) must make
    # sl_task retire before installing observer.
    bad_rom = keys.patch(rom, 0xFF92F1BC, 0xE1A00000)
    f2 = Fixture(bad_rom, built)
    assert f2.step() == 1000, "did not retire on R-78 ROM entry mismatch"
    assert f2.m.rd(CTRL_SLOT) == CTRL_DEFAULT, "installed observer despite ROM mismatch"


def stack_headroom_audit(rom, built):
    """Check static .su frame bounds and verify observed dynamic watermarks."""
    _, _, _, su = built
    assert su["draw_panel"][0] <= 80, f"draw_panel frame {su['draw_panel'][0]} B > 80 B"
    assert su["observe_command"][0] <= 32, f"observe_command frame {su['observe_command'][0]} B > 32 B"
    assert su["sl_task"][0] <= 64, f"sl_task frame {su['sl_task'][0]} B > 64 B"
    assert su["sl_boot_c"][0] <= 16, f"sl_boot_c frame {su['sl_boot_c'][0]} B > 16 B"
    assert su["sl_root"][0] <= 64, f"sl_root frame {su['sl_root'][0]} B > 64 B"
    assert all(kind == "static" and sz <= 128 for sz, kind in su.values()), f"bad .su: {su}"
    assert 0 < STACK_PEAKS["sl_task"] <= SL_TASK_MAX_STACK, f"sl_task peak {STACK_PEAKS['sl_task']}"
    assert 0 < STACK_PEAKS["ctrl_observer"] <= CTRL_OBSERVER_MAX_STACK, \
        f"ctrl_observer peak {STACK_PEAKS['ctrl_observer']}"
    assert 0 < STACK_PEAKS["gui_draw"] <= GUI_DRAW_MAX_STACK, \
        f"gui_draw peak {STACK_PEAKS['gui_draw']}"


def idle_lcd_wake_and_sleep(rom, built):
    """Exercise the real EOS 30D cold-boot IDLE state (rear LCD off, [0x8D68]=0,
    [0x8E78]=0, CaptureEventFlag=0x10C): install observer while dark, wake rear
    LCD via 0xFF8497BC on JUMP, sleep back via 0xFF8497E4 only on clean IDLE
    close, leave LCD alone on MENU/capture takeover, and time out cleanly."""
    f = Fixture(rom, built, lcd_on=False)
    m = f.m
    assert m.rd(0x8D68) == 0 and m.rd(0x8E78) == 0 and m.rd(CAPTURE + 8) == 0x10C
    # Observer must install in cold-boot IDLE even when rear LCD is off.
    f.install()

    # A) JUMP in dark IDLE wakes LCD asynchronously, then opens & draws once LCD_ON==1.
    f.press_jump()
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, \
        "opened or drew while LCD was still off"
    assert (m.rd(DISPLAY_POWER + 8) & 3) == 1, "did not call RequestTurnOnDisplay (0xFF8497BC)"
    assert f.service_display_task() == "on" and m.rd(0x8D68) == 1
    f.step()
    guest = m.rd(WINDOW_HEAD)
    assert guest != f.bg_window and f.frame() != BG, "panel failed to open after LCD woke"

    # Closing via second JUMP in IDLE frees window and sleeps rear LCD back off.
    f.press_jump()
    f.step()
    assert f.freed == [guest] and m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG
    assert (m.rd(DISPLAY_POWER + 8) & 3) == 2, "did not call RequestTurnOffDisplay (0xFF8497E4)"
    assert f.service_display_task() == "off" and m.rd(0x8D68) == 0

    # B) Opening from dark IDLE then entering MENU must NOT sleep Canon's LCD.
    f.press_jump()
    f.step()
    assert f.service_display_task() == "on"
    f.step()
    guest2 = m.rd(WINDOW_HEAD)
    assert guest2 != f.bg_window
    f.wr(GUI_MODE, 2)
    f.send(0x802)
    f.step()
    assert f.freed == [guest, guest2]
    assert (m.rd(DISPLAY_POWER + 8) & 3) == 1 and m.rd(0x8D68) == 1, \
        "slept Canon LCD during MENU transition"
    # Return to dark IDLE as Canon's changeMode(0) does.
    f.wr(GUI_MODE, 0)
    m.call(0xFF8497E4)
    assert f.service_display_task() == "off" and m.rd(0x8D68) == 0

    # C) Opening from dark IDLE then taking a photo must NOT sleep Canon's LCD
    #    after capture ends and returns to IDLE (0x10E).
    f.press_jump()
    f.step()
    assert f.service_display_task() == "on"
    f.step()
    guest3 = m.rd(WINDOW_HEAD)
    assert guest3 != f.bg_window
    m.call(0xFF816B70)
    assert m.rd(CAPTURE + 8) == 0x10D
    f.step()
    assert len(f.freed) == 2, "destroyed window during active capture"
    m.call(0xFF816B98)
    assert m.rd(CAPTURE + 8) == 0x10E
    f.step()
    assert f.freed == [guest, guest2, guest3]
    assert (m.rd(DISPLAY_POWER + 8) & 3) == 1 and m.rd(0x8D68) == 1, \
        "slept Canon LCD after capture takeover"

    # D) When LCD is already ON before JUMP, closing via JUMP must NOT sleep it.
    guest4 = f.open()
    f.press_jump()
    f.step()
    assert f.freed == [guest, guest2, guest3, guest4]
    assert (m.rd(DISPLAY_POWER + 8) & 3) == 1 and m.rd(0x8D68) == 1, \
        "slept an LCD that Canon already had on"

    # E) Bounded wake timeout: if LCD refuses to turn on (0x8D68 stays 0),
    #    guest cancels cleanly after 15 polls with zero allocation.
    m.call(0xFF8497E4)
    assert f.service_display_task() == "off" and m.rd(0x8D68) == 0
    alloc_before = f.next_alloc
    f.press_jump()
    f.step()
    assert (m.rd(DISPLAY_POWER + 8) & 3) == 1
    for _ in range(15):
        f.step()
        assert (m.rd(DISPLAY_POWER + 8) & 3) == 1
    f.step()
    assert (m.rd(DISPLAY_POWER + 8) & 3) == 2, "LCD wake timeout did not cancel request"
    assert f.next_alloc == alloc_before and m.rd(WINDOW_HEAD) == f.bg_window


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


def require_build_rejection(name, directory, mutation):
    try:
        build(directory, mutation)
    except subprocess.CalledProcessError:
        print(f"REJECTED {name}: build.sh rejected over-budget frame")
    else:
        raise AssertionError(f"build.sh accepted control for {name}")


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
                 stock_modal, interleaving, native_session, delete_recycled_window_race,
                 framebuffer_and_rom_guards, idle_lcd_wake_and_sleep, failed_start,
                 stack_headroom_audit)
        controls = [
            ("recycled_handle_token", native_session, ("user != pending", "((void)user, 0)")),
            ("fatal_allocator", native_session,
             ("ROM(SL_MM_FN_ALLOC,", "ROM(SL_MM_FN_ALLOC_MEMORY,")),
            ("window_free_leak", native_session,
             ("if (record) {\n        ROM(SL_MM_FN_FREE, void (*)(void *))(record);",
              "if (0 && record) {\n        ROM(SL_MM_FN_FREE, void (*)(void *))(record);")),
            ("draw_blocked_not_recorded", draw_preemption,
             ("blocked_draw = pending;\n                    break;", "break;")),
            ("delete_recycled_race", delete_recycled_window_race,
             ("record = find_owned_window_locked();",
              "record = (native_window *)window;")),
            ("fb_guard_bypass", framebuffer_and_rom_guards,
             ("if (fb & 3u) return 0;",
              "return fb != 0 && fb <= UINTPTR_MAX - FB_BYTES;")),
            ("rom_fingerprint_bypass", framebuffer_and_rom_guards,
             ("if (!r78_rom_verified()) {", "if (0 && !r78_rom_verified()) {")),
            ("publication_order", jump_and_restore,
             ("window_request = pending;\n                window = (uintptr_t)record;\n"
              "                WORD(background + 0x28) = (uintptr_t)record;\n"
              "                WORD(GUI_WINDOW_HEAD) = (uintptr_t)record;",
              "WORD(background + 0x28) = (uintptr_t)record;\n"
              "                WORD(GUI_WINDOW_HEAD) = (uintptr_t)record;\n"
              "                window_request = pending;\n                window = (uintptr_t)record;")),
            ("playback", playback, ("return 1;\n}", "return 0;\n}")),
            ("capture", capture, ("(bits & 0x0Du) == 0x0Cu", "(bits & 0x0Du) != 0")),
            ("q5_capture_polarity_inverted", idle_lcd_wake_and_sleep,
             ("(bits & 0x0Du) == 0x0Cu", "(bits & 0x0Fu) == 0x0Du")),
            ("q5_lcd_disabled_inverted", idle_lcd_wake_and_sleep,
             ("WORD(LCD_DISABLED) != 0", "WORD(LCD_DISABLED) != 1")),
            ("missing_lcd_wake", idle_lcd_wake_and_sleep,
             ("ROM(REQUEST_LCD_ON, void (*)(void))();", "(void)0;")),
            ("spurious_lcd_off_after_capture", idle_lcd_wake_and_sleep,
             ("if (!stock_ok || !cap_ok) clear_lcd_wake();", "(void)0;")),
            ("draw_preemption", draw_preemption, ("if (!may_draw(pending, owned)) {", "if (0) {")),
            ("shutdown", shutdown, ("0x4040u", "0u")),
            ("guards_and_ownership", guards_and_ownership,
             ("!retired && (!manager_alive()", "0 && (!manager_alive()")),
            ("registration_race", registration_race,
             ("WORD(CTRL_PREFILTER) == (uintptr_t)expected", "((void)expected, 1)")),
            ("background_replacement", background_replacement,
             ("if (!manager_alive()) {", "if (!shooting_background(WORD(GUI_WINDOW_TAIL))) {")),
            ("stock_modal", stock_modal,
             ("return guest_window_matches(head, owned, token) &&\n"
              "           WORD(head + 0x28) == 0 && WORD(head + 0x2C) == background &&\n"
              "           WORD(background + 0x28) == head && WORD(background + 0x2C) == 0;",
              "return head != 0 && (owned || token || 1);")),
            ("interleaving", interleaving,
             ("pending != request || !stock_allows_panel() || !lcd_is_on() ||\n"
              "                       !capture_idle() ||",
              "pending != request || !capture_idle() ||")),
        ]
        dirs = [directory / f"build{i}" for i in range(len(controls) + 3)]
        for path in dirs:
            path.mkdir()
        built = build(dirs[0])
        built2 = build(dirs[1])
        assert built[0] == built2[0], "r78.bin did not reproduce byte-for-byte"
        assert built[1] == built2[1], "r78.elf did not reproduce byte-for-byte"
        assert built[2] == built2[2] and built[3] == built2[3], "symbols/.su did not reproduce"
        for case in cases:
            case(rom, built)
            print(f"PASS {case.__name__}")

        # Build-time stack gate control: restoring a 192-byte local row buffer must fail build.sh.
        require_build_rejection(
            "stack_frame_budget", dirs[2],
            ("sl_gui_render_r78_panel_row(j, panel_row, (uint8_t)dark, (uint8_t)light);",
             "volatile uint8_t bloated[SL_GUI_R78_PANEL_WIDTH];\n"
             "                sl_gui_render_r78_panel_row(j, (uint8_t *)(uintptr_t)bloated, (uint8_t)dark, (uint8_t)light);\n"
             "                for (int k = 0; k < SL_GUI_R78_PANEL_WIDTH; ++k) panel_row[k] = bloated[k];"))

        # Mutate only the mapped copies. The source firmware file stays read-only.
        require_rejection(jump_and_restore, "dispatch bypasses the observer",
                          keys.patch(rom, 0xFF90F438, 0xE3A00001), built)
        require_rejection(jump_and_restore, "window deletion skips stock repaint",
                          keys.patch(rom, 0xFF92F984, 0xE1A00000), built)
        for path, (name, case, mutation) in zip(dirs[3:], controls, strict=True):
            require_rejection(case, name, rom, build(path, mutation))
        code, elf, symbols, su = built
        version = subprocess.check_output([os.getenv("CROSS", "arm-none-eabi-") + "gcc",
                                           "--version"], text=True, timeout=10).splitlines()[0]
        print(f"{version}")
        print(f"reproduced BIN {len(code)} B (SHA-256 {hashlib.sha256(code).hexdigest()})")
        print(f"reproduced ELF {len(elf)} B (SHA-256 {hashlib.sha256(elf).hexdigest()})")
        print(f"load + BSS {symbols['_bss_end'] - symbols['_start']} B / 8192 B reserve")
        print("static stack worst frame:", max((v[0], k) for k, v in su.items()),
              f"draw_panel={su['draw_panel'][0]} B observe_command={su['observe_command'][0]} B "
              f"sl_task={su['sl_task'][0]} B")
        print(f"dynamic stack peaks: sl_task={STACK_PEAKS['sl_task']} B / {TASK_STACK_SIZE - VX_NAME_RESERVE} B "
              f"(headroom {TASK_STACK_SIZE - VX_NAME_RESERVE - STACK_PEAKS['sl_task']} B), "
              f"ctrl_observer={STACK_PEAKS['ctrl_observer']} B, gui_draw={STACK_PEAKS['gui_draw']} B")
        print(f"PASS {len(cases)} scenario groups, {len(controls) + 3} controls rejected")


if __name__ == "__main__":
    main()
