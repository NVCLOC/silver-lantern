#!/usr/bin/env python3
"""Exercise the offline R-78 interactive menu (Q6) against EOS 30D 1.0.6 MAIN_FIRMWARE.

Usage (WSL): python3 tools/r78_check.py /path/to/item1_MAIN_FIRMWARE.bin
Builds the offline native R-78 image via payload/r78/build.sh and verifies it in Unicorn.
The GUI state is produced by Canon's own code: the half-height setter 0xFF92921C(1) that
GUI init calls at 0xFF8250B4, then GUI init 0xFF92EDD4, which builds the 720x240 front
surface (0xFF925E7C, display device 0xFFA11C90) and the 720x480 back context (0xFF925F88).
Only allocators, semaphores and display-register helpers are stubbed. GPLv2.
Part of Silver Lantern.
"""
import argparse
import ctypes
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile

from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE, UC_PROT_ALL, UC_PROT_EXEC, UC_PROT_READ, UcError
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
MOD_HEAP = 0x240000
HEAP_MOCK = 0x210000
# Real Canon partitions (0xFFB17E84) start above the fixed mock objects (HEAP_MOCK, WINDOW):
# a module large enough to reach 0x220000 must not overwrite the fixture's background window.
APP_PARTITION = 0x240000
CAPTURE = 0x110000
DISPLAY_POWER = 0x110040
REC_FLAG = 0x110080
REC_QUEUE = 0x1100C0
REC_WAITER = 0x110120
DIR_BASE = 0x138000
SCRATCH = 0x130000
TASK_STACK = 0x160000
TASK_STACK_SIZE = 0x1000
VX_NAME_RESERVE = 12
CTRL_SLOT, CTRL_DEFAULT = 0x13C4C, 0xFF90FE94
BACKGROUND_DRAW = 0xFF825D18
CREATE, SHOW, DELETE = 0xFF92FD38, 0xFF930130, 0xFF92F0DC
# Canon's GUI-mode request: the IDLE handler answers MENU with 0xFF825930(2, 0), which calls the
# MainCtrl callback registered in [0x1E98] (0xFF81B7C4) to post MainCtrl event 6 via 0xFF81B5E4.
GUI_MODE_REQ, GUI_MODE_CB, MAINCTRL_GUI_CB, MAINCTRL_POST = 0xFF825930, 0x1E98, 0xFF81B7C4, 0xFF81B5E4
MENU_USER = 0xCAFE
MENU_POOL = 0x23F000    # Canon's own Menu window record: app heap, outside the guest pools
CAPTURE_START = 0xFF816B70
LOCK_WINDOWS = 0xFF930AE0
SLEEP, TASK_DELAY = 0xFFB21D50, 0xFFB363C0
WINDOW_HEAD, WINDOW_TAIL = 0x5C48, 0x5C4C
GUI_MODE, MAIN_STATE, SHUTTER_STATE = 0x1E90, 0x27160, 0x286C0
HALF_HEIGHT, FRONT_SURFACE, FRONT_CONTEXT, SCANOUT = 0x5C2C, 0x5C1C, 0x5C30, 0x1B900
# Canon-built surfaces. The uncached alias form (p | 0x10000000) + 0x40 is what 0xFFB28BE8
# returns; the two allocations are stubbed at these addresses.
BACK_CTX, FRONT_CTX = gui.CTX, gui.CTX + 0x100
SURFACES = 0x11000000
BACK_FB, FRONT_FB = SURFACES + 0x40, SURFACES + 0x100040
VIEW_W, VIEW_ROWS, ROW = 720, 240, 360
FB_BYTES = ROW * VIEW_ROWS
BG = b"\x77" * FB_BYTES
FRONT_BG = b"\x33" * FB_BYTES
# Panel in window space (720x480) and in back-buffer rows (y >> 1).
PANEL_X, PANEL_Y, PANEL_W, PANEL_H = 64, 48, 592, 384
PANEL_ROW, PANEL_ROWS, PANEL_BYTES = 24, 192, 296
# The guest window itself is the whole overlay (720x480 window space), the panel centred in it.
WIN_RECT = (0, 0, VIEW_W, 2 * VIEW_ROWS)
# State block offsets in `S` (runtime/sl_r78_30d.c).
S_WINDOW, S_WINDOW_REQUEST, S_BLOCKED_DRAW, S_CTRL = 0x00, 0x04, 0x08, 0x30
# q7_ui_state (payload/q7/q7.h) lives at S+0x44: dev_code +0x44, dev_state +0x4E, dev_busy +0x4F.
S_DEV_CODE, S_DEV_STATE, S_DEV_BUSY = 0x44 + 0x44, 0x44 + 0x4E, 0x44 + 0x4F
# Q7b: diagnostic record sys[14] at +0x00, dev_act +0x5D, diag_flags +0x5E (q7.h Q7D_*).
S_DIAG, S_DEV_ACT, S_DIAG_FLAGS = 0x44, 0x44 + 0x5D, 0x44 + 0x5E
S_CUR_TAB = 0x44 + 0x51
# Home tiles (payload/q7/q7.h T_*); Live View is the seventh, footer entry.
T_EMULSION, T_FUSION, T_EXPOSURE, T_LOW_LIGHT, T_DEVELOP, T_SYSTEM, T_LIVE_VIEW = range(7)
TILES = 7
Q7D_LOST, Q7_WHY_REQUEST, Q7_WHY_STOCK = 1 << 23, 0x10, 0x40
THUMB_W, THUMB_H, THUMB_MAGIC = 288, 170, 0x31544C53
SL_OUTPUT = r"A:/SL/(S\d{4}_\d{2}\.(JPG|THM)|Q7DIAG\d{2}\.TXT|LVPRB\d{2}\.BIN)"
# Palette {flag, Y}: flag <= 0x3F is transparent to Canon's encoder 0xFFA112F8 and > 0xEF
# is its top level. Entry 0 (darkest) and 15 (lightest) are transparent, entries 1 and 7
# are lower levels, so the top-level pair is 2 (paper) and 14 (ink); 12 top-level entries.
PALETTE = [(0x00, 0x00), (0x80, 0x10), *[(0xFF, 16 * i) for i in range(2, 7)], (0xA0, 0x70),
           *[(0xFF, 16 * i) for i in range(8, 15)], (0x20, 0xFF)]
PAPER, INK = 0x22, 0xEE
CMD_MENU, JUMP, CMD_SET, CMD_INFO = 0x80F, 0x810, 0x812, 0x829
CMD_DIAL_CW, CMD_DIAL_CCW = 0x82B, 0x82C
CMD_PLAY, CMD_DELETE, CMD_CLOCK_TICK, CMD_SET_IDLE = 0x10000000, 0x10000001, 0x10000006, 0x10000034
CMD_CANON_INTERNAL = 0x10000016   # a CtrlSrv command Canon's IDLE handler ignores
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


def build_module(out, mutant=None):
    """Compile module mutants from a temporary source, leaving the checkout intact."""
    env = dict(os.environ, OUT=str(out))
    env.pop("Q7_TEST_UNIT", None)
    env.pop("Q7_TEST_SOURCE", None)
    if mutant:
        unit, before, after = mutant
        original = (ROOT / f"payload/q7/{unit}.c").read_text(encoding="utf-8")
        assert original.count(before) == 1, before
        changed = out / f"{unit}.c"
        changed.write_text(original.replace(before, after), encoding="utf-8")
        env.update(Q7_TEST_UNIT=unit, Q7_TEST_SOURCE=str(changed))
    subprocess.run(["bash", "payload/q7/build.sh", "--module-only"],
                   cwd=ROOT, env=env, check=True, timeout=60)
    return (out / "SL/ENGINE.BIN").read_bytes()


def build(out, mutant=None, pair_dir=None):
    env = dict(os.environ, OUT=str(out))
    env.pop("R78_TEST_SOURCE", None)
    mod_dir = pair_dir
    if mutant and len(mutant) == 3 and mutant[0] in ("ui", "main", "lab", "lvprobe"):
        mod_dir = out / "q7_mod"
        mod_dir.mkdir(exist_ok=True)
        engine = build_module(mod_dir, mutant)
    else:
        if mod_dir is None:
            mod_dir = out / "q7_mod"
            mod_dir.mkdir(exist_ok=True)
            engine = build_module(mod_dir)
        else:
            engine = (mod_dir / "SL/ENGINE.BIN").read_bytes()
        if mutant:
            before, after = mutant
            code = (ROOT / "runtime/sl_r78_30d.c").read_text(encoding="utf-8")
            assert code.count(before) == 1, before
            source = out / "mutant.c"
            source.write_text(code.replace(before, after), encoding="utf-8")
            env["R78_TEST_SOURCE"] = str(source)
    env["Q7_PAIR_DIR"] = str(mod_dir)
    subprocess.run(["bash", "payload/r78/build.sh"], cwd=ROOT, env=env, check=True, timeout=60)
    return ((out / "r78.bin").read_bytes(), (out / "r78.elf").read_bytes(),
            startup.read_syms(out / "r78.syms"), read_su(out / "r78.su"), engine)


def boot(rom, built, create_rc=startup.CANON_TASK_HANDLE):
    code, _, symbols, _, _ = built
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
        code, _, self.symbols, self.su, self.engine = built
        uc, self.task_entry = boot(rom, built)
        m = self.m = gui.base_machine(rom, uc=uc)
        m.u.mem_protect(gui.ROM, 0x400000, UC_PROT_READ | UC_PROT_EXEC)
        assert bytes(uc.mem_read(self.symbols["_start"], len(code))) == code, "relocation mismatch"
        # App heap [0x200000, 0x400000) for Canon's partition, ENGINE.BIN and the job arena,
        # mapped twice over one host buffer: cached at 0x200000 and DIGIC II's uncached alias
        # at 0x10200000, so a write through either view is visible through the other.
        keep = {}
        for b, e, _ in list(m.u.mem_regions()):
            lo, hi = max(b, 0x200000), min(e + 1, 0x400000)
            if lo < hi:
                keep[lo] = bytes(m.u.mem_read(lo, hi - lo))
                m.u.mem_unmap(lo, hi - lo)
        self.app_ram = ctypes.create_string_buffer(0x200000)
        for alias in (0x200000, 0x10200000):
            m.u.mem_map_ptr(alias, 0x200000, UC_PROT_ALL, ctypes.addressof(self.app_ram))
        for lo, data in keep.items():
            m.u.mem_write(lo, data)
        # Fill sl_task's 4 KiB stack with VxWorks's 0xEE watermark + 12 B task-name slot.
        m.u.mem_write(TASK_STACK - TASK_STACK_SIZE, b"SilverLanter")
        m.u.mem_write(TASK_STACK - TASK_STACK_SIZE + VX_NAME_RESERVE,
                      b"\xEE" * (TASK_STACK_SIZE - VX_NAME_RESERVE))
        self.task_peak_stack = 0
        self.ctrl_peak_stack = 0
        self.draw_peak_stack = 0
        self.pub_violation = None
        for i, (flag, luma) in enumerate(PALETTE):
            m.u.mem_write(gui.YUV_TABLE + i * 4, bytes((flag, luma, 128, 128)))
        # Default to Canon retaining its own palette. Dedicated cases exercise palette writes.
        m.stubs[0xFFA1173C] = lambda _: 0
        self.next_alloc = WINDOW
        self.mod_alloc = MOD_HEAP
        self.freed = []
        self.live = set()
        self.fail_alloc = False
        self.stock = []
        self.jumps = []
        self.held = set()
        self.guest_context = None
        self.sleep_ms = None
        self.sleep_ticks = None
        self.sleep_lr = 0
        self.on_delay = None        # returns True to let a delay pass without pausing sl_task
        self.on_main_post = None    # MainCtrl event-4 (IFControl act) model: (class, copy)
        self.on_alloc = lambda: None
        self.reject_window_lock = False
        self.cache_ops = []
        # Fake FAT16 card behind Canon's FIO wrappers: path -> bytes. Every call below the
        # wrappers asserts that CfProtectOn holds Canon's recorder off the card.
        self.card = {"A:/SL/ENGINE.BIN": bytes(self.engine)}
        self.fds, self.dirs, self.next_fd = {}, {}, 31
        self.card_log = []
        self.card_lost = False      # Canon's own protect handler has taken the card
        self.on_create = lambda path: None
        self.paused = False
        # MainCtrl event 6 (GUI-mode request) posts: (mode, arg, from_guest).
        self.mode_requests = []
        self.pending_modes = []
        self.canon_follows = True   # False models MainCtrl refusing (mode change in progress)
        self.menu_win = None
        self.canon_exit = False     # Canon leaves its Menu on its own at the next follow_canon
        self._mode_lr = 0

        for addr in (0xFFB21A10, 0xFFB21CD8, 0xFFB21D08,
                     0xFFB15C88, 0xFFB16408, 0xFFB1F4C0, 0xFFB162E0, 0xFF8120DC):
            m.stubs[addr] = lambda _: 0
        m.stubs[0xFFB2FE98] = lambda _: (self.cache_ops.append("DC_CLEAN_ALL"), 0)[1]
        m.stubs[0xFFB2FEDC] = lambda _: (self.cache_ops.append("IC_INV_ALL"), 0)[1]
        m.stubs[0xFFB2FEF4] = lambda _: (self.cache_ops.append("DC_CLEAN_INV_ALL"), 0)[1]
        m.stubs[0xFFB4715C] = self._fio_open
        m.stubs[0xFFB46CD4] = self._fio_read
        m.stubs[0xFFB46DC8] = self._fio_close
        m.stubs[0xFFB4716C] = self._fio_creat
        m.stubs[0xFFB46C5C] = self._fio_write
        m.stubs[0xFFB46B90] = self._fio_lseek
        m.stubs[0xFFB46F08] = self._fio_remove
        m.stubs[0xFFB4A268] = self._fio_stat
        m.stubs[0xFFB4A324] = self._opendir
        m.stubs[0xFFB46C50] = self._readdir_ioctl   # real readdir 0xFFB4A2F8 calls this
        m.stubs[0xFFB4A2C0] = self._closedir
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
        m.wr(GUI_MODE_CB, MAINCTRL_GUI_CB)
        m.u.hook_add(UC_HOOK_CODE, self._mainctrl_post, begin=MAINCTRL_POST, end=MAINCTRL_POST)
        m.u.hook_add(UC_HOOK_CODE, self._note_mode_caller, begin=GUI_MODE_REQ, end=GUI_MODE_REQ)
        m.u.hook_add(UC_HOOK_CODE, lambda *_: self._canon_leaves(), begin=CAPTURE_START,
                     end=CAPTURE_START)
        # Mock app-heap object at [0xDFA8] reporting 2.0 MiB free (matches Q6b hardware).
        m.wr(0xDFA8, HEAP_MOCK)
        m.wr(HEAP_MOCK + 0x20, 0x00200000)
        # Parked SRec_Cf recorder objects: [0x280E0] flag (bit 0 set) + [0x27700] queue (recv waiter).
        m.wr(0x1BEC, 0)
        m.wr(0x280E0, REC_FLAG)
        m.wr(REC_FLAG, 5)
        m.wr(REC_FLAG + 8, 3)
        m.wr(REC_FLAG + 0x0C, REC_FLAG + 0x0C)
        m.wr(REC_FLAG + 0x10, REC_FLAG + 0x0C)
        m.wr(0x27700, REC_QUEUE)
        m.wr(REC_QUEUE, 4)
        m.wr(REC_QUEUE + 0x08, REC_QUEUE + 0x08)
        m.wr(REC_QUEUE + 0x0C, REC_QUEUE + 0x08)
        m.wr(REC_QUEUE + 0x10, REC_WAITER)
        m.wr(REC_QUEUE + 0x14, REC_WAITER)
        m.wr(REC_QUEUE + 0x18, 0)
        m.wr(REC_WAITER, REC_QUEUE + 0x10)
        m.wr(REC_WAITER + 4, REC_QUEUE + 0x10)
        m.wr(0x5950, 0x110100)  # CtrlSrv controller-list semaphore
        m.wr(0x5978, 0x110104)  # CtrlSrv command semaphore
        m.wr(0x5958, SCRATCH + 0x30)
        m.wr(SCRATCH + 0x30, 0xFF8249E8)   # Canon IDLE handler
        m.wr(gui.GUI_WIN, 7)
        m.wr(gui.GUI_TASK, 7)
        m.wr(0x5C50, 0x1234)
        self.canon_gui_init()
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
        # Canon's IDLE background 0xFF8251F0: CreateWindow(0, 0, 720, 240 << [0x5C2C]).
        self.bg_window = m.call(CREATE, (0, 0, VIEW_W, VIEW_ROWS << m.rd(HALF_HEIGHT)),
                                (BACKGROUND_DRAW, 0))
        assert self.bg_window == WINDOW
        m.wr(0x1EA0, self.bg_window)
        assert m.call(SHOW, (self.bg_window,)) == 0
        assert self.frame() == BG and self.front() == FRONT_BG
        self.stock.clear()

    def canon_gui_init(self):
        """Run Canon's GUI init with the half-height flag it sets at 0xFF8250B4."""
        m = self.m
        m.u.mem_map(SURFACES, 0x200000)
        contexts, buffers, locks = [FRONT_CTX, BACK_CTX], [FRONT_FB, BACK_FB], [0x110208, 0x110200]
        sizes = []
        saved = m.stubs.copy()

        def surface(_):
            sizes.append(self.reg(UC_ARM_REG_R0))
            return buffers.pop(0)

        def context(_):
            assert self.reg(UC_ARM_REG_R0) == 0x2C
            return contexts.pop(0)

        m.stubs[0xFFB17F1C] = context
        m.stubs[0xFFB28BE8] = surface
        m.stubs[0xFFB4C988] = lambda _: m.u.mem_write(self.reg(UC_ARM_REG_R0),
                                                      bytes([self.reg(UC_ARM_REG_R1) & 0xFF]) *
                                                      self.reg(UC_ARM_REG_R2))
        m.stubs[0xFFB1650C] = lambda _: locks.pop(0)
        m.stubs[0xFFB1E500] = lambda _: 0x110204
        for addr in (0xFFB1195C, 0xFFA148E0, 0xFFA14914, 0xFFA147C4, 0xFFA114AC,
                     0xFFA13D4C, 0xFFA148FC):
            m.stubs[addr] = lambda _: 0
        try:
            for addr in (0x5C28, 0x5C60, 0x5C70, FRONT_SURFACE, FRONT_CONTEXT, 0x5C34):
                m.wr(addr, 0)
            m.call(0xFF92921C, (1,))               # the 1.0.6 GUI init call at 0xFF8250B4
            assert m.call(0xFF92EDD4) == 0, "Canon GUI init failed"
        finally:
            m.stubs = saved
        assert not contexts and not buffers and not locks
        assert sizes == [0x15184, FB_BYTES], f"surface sizes {sizes}"
        m.u.mem_write(BACK_FB, BG)
        m.u.mem_write(FRONT_FB, FRONT_BG)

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
                s_base = self.symbols["S"]
                if (self.m.rd(s_base + S_WINDOW) != value or
                        self.m.rd(s_base + S_WINDOW_REQUEST) != self.m.rd(value + 0x24)):
                    self.pub_violation = "guest published GUI_WINDOW_HEAD before window handle"

    def stack_used(self, top, size, reserve=0):
        buf = bytes(self.m.u.mem_read(top - size + reserve, size - reserve))
        for idx, b in enumerate(buf):
            if b != 0xEE:
                return (size - reserve) - idx
        return 0

    def wr(self, addr, value):
        # Canon leaves its Menu (deleting the Menu window) when the test moves it to another
        # mode, on half-shutter, or when a capture starts; the window goes at the next
        # follow_canon, as Canon's GUI task would, so the guest sees the change first.
        if ((addr == GUI_MODE and value != 2) or (addr == SHUTTER_STATE and value & 7) or
                (addr == CAPTURE + 8 and value & 1)):
            self._canon_leaves(keep_mode=addr == GUI_MODE)
        self.m.wr(addr, value)

    def _canon_leaves(self, keep_mode=False):
        if self.menu_win is not None:
            self.canon_exit = "keep" if keep_mode else "idle"

    def stock_head(self):
        return self.menu_win if self.menu_win is not None else self.bg_window

    def _canon_window_op(self, fn):
        """Canon's Menu window comes from its own heap block, not the guest pools."""
        m, watched = self.m, (0xFFB1E6B0, 0xFFB1E270, 0xFFB17F1C, 0xFFB17F38)
        had = {a for a in watched if a in m.executed}
        saved, busy = m.stubs.copy(), self.reject_window_lock
        m.stubs[0xFFB1E6B0] = lambda _: MENU_POOL
        m.stubs[0xFFB17F38] = lambda _: 0
        self.reject_window_lock = False     # Canon's GUI task waits for the lock
        try:
            return fn()
        finally:
            m.stubs, self.reject_window_lock = saved, busy
            m.executed.difference_update(set(watched) - had)

    def _note_mode_caller(self, *_):
        self._mode_lr = self.reg(UC_ARM_REG_LR)

    def _mainctrl_post(self, uc, *_):
        """Record MainCtrl event-6 posts (GUI-mode requests) and return as the queue post
        would; MainCtrl's own queue is not modelled. Other events run Canon's code."""
        kind, mode, arg = (self.reg(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
        if kind == 4 and self.on_main_post:
            self.on_main_post(mode, arg)
            uc.reg_write(UC_ARM_REG_R0, 0)
            uc.reg_write(UC_ARM_REG_PC, self.reg(UC_ARM_REG_LR))
            return
        if kind != 6:
            return
        guest = self.symbols["_start"] <= self._mode_lr < self.symbols["_image_end"]
        self.mode_requests.append((mode, arg, guest))
        if guest:
            self.pending_modes.append(mode)
        self._mode_lr = 0
        uc.reg_write(UC_ARM_REG_R0, 0)
        uc.reg_write(UC_ARM_REG_PC, self.reg(UC_ARM_REG_LR))

    def _drop_menu(self):
        win, self.menu_win = self.menu_win, None
        assert self._canon_window_op(lambda: self.m.call(DELETE, (win,))) == 0,             "Canon Menu window delete failed"

    def follow_canon(self):
        """Canon's MainCtrl/MPU/GuiMainTask answer to the guest's GUI-mode requests, which run
        at higher priority than sl_task: Menu (mode 2) creates Canon's Menu window over the
        shooting background and turns the LCD on; mode 0 deletes it and IDLE turns it off."""
        m = self.m
        if self.canon_exit and self.menu_win is not None:
            self._drop_menu()
            if self.canon_exit == "idle":
                m.wr(GUI_MODE, 0)
        self.canon_exit = False
        while self.pending_modes:
            mode = self.pending_modes.pop(0)
            if not self.canon_follows:
                continue
            if mode == 2 and m.rd(GUI_MODE) == 0 and self.menu_win is None:
                rows = VIEW_ROWS << m.rd(HALF_HEIGHT)
                self.menu_win = self._canon_window_op(
                    lambda: m.call(CREATE, (0, 0, VIEW_W, rows), (BACKGROUND_DRAW, MENU_USER)))
                assert self.menu_win == MENU_POOL
                assert self._canon_window_op(lambda: m.call(SHOW, (self.menu_win,))) == 0
                assert m.rd(WINDOW_HEAD) == self.menu_win
                m.wr(GUI_MODE, 2)
                if m.rd(0x8D68) == 0:
                    m.call(0xFF8497BC)
                    assert self.service_display_task() == "on"
            elif mode == 0 and m.rd(GUI_MODE) == 2 and self.menu_win is not None:
                self._drop_menu()
                m.wr(GUI_MODE, 0)
                m.call(0xFF8497E4)          # start IDLE mode 0xFF824D64 sleeps the rear LCD
                self.service_display_task()

    def reg(self, register):
        return self.m.u.reg_read(register)

    @property
    def fio_open(self):
        return bool(self.fds or self.dirs)

    def _cstr(self, addr):
        return bytes(self.m.u.mem_read(addr, 96)).split(b"\0")[0].decode("ascii")

    def _card_call(self, name):
        assert (self.m.rd(REC_FLAG + 8) & 1) == 0, f"{name} without CfProtectOn"
        assert not self.card_lost, f"card call {name} after the session was lost"
        self.card_log.append(name)

    def _fio_open(self, _):
        self._card_call("open")
        path = self._cstr(self.reg(UC_ARM_REG_R0))
        assert self.reg(UC_ARM_REG_R1) == 0, f"{path} opened for writing"
        if path not in self.card:
            return 0xFFFFFFFF
        fd, self.next_fd = self.next_fd, self.next_fd + 1
        self.fds[fd] = [path, 0, False]
        return fd

    def _fio_creat(self, _):
        self._card_call("creat")
        path = self._cstr(self.reg(UC_ARM_REG_R0))
        assert re.fullmatch(SL_OUTPUT, path), f"created {path}"
        assert path not in self.card, f"output {path} was not exclusive"
        assert self.reg(UC_ARM_REG_R1) == 0x1A4
        self.card[path] = b""
        fd, self.next_fd = self.next_fd, self.next_fd + 1
        self.fds[fd] = [path, 0, True]
        self.on_create(path)
        return fd

    def _fio_read(self, _):
        self._card_call("read")
        fd, dst, want = (self.reg(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
        path, pos, writing = self.fds[fd]
        assert not writing and 0 < want <= 4096
        assert (dst & 0x10000000) == 0x10000000, "FIO_ReadFile did not use uncached DMA alias"
        chunk = self.card[path][pos:pos + want]
        if chunk:
            self.m.u.mem_write(dst & ~0x10000000, chunk)
            self.fds[fd][1] += len(chunk)
        return len(chunk)

    def _fio_write(self, _):
        self._card_call("write")
        fd, src, n = (self.reg(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
        path, pos, writing = self.fds[fd]
        assert writing and re.fullmatch(SL_OUTPUT, path), f"write to {path}"
        assert (src & 0x10000000) == 0x10000000, "FIO_WriteFile did not use uncached DMA alias"
        self.card[path] += bytes(self.m.u.mem_read(src & ~0x10000000, n))
        return n

    def _fio_lseek(self, _):
        self._card_call("lseek")
        fd, off, whence = (self.reg(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
        assert whence == 0 and not self.fds[fd][2]
        self.fds[fd][1] = off
        return off

    def _fio_close(self, _):
        self._card_call("close")
        self.fds.pop(self.reg(UC_ARM_REG_R0))
        return 0

    def _fio_remove(self, _):
        self._card_call("remove")
        path = self._cstr(self.reg(UC_ARM_REG_R0))
        assert re.fullmatch(SL_OUTPUT, path), f"removed {path}"
        assert not any(p == path for p, _, _ in self.fds.values()), "removed an open file"
        del self.card[path]
        return 0

    def _fio_stat(self, _):
        self._card_call("stat")
        path, buf = self._cstr(self.reg(UC_ARM_REG_R0)), self.reg(UC_ARM_REG_R1)
        if path not in self.card:
            return 0xFFFFFFFF
        self.wr(buf + 0x14, len(self.card[path]))
        return 0

    def _opendir(self, _):
        self._card_call("opendir")
        path = self._cstr(self.reg(UC_ARM_REG_R0)).rstrip("/")
        names = sorted({k[len(path) + 1:].split("/")[0] for k in self.card
                        if k.startswith(path + "/")})
        if not names:
            return 0
        handle = DIR_BASE + 0x100 * len(self.dirs)
        assert handle not in self.dirs and len(self.dirs) < 4
        self.wr(handle, 0x400 + len(self.dirs))
        self.dirs[handle] = [".", ".."] + names
        return handle

    def _readdir_ioctl(self, _):
        fd, request, handle = (self.reg(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
        assert request == 0x25 and self.m.rd(handle) == fd, "unexpected ioctl"
        self._card_call("readdir")
        if not self.dirs[handle]:
            return 0xFFFFFFFF
        self.m.u.mem_write(handle + 8, self.dirs[handle].pop(0).encode() + b"\0")
        return 0

    def _closedir(self, _):
        self._card_call("closedir")
        self.dirs.pop(self.reg(UC_ARM_REG_R0))
        return 0

    def allocate(self, _):
        sz = self.reg(UC_ARM_REG_R0)
        if sz == 0x30:
            self.on_alloc()
            if self.fail_alloc:
                return 0
            result = self.next_alloc
            assert result not in self.live
            self.live.add(result)
            self.next_alloc += 0x40
            return result
        if self.fail_alloc:
            return 0
        result = self.mod_alloc
        assert result not in self.live
        self.live.add(result)
        return result

    def free(self, _):
        record = self.reg(UC_ARM_REG_R0)
        assert record in self.live, "free of foreign or released block"
        self.live.remove(record)
        if record < MOD_HEAP:
            self.freed.append(record)
            self.m.u.mem_write(record, bytes([0xa5]) * 0x30)
        else:
            self.m.u.mem_write(record, bytes([0xa5]) * 0x40)

    def acquire(self, _):
        lock = self.reg(UC_ARM_REG_R0)
        if lock == 0x110204 and self.reject_window_lock:
            return 1
        assert lock not in self.held
        self.held.add(lock)
        return 0

    def release(self, _):
        lock = self.reg(UC_ARM_REG_R0)
        if lock in (0x110104, 0x110200, 0x110204, 0x110208):
            self.held.remove(lock)
        return 0

    def repaint(self, m):
        """Canon's 0xFF926070 fill in window space; with [0x5C2C] = 1 it maps y' = y >> 1,
        h' = (h + (y & 1)) >> 1 (0xFF926098..0xFF9260A8) onto the 720x240 back buffer."""
        assert self.reg(UC_ARM_REG_R0) == m.rd(0x5C34) == BACK_CTX
        x, y, w = (self.reg(reg) for reg in (UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3))
        h = m.rd(self.reg(UC_ARM_REG_SP))
        hh = m.rd(HALF_HEIGHT)
        assert hh == 1 and not (x & 1 or w & 1) and x + w <= VIEW_W and y + h <= VIEW_ROWS << hh
        self.stock.append((x, y, w, h))
        for j in range(y >> hh, (y >> hh) + ((h + (y & hh)) >> hh)):
            m.u.mem_write(BACK_FB + j * ROW + x // 2, b"\x77" * (w // 2))
        return 0

    def end_dispatch(self, _):
        # The following block handles the next queued message. Return this slice.
        self.m.u.reg_write(UC_ARM_REG_LR, gui.RET)
        return 0

    def note_sleep(self, *_):
        self.sleep_ms = self.reg(UC_ARM_REG_R0)
        self.sleep_lr = self.reg(UC_ARM_REG_LR)

    def pause_guest(self, uc, *_):
        ticks = self.reg(UC_ARM_REG_R0)
        uc.reg_write(UC_ARM_REG_PC, self.reg(UC_ARM_REG_LR))
        uc.reg_write(UC_ARM_REG_R0, 0)
        if self.on_delay and self.on_delay(ticks):
            return                  # a wait inside the step (the E1 probe), not its yield
        self.sleep_ticks = ticks
        uc.emu_stop()

    def step(self, pause=False):
        """Run sl_task to its next msleep. With pause=True a stub has stopped it mid-step
        (as a higher-priority Canon task would preempt it); the context is kept for resume."""
        uc = self.m.u
        if self.guest_context is None:
            uc.reg_write(UC_ARM_REG_SP, TASK_STACK)
            uc.reg_write(UC_ARM_REG_CPSR, self.reg(UC_ARM_REG_CPSR) & ~0x80)
            pc = self.task_entry
        else:
            uc.context_restore(self.guest_context)
            pc = self.reg(UC_ARM_REG_PC)
        self.sleep_ms = self.sleep_ticks = None
        uc.emu_start(pc, 0, count=200_000_000)
        assert self.pub_violation is None, self.pub_violation
        if pause:
            assert self.paused and self.sleep_ms is None, "guest was not preempted mid-step"
            self.paused = False
            self.guest_context = uc.context_save()
            return None
        if not self.card_lost:
            assert not self.fio_open, "guest leaked FIO file descriptor"
            assert (self.m.rd(REC_FLAG + 8) & 1) == 1, "guest leaked CF protection bit 0"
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
        self.follow_canon()
        return self.sleep_ms

    def send(self, command):
        m = self.m
        m.wr(SCRATCH, command)
        m.wr(SCRATCH + 8, 0x8877)
        m.u.reg_write(UC_ARM_REG_R4, 0)
        m.u.reg_write(UC_ARM_REG_R8, SCRATCH + 0x80)
        finish_obs = _track_callback_stack(m.u, self.symbols["observe_command"],
                                           CTRL_OBSERVER_MAX_STACK, "ctrl_observer")
        finish_ctl = _track_callback_stack(m.u, self.symbols["menu_controller"],
                                           CTRL_OBSERVER_MAX_STACK, "ctrl_observer")
        try:
            m.call(0xFF90F424, stack=(SCRATCH, 0, 0, 0))
        except UcError as err:
            finish_obs()
            finish_ctl()
            raise RuntimeError(f"CtrlSrv failed at {self.reg(UC_ARM_REG_PC):#010x}") from err
        self.ctrl_peak_stack = max(self.ctrl_peak_stack, finish_obs(), finish_ctl())
        assert self.reg(UC_ARM_REG_PC) == gui.RET, "CtrlSrv dispatch did not return"
        assert not self.held
        self.follow_canon()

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
        return bytes(self.m.u.mem_read(BACK_FB, FB_BYTES))

    def front(self):
        return bytes(self.m.u.mem_read(FRONT_FB, FB_BYTES))

    def redraw(self, window, x=WIN_RECT[0], y=WIN_RECT[1], w=WIN_RECT[2], h=WIN_RECT[3]):
        finish = _track_callback_stack(self.m.u, self.symbols["draw_panel"],
                                       GUI_DRAW_MAX_STACK, "gui_draw")
        try:
            self.m.call(gui.GUI_REDRAW, (window, x, y, w), (h,), count=3_000_000)
        finally:
            self.draw_peak_stack = max(self.draw_peak_stack, finish())
        assert not self.held
        assert self.m.rd(gui.GUI_TASK) == self.m.rd(gui.GUI_WIN) == 7


def font_table():
    """The shared 5x7 alphabet the Q7 UI module draws with (gui/sl_gui_bitmaps.h, parsed as data)."""
    src = (ROOT / "gui/sl_gui_bitmaps.h").read_text(encoding="utf-8")
    rows = re.findall(r"/\*\s*(\d+) .*?\*/\s*\{((?:0x[0-9A-F]{2},?){7})\}", src)
    assert len(rows) == 95, "FONT_5X7 must cover ASCII 32..126"
    table = {tuple(int(v, 16) for v in row.split(",")): chr(int(code)) for code, row in rows if code != "32"}
    assert len(table) == 94, "two FONT_5X7 glyphs are identical"
    return table


FONT = font_table()


def decode(buf, top, left, count, wide=0, tall=0, paper=PAPER, ink=INK):
    """Read `count` glyph cells back from two-pixel bytes (paper/ink only)."""
    text = []
    for k in range(count):
        x = left + k * (6 << wide)
        rows = []
        for r in range(7):
            for dup in range(1 << tall):
                base = (top + (r << tall) + dup) * ROW + x
                cells = buf[base:base + (6 << wide)]
                assert set(cells) <= {paper, ink}, f"glyph cell at row {top + r} not two-ink"
                assert cells[5 << wide:] == bytes([paper]) * (1 << wide), "missing glyph spacer"
                bits = 0
                for c in range(5):
                    span = cells[c << wide:(c + 1) << wide]
                    assert len(set(span)) == 1, "uneven double-width column"
                    bits |= (16 >> c) if span[0] == ink else 0
                if dup == 0:
                    rows.append(bits)
                else:
                    assert bits == rows[-1], "uneven double-height row"
        text.append(" " if not any(rows) else FONT[tuple(rows)])
    return "".join(text)


def panel_row(frame, row):
    start = (PANEL_ROW + row) * ROW + PANEL_X // 2
    return frame[start:start + PANEL_BYTES]


def assert_own_screen(frame, margin):
    """The guest owns the whole overlay: every byte outside the 592x192 panel is the panel's
    opaque background ink, so none of Canon's Menu (BG) shows around or beneath it."""
    for i, actual in enumerate(frame):
        y, x = divmod(i, ROW)
        if not (PANEL_ROW <= y < PANEL_ROW + PANEL_ROWS and
                PANEL_X // 2 <= x < PANEL_X // 2 + PANEL_BYTES):
            assert actual == margin, f"Canon pixel left at row {y} byte {x}: {actual:#04x}"


def assert_panel(frame, paper=PAPER, ink=INK, tab=0, page=False):
    """Classic two-ink panel: border, header, the six-tile strip with `tab` focused, and the
    Home or page footer."""
    assert_own_screen(frame, paper)
    edge = bytes([ink]) * PANEL_BYTES
    side = bytes([ink]) + bytes([paper]) * (PANEL_BYTES - 2) + bytes([ink])
    for sep in (0, 19, 35, 168, PANEL_ROWS - 1):
        assert panel_row(frame, sep) == edge, f"panel border/divider row {sep}"
    assert panel_row(frame, 20) == side, "panel paper is not the darkest neutral visible entry"
    assert decode(frame, PANEL_ROW + 6, PANEL_X // 2 + 93, 17, paper=ink, ink=paper) == \
        "SILVER LANTERN Q7", "panel header title"
    for ti, name in enumerate(("FILM", "FUSE", "EXPO", "LOW", "DEV", "SYS")):
        tp, ti_ink = (ink, paper) if ti == tab else (paper, ink)
        assert decode(frame, PANEL_ROW + 24, PANEL_X // 2 + 16 + ti * 44 + 4,
                      len(name), paper=tp, ink=ti_ink) == name, f"tile strip {name}"
    footer = "DIAL:NAV SET:EDIT INFO:HOME MENU:EXIT K:" if page else "DIAL:MOVE SET:OPEN MENU:EXIT K:"
    assert decode(frame, PANEL_ROW + 175, PANEL_X // 2 + 8, len(footer), paper=paper, ink=ink) ==         footer, "panel footer"


def focused_row(frame, row, label):
    """A classic list row (Home tile or page option) drawn inverted with its '>' marker."""
    return (decode(frame, row, PANEL_X // 2 + 8, 1, paper=INK, ink=PAPER) == ">" and
            decode(frame, row, PANEL_X // 2 + 18, len(label), paper=INK, ink=PAPER) == label)


def open_tile(f, tile):
    """On Home, turn the Quick Control Dial to `tile` (T_*) and press SET to open its page."""
    focus = f.m.u.mem_read(f.symbols["S"] + S_CUR_TAB, 1)[0]
    for _ in range((tile - focus) % TILES):
        f.send(CMD_DIAL_CW)
    f.send(CMD_SET)


def canon_gui_geometry(rom, built):
    """Canon's GUI init yields [0x5C2C] = 1, a 721/720/240 back context over a 360-byte-row
    uncached buffer, a 720x240 front surface, and a 720x480 IDLE background. Q6 installs,
    opens on it, and leaves Canon's scan-out buffer completely untouched (R-83 removed)."""
    f = Fixture(rom, built)
    m = f.m
    assert m.rd(HALF_HEIGHT) == 1, "Q5b assumed [0x5C2C] == 0"
    assert [m.rd(BACK_CTX + k) for k in (4, 8, 0xC, 0x10)] == [721, VIEW_W, VIEW_ROWS, BACK_FB]
    assert [m.rd(FRONT_CTX + k) for k in (4, 8, 0xC, 0x10)] == [VIEW_W, VIEW_W, VIEW_ROWS, FRONT_FB]
    assert m.rd(FRONT_SURFACE) == m.rd(FRONT_CONTEXT) == FRONT_CTX and m.rd(SCANOUT) == FRONT_FB
    assert m.rd(0x5C34) == BACK_CTX and m.rd(BACK_CTX) == m.rd(FRONT_CTX) == m.rd(gui.GUI_MAGIC)
    assert [m.rd(f.bg_window + k) for k in (0x10, 0x14, 0x18, 0x1C)] == [0, 0, VIEW_W, 480]
    assert gui.u32(rom, 0xFFA11328) == 0xE354003F, "palette encoder opacity threshold moved"
    assert gui.u32(rom, 0xFFA114FC) == 0xE2422080, "palette U offset-128 subtract moved"
    assert gui.u32(rom, 0xFFA11500) == 0xE2433080, "palette V offset-128 subtract moved"
    f.install()
    assert f.front() == FRONT_BG, "Q6 wrote Canon scan-out buffer"
    f.open()
    assert_panel(f.frame())
    assert f.front() == FRONT_BG, "Q6 wrote Canon scan-out buffer while open"


def neutral_chroma_palette(rom, built):
    """INFO-mode neon-green fix (R-26): Canon 0xFFA114AC loads [0x1B908] as
    {alpha, Y, U_off128, V_off128}. Entry 1 (0xFF, 0x00, 0x00, 0x00) has Y=0 but U=-128, V=-128
    (neon green), and entry 3 (0xFF, 0xF8, 0x10, 0xF0) is saturated magenta. visible_inks()
    must pick neutral charcoal (entry 2) and neutral white (entry 14), never green."""
    f = Fixture(rom, built)
    m = f.m
    info_pal = [
        (0x00, 0x00, 0x80, 0x80),  # 0: transparent
        (0xFF, 0x00, 0x00, 0x00),  # 1: neon green (Y=0, U=-128, V=-128) — Q5c trap!
        (0xFF, 0x20, 0x82, 0x7E),  # 2: neutral dark charcoal (|u|+|v|=4)
        (0xFF, 0xF8, 0x10, 0xF0),  # 3: bright magenta (|u|+|v|=224)
        (0xFF, 0x50, 0x80, 0x80),
        (0xFF, 0x60, 0x40, 0x40),  # green mid
        (0xFF, 0x70, 0x80, 0x80),
        (0xA0, 0x70, 0x80, 0x80),
        (0xFF, 0x80, 0x80, 0x80),
        (0xFF, 0x90, 0x80, 0x80),
        (0xFF, 0xA0, 0x80, 0x80),
        (0xFF, 0xB0, 0x80, 0x80),
        (0xFF, 0xC0, 0x80, 0x80),
        (0xFF, 0xD0, 0x80, 0x80),
        (0xFF, 0xE0, 0x7E, 0x82),  # 14: neutral light grey/white (|u|+|v|=4)
        (0x20, 0xFF, 0x80, 0x80),  # 15: transparent
    ]
    for i, entry in enumerate(info_pal):
        m.u.mem_write(gui.YUV_TABLE + i * 4, bytes(entry))
    f.install()
    guest = f.open()
    assert_panel(f.frame(), paper=0x22, ink=0xEE)
    # Fallback pass: if only saturated top-level entries exist, still pick a valid visible pair.
    for i in range(16):
        m.u.mem_write(gui.YUV_TABLE + i * 4, bytes((0xFF, i * 16, 0x00, 0x00)))
    f.redraw(guest)
    assert_panel(f.frame(), paper=0x00, ink=0xFF)


def interactive_menu(rom, built):
    """Exercise the full Q7 4-tab interactive menu through Canon's real CtrlSrv dispatch
    (0xFF90F424 -> 0xFF90ECA4 -> menu_controller -> ENGINE.BIN) and real Canon app heap."""
    f = Fixture(rom, built)
    m = f.m
    heap = APP_PARTITION
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (heap, heap + 0x100000)) == 0
    baseline = m.rd(heap + 0x20)
    f.install()

    # Open with JUMP -> loads ENGINE.BIN via CfProtectOn + SHA-256 + cache flush, links controller.
    f.press_jump()
    f.step()
    assert f.cache_ops == ["DC_CLEAN_INV_ALL", "DC_CLEAN_INV_ALL", "DC_CLEAN_ALL", "IC_INV_ALL"], \
        f"unexpected cache coherence sequence: {f.cache_ops}"
    guest = m.rd(WINDOW_HEAD)
    s_ctrl = f.symbols["S"] + S_CTRL
    assert guest != f.bg_window
    assert m.rd(0x5958) == s_ctrl and m.rd(s_ctrl + 8) == SCRATCH + 0x30, \
        "menu controller not linked ahead of Canon IDLEHandler"
    # Every open starts on Home: the six tiles and Live View, Emulsion focused.
    assert_panel(f.frame(), tab=T_EMULSION)
    home = [(PANEL_ROW + 42 + 16 * i, name) for i, name in enumerate(
        ("EMULSION", "FUSION", "EXPOSURE", "LOW LIGHT", "DEVELOP", "SYSTEM", "LIVE VIEW"))]
    assert focused_row(f.frame(), home[0][0], "EMULSION")
    for row, name in home[1:]:
        assert decode(f.frame(), row, PANEL_X // 2 + 18, len(name)) == name, f"Home lacks {name}"
    for row, name in (home[2], home[6]):
        assert decode(f.frame(), row, PANEL_X // 2 + 150, 11) == "UNAVAILABLE", f"{name} not marked"
    # The dial walks the tiles and wraps (CCW from Emulsion reaches Live View) without
    # reaching Canon IDLEHandler; SET on Live View only explains why it is unavailable.
    m.executed.clear()
    f.send(CMD_DIAL_CCW)
    assert 0xFF8249E8 not in m.executed, "DIAL CCW leaked to Canon IDLEHandler"
    f.step()
    assert_panel(f.frame(), tab=None)
    assert focused_row(f.frame(), home[6][0], "LIVE VIEW")
    opts = m.u.mem_read(f.symbols["S"] + S_DIAG + 0x54, 9)
    f.send(CMD_SET)
    f.send(CMD_SET)
    f.step()
    assert_panel(f.frame(), tab=None, page=True)
    assert focused_row(f.frame(), PANEL_ROW + 42, "LIVE VIEW")
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 150, 11, paper=INK, ink=PAPER) == "UNAVAILABLE"
    # Row 2 is the Film preview option, OFF at first. SET toggles the resident byte
    # q7_ui_state.lv_film (S_DIAG + 0x52) and leaves the Emulsion options alone.
    lv_film = f.symbols["S"] + S_DIAG + 0x52
    assert m.u.mem_read(lv_film, 1) == b"\x00", "Film preview not off at first open"
    f.send(CMD_DIAL_CW)
    f.step()
    assert focused_row(f.frame(), PANEL_ROW + 58, "FILM PREVIEW"), "Film preview row not focused"
    value = decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER)
    assert value == "OFF", f"Film preview shows {value!r} at first open"
    f.send(CMD_SET)
    f.step()
    value = decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER)
    assert value == "ON ", f"SET left Film preview showing {value!r}"
    assert m.u.mem_read(lv_film, 1) == b"\x01", "SET did not turn Film preview on"
    f.send(CMD_SET)
    f.step()
    value = decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER)
    assert value == "OFF", f"second SET left Film preview showing {value!r}"
    assert m.u.mem_read(lv_film, 1) == b"\x00", "SET did not turn Film preview off"
    f.send(CMD_INFO)
    f.send(CMD_DIAL_CW)
    f.step()
    assert_panel(f.frame(), tab=T_EMULSION)
    assert m.u.mem_read(f.symbols["S"] + S_DIAG + 0x54, 9) == opts, "Live View SET changed a setting"

    # SET opens Emulsion. Row 0 (STOCK / STD) highlighted (inverted), Row 1 (GRAIN / OFF) normal.
    f.send(CMD_SET)
    f.step()
    assert_panel(f.frame(), tab=T_EMULSION, page=True)
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 8, 1, paper=INK, ink=PAPER) == ">"
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 18, 5, paper=INK, ink=PAPER) == "STOCK"
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER) == "STD"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 18, 5) == "GRAIN"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 3) == "OFF"

    # DIAL CW moves to row 1 (GRAIN) without reaching Canon IDLEHandler.
    m.executed.clear()
    f.send(CMD_DIAL_CW)
    assert 0xFF8249E8 not in m.executed, "DIAL CW leaked to Canon IDLEHandler"
    f.step()
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 8, 1, paper=INK, ink=PAPER) == ">"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER) == "OFF"

    # SET (0x812) and IDLE SET (0x10000034) both cycle GRAIN: OFF -> FINE -> MED.
    m.executed.clear()
    f.send(CMD_SET)
    assert 0xFF8249E8 not in m.executed, "SET leaked to Canon IDLEHandler"
    f.step()
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 4, paper=INK, ink=PAPER) == "FINE"
    f.send(CMD_SET_IDLE)
    assert 0xFF8249E8 not in m.executed, "IDLE SET leaked to Canon IDLEHandler"
    f.step()
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER) == "MED"

    # Navigate to row 4 (KEEP CR2) and confirm SET cannot unlock it.
    for _ in range(3):
        f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 18, 8, paper=INK, ink=PAPER) == "KEEP CR2"
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 150, 9, paper=INK, ink=PAPER) == "LOCKED ON", \
        "KEEP CR2 setting was mutated"

    # OUTPUT SIZE follows KEEP CR2. SET cycles the single-frame output size.
    f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 122, PANEL_X // 2 + 150, 4, paper=INK, ink=PAPER) == "FAST"
    f.send(CMD_SET)
    f.send(CMD_SET)
    # Wrap CW -> row 0, CCW -> row 5.
    f.send(CMD_DIAL_CW)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 8, 1, paper=INK, ink=PAPER) == ">"
    f.send(CMD_DIAL_CCW)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 122, PANEL_X // 2 + 8, 1, paper=INK, ink=PAPER) == ">"

    # INFO returns to the tiles (Emulsion still focused) without reaching Canon IDLEHandler.
    m.executed.clear()
    f.send(CMD_INFO)
    assert 0xFF8249E8 not in m.executed, "INFO leaked to Canon IDLEHandler"
    f.step()
    assert_panel(f.frame(), tab=T_EMULSION)
    assert focused_row(f.frame(), home[0][0], "EMULSION")

    # Fusion: SET edits HDR -> 3F 1EV.
    open_tile(f, T_FUSION)
    f.step()
    assert_panel(f.frame(), tab=T_FUSION, page=True)
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 18, 3, paper=INK, ink=PAPER) == "HDR"
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER) == "OFF"
    assert decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 18, 5) == "BLEND"
    f.send(CMD_SET)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 150, 6, paper=INK, ink=PAPER) == "3F 1EV"
    # Selecting MULTI-EXP clears HDR automatically (mutual exclusion).
    f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 150, 3) == "OFF"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 2, paper=INK, ink=PAPER) == "2X"

    # Exposure only explains why its controls are unavailable: SET changes nothing.
    f.send(CMD_INFO)
    open_tile(f, T_EXPOSURE)
    opts = m.u.mem_read(f.symbols["S"] + S_DIAG + 0x54, 9)
    for _ in range(3):
        f.send(CMD_SET)
        f.send(CMD_DIAL_CW)
    f.step()
    assert_panel(f.frame(), tab=T_EXPOSURE, page=True)
    for i, name in enumerate(("EV COMP", "METERING", "ZEBRAS")):
        row = PANEL_ROW + 42 + 16 * i
        ink, paper = (PAPER, INK) if i == 0 else (INK, PAPER)
        assert decode(f.frame(), row, PANEL_X // 2 + 18, len(name), paper=paper, ink=ink) == name
        assert decode(f.frame(), row, PANEL_X // 2 + 150, 11, paper=paper, ink=ink) == "UNAVAILABLE"
    assert m.u.mem_read(f.symbols["S"] + S_DIAG + 0x54, 9) == opts, "an unavailable control changed a setting"

    # Low Light: chroma NR cycles OFF -> LOW -> HIGH -> OFF.
    f.send(CMD_INFO)
    open_tile(f, T_LOW_LIGHT)
    f.step()
    assert_panel(f.frame(), tab=T_LOW_LIGHT, page=True)
    for value in ("OFF", "LOW", "HIGH", "OFF"):
        assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 18, 2, paper=INK, ink=PAPER) == "NR"
        assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 150, len(value), paper=INK, ink=PAPER) == value
        f.send(CMD_SET)
        f.step()

    # System: live Canon app-heap free RAM [0xDFA8]+0x20 readout (R-28).
    f.send(CMD_INFO)
    open_tile(f, T_SYSTEM)
    f.step()
    assert_panel(f.frame(), tab=T_SYSTEM, page=True)
    hfree = m.rd(heap + 0x20)
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 10, 21) == \
        f"HEAP {hfree:08X} KB:{hfree >> 10:04X}", "SYS free-heap readout mismatch"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 10, 21) == \
        f"B:{BACK_FB:08X} V:{FRONT_FB:08X}", "SYS buffer readout mismatch"
    # Q7b: the diagnostic record's last two words (no job yet: zero).
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 10, 21) == "H:00000000 W:00000000"

    # Develop: live develop trigger + state + frames readout.
    f.send(CMD_INFO)
    open_tile(f, T_DEVELOP)
    f.step()
    assert_panel(f.frame(), tab=T_DEVELOP, page=True)
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 10, 16, paper=INK, ink=PAPER) == "> DEVELOP LATEST"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 10, 11) == "  VIEW LAST"
    assert decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 10, 13) == "  DEVELOP LAB"   # Q8
    assert decode(f.frame(), PANEL_ROW + 90, PANEL_X // 2 + 10, 29) == "STATE:IDLE CODE:0000 ROW:0000"
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 10, 33) == "OUT:S0000-00 FRAMES:2 KEEP CR2:ON"
    for i, label in enumerate("DTR EPQ VKN".split()):     # Q8: GCS moved to SYS line 6
        assert decode(f.frame(), PANEL_ROW + 122 + 16 * i, PANEL_X // 2 + 10, 32) == \
            " ".join(f"{c}:00000000" for c in label), f"DEV diagnostic line {i}"
    # The dial walks DEVELOP -> VIEW -> LAB and wraps inside the page; CCW returns.
    f.send(CMD_DIAL_CW)
    f.step()
    assert_panel(f.frame(), tab=T_DEVELOP, page=True)
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 10, 16) == "  DEVELOP LATEST"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 10, 11, paper=INK, ink=PAPER) == "> VIEW LAST"
    assert m.u.mem_read(f.symbols["S"] + S_DEV_ACT, 1)[0] == 1
    f.send(CMD_DIAL_CW)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 10, 13, paper=INK, ink=PAPER) == "> DEVELOP LAB"
    assert m.u.mem_read(f.symbols["S"] + S_DEV_ACT, 1)[0] == 2
    f.send(CMD_DIAL_CW)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 10, 16, paper=INK, ink=PAPER) == "> DEVELOP LATEST"
    assert m.u.mem_read(f.symbols["S"] + S_DEV_ACT, 1)[0] == 0
    f.send(CMD_DIAL_CCW)
    f.send(CMD_DIAL_CCW)
    f.send(CMD_INFO)
    f.step()
    assert_panel(f.frame(), tab=T_DEVELOP)
    assert m.u.mem_read(f.symbols["S"] + S_DEV_ACT, 1)[0] == 0, "leaving Develop kept VIEW"
    # OUTPUT SIZE is AUTO again, but MULTI-EXP 2X always develops at FULL, so it reads FULL.
    open_tile(f, T_EMULSION)
    f.send(CMD_DIAL_CCW)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 122, PANEL_X // 2 + 150, 4, paper=INK, ink=PAPER) == "FULL", \
        "OUTPUT SIZE hides that MULTI-EXP develops at FULL"
    f.send(CMD_INFO)
    open_tile(f, T_DEVELOP)
    f.step()
    assert_panel(f.frame(), tab=T_DEVELOP, page=True)
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 10, 16, paper=INK, ink=PAPER) == "> DEVELOP LATEST"

    # MENU closes Silver Lantern cleanly WITHOUT leaking 0x80F to Canon IDLEHandler.
    m.executed.clear()
    f.send(CMD_MENU)
    assert 0xFF8249E8 not in m.executed, "MENU leaked to Canon IDLEHandler while menu was open"
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "MENU did not close panel"
    assert m.rd(0x5958) == SCRATCH + 0x30, "menu controller left linked after MENU close"
    assert m.rd(heap + 0x20) == baseline, "interactive menu leaked heap (window or ENGINE.BIN)"

    # Re-open -> Home with the last tile focused; settings persisted across module reload;
    # PLAY dismisses AND reaches Canon IDLEHandler.
    f.press_jump()
    f.step()
    assert m.rd(0x5958) == s_ctrl
    assert_panel(f.frame(), tab=T_DEVELOP)
    assert focused_row(f.frame(), home[4][0], "DEVELOP")
    f.send(CMD_SET)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 10, 33) == "OUT:S0000-00 FRAMES:2 KEEP CR2:ON"
    m.executed.clear()
    f.send(CMD_PLAY)
    assert 0xFF8249E8 in m.executed, "PLAY was swallowed instead of forwarded to Canon"
    f.wr(GUI_MODE, 1)                   # Canon starts playback, leaving its Menu
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and m.rd(0x5958) == SCRATCH + 0x30
    assert m.rd(heap + 0x20) == baseline, "PLAY close leaked heap"
    assert all(not g or mode != 0 for mode, _, g in f.mode_requests[-1:]),         "guest asked for IDLE although Canon's PLAY ended the session"


def develop_session(rom, built):
    """DEV tab SET runs ENGINE.BIN's develop job on sl_task inside the resident's card
    session, through Canon's own FIO and dirLib wrappers (services == NULL: the module's
    1.0.6 ROM table, fingerprinted on this ROM). Every card call asserts CfProtectOn. The
    job is interrupted at the output create: half-shutter (cancel, partial output removed),
    MENU through Canon's CtrlSrv while sl_task is preempted mid-job (cancel), and Canon's
    protect handler taking the card (lost: no further card call, Canon keeps bit 0). The
    fourth card has no CR2 at all. No pixel is developed here; that is q7_photo_check.
    Q7b: each mode's diagnostic record names the failed condition with Canon's own state
    (half-shutter: STOCK with [0x286C0] = 4; MENU: REQUEST with last command 0x80F; loss:
    LOST), and the next job writes that record to A:/SL/Q7DIAG00.TXT before its own work."""
    cr2 = b"II*\0\x10\0\0\0CR\x02\0" + bytes(8192)
    for mode in ("half_shutter", "menu", "lost", "no_input"):
        f = Fixture(rom, built)
        m = f.m
        heap = APP_PARTITION
        del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
        for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
            m.stubs[addr] = lambda _: 0
        m.wr(0xDFA8, 5)
        assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
        baseline = m.rd(heap + 0x20)
        f.card["A:/DCIM/100CANON/IMG_0002.JPG"] = b"\xff\xd8 not raw"
        f.card["A:/DCIM/099CANON/IMG_9999.CR2"] = cr2
        if mode != "no_input":
            f.card["A:/DCIM/100CANON/IMG_0001.CR2"] = cr2
            f.card["A:/DCIM/100CANON/IMG_0003.CR2"] = cr2
        originals = dict(f.card)
        f.install()
        f.press_jump()
        f.step()
        assert m.rd(WINDOW_HEAD) != f.bg_window
        open_tile(f, T_DEVELOP)
        f.step()
        assert_panel(f.frame(), tab=T_DEVELOP, page=True)
        s = f.symbols["S"]
        created = []

        def on_create(path):
            created.append(path)
            if mode == "half_shutter":
                f.wr(SHUTTER_STATE, 4)
            elif mode == "menu":
                f.paused = True
                m.u.emu_stop()
            elif mode == "lost":               # Canon 0xFF812570: CfProtectOn + [0x1BEC]++
                m.u.mem_write(0x1BEC, bytes([(m.u.mem_read(0x1BEC, 1)[0] + 1) & 0xFF]))
                m.wr(REC_FLAG + 8, m.rd(REC_FLAG + 8) & ~1)
                f.card_lost = True

        f.on_create = on_create
        f.card_log.clear()
        f.send(CMD_SET)                          # "> DEVELOP LATEST"
        if mode == "menu":
            f.step(pause=True)
            assert created == ["A:/SL/S0003_00.JPG"] and len(f.fds) == 2
            assert m.u.mem_read(s + S_DEV_BUSY, 1)[0] == 1
            m.executed.clear()
            f.send(CMD_DIAL_CW)                  # absorbed while busy
            f.send(CMD_MENU)                     # CtrlSrv (25) preempts sl_task (30)
            assert 0xFF8249E8 not in m.executed, "MENU leaked to Canon during a develop"
        f.step()
        code = m.rd(s + S_DEV_CODE)
        state, busy = m.u.mem_read(s + S_DEV_STATE, 2)
        assert busy == 0 and state == 3, (mode, state, busy)
        if mode == "no_input":
            assert code == 0x105 and not created, f"no-CR2 card gave {code:#x}"
        else:
            assert created == ["A:/SL/S0003_00.JPG"], created
        if mode in ("half_shutter", "menu"):
            assert code == 0x107, f"{mode}: develop returned {code:#x}, not Q7_E_CANCEL"
            tail = f.card_log[f.card_log.index("creat") + 1:]
            assert sorted(tail) == ["close", "close", "remove"], tail
            assert f.card == originals, "cancelled develop left output or changed an original"
        if mode == "lost":
            assert code == 0x108, f"lost session returned {code:#x}"
            assert f.card_log[-1] == "creat", f"card calls after loss: {f.card_log}"
            assert m.rd(REC_FLAG + 8) & 1 == 0, "unlock released Canon's own protection"
            assert len(f.fds) == 2
        rec = struct.unpack("<14I", bytes(m.u.mem_read(s + S_DIAG, 56)))
        flags = m.u.mem_read(s + S_DIAG_FLAGS, 1)[0]
        # Q8: bit 0x80 (Q8_OPTS_SET) marks the once-per-boot default preset; Q7D_UNSAVED is bit 0.
        assert flags & 0x7F == 1 and rec[0] & 0xFFFF == code, (mode, flags, hex(rec[0]))
        assert (rec[13] != 0) == (mode != "no_input"), f"{mode}: own window {rec[13]:#x} at the event"
        if mode == "half_shutter":
            assert rec[0] >> 24 & Q7_WHY_STOCK and (rec[9] >> 8) & 0xFF == 4, \
                f"half-shutter record {rec[0]:#010x} GUI {rec[9]:#010x}"
            assert not rec[0] >> 24 & Q7_WHY_REQUEST, "half-shutter recorded a command"
        if mode == "menu":
            assert rec[0] >> 24 & Q7_WHY_REQUEST and rec[7] == CMD_MENU, \
                f"MENU record {rec[0]:#010x} last {rec[7]:#x}"
            assert rec[5] == rec[6] + 1 and rec[8] >> 16 == 2, ("REQUEST/DEV_REQ/COUNTS", rec[5:9])
        if mode == "lost":
            # LOST, no cancel bits; Canon's own LCD flags ride along (here LCD_ON, bit 16).
            assert rec[0] & Q7D_LOST and not rec[0] >> 28, f"lost record {rec[0]:#010x}"
        if mode == "no_input":
            assert rec[0] == 0x105 and rec[1] == 0 and rec[2] >> 16 == 0, "no event expected"
        if mode in ("lost", "no_input"):
            # Panel stays up with the failure on the DEV tab.
            assert decode(f.frame(), PANEL_ROW + 90, PANEL_X // 2 + 10, 19) == \
                f"STATE:ERR CODE:{code:04X}"
            assert decode(f.frame(), PANEL_ROW + 122, PANEL_X // 2 + 10, 10) == f"D:{rec[0]:08X}"
            if mode == "lost":                   # card door closed again: Canon's CfProtectOff
                m.wr(REC_FLAG + 8, m.rd(REC_FLAG + 8) | 1)
                f.card_lost = False
                f.fds.clear()
                del f.card["A:/SL/S0003_00.JPG"]
            if mode == "no_input":               # the next job saves the record first
                f.card_log.clear()
                f.send(CMD_SET)
                f.step()
                assert m.rd(s + S_DEV_CODE) == 0x105
                log = "Q7D1 " + " ".join(f"{w:08X}" for w in rec) + "\r\n"
                assert f.card.pop("A:/SL/Q7DIAG00.TXT", None) == log.encode(), "card log != record"
                assert f.card_log.index("creat") < f.card_log.index("opendir"), f.card_log
            f.send(CMD_MENU)
            f.step()
        if mode == "half_shutter":
            f.step()
            f.wr(SHUTTER_STATE, 0)
            f.step()
        if mode == "menu":
            f.step()
        assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, f"{mode}: panel left open"
        assert m.rd(0x5958) == SCRATCH + 0x30, f"{mode}: controller left linked"
        assert m.rd(heap + 0x20) == baseline, f"{mode}: develop leaked heap"
        assert {k: v for k, v in f.card.items()} == originals, f"{mode}: card changed"
        assert m.rd(REC_FLAG + 8) & 1 == 1 and not f.fio_open


def view_session(rom, built):
    """Q7b VIEW: DEV dial to VIEW LAST, SET loads the newest A:/SL/Snnnn_kk.THM through
    Canon's FIO under the card session, and the resident paints it: rows 2..171, bytes
    4..291, every pixel the nearest live neutral level, never dithered (owner's choice).
    Black is the darkest top-level ink, white the lightest, and a mid sample is one flat
    level. Any navigation key returns to the menu."""
    f = Fixture(rom, built)
    m = f.m
    heap = APP_PARTITION
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
    baseline = m.rd(heap + 0x20)
    # Left half black, right half white; rows 84.. a mid grey that lands between levels.
    pixels = bytes((138 if y >= 84 else 0 if x < THUMB_W // 2 else 255)
                   for y in range(THUMB_H) for x in range(THUMB_W))
    f.card["A:/SL/S0002_07.THM"] = struct.pack("<4I", THUMB_MAGIC, THUMB_W | THUMB_H << 16,
                                               0x000207, 0) + b"\x80" * (THUMB_W * THUMB_H)
    f.card["A:/SL/S0003_01.THM"] = struct.pack("<4I", THUMB_MAGIC, THUMB_W | THUMB_H << 16,
                                               0x000301, 0) + pixels
    originals = dict(f.card)
    f.install()
    f.press_jump()
    f.step()
    open_tile(f, T_DEVELOP)
    f.send(CMD_DIAL_CW)                      # DEVELOP -> VIEW LAST
    f.step()
    f.card_log.clear()
    f.send(CMD_SET)
    f.step()
    s = f.symbols["S"]
    assert m.rd(s + S_DEV_CODE) == 0, f"VIEW returned {m.rd(s + S_DEV_CODE):#x}"
    assert "creat" not in f.card_log and "write" not in f.card_log, f.card_log
    frame = f.frame()
    edge = bytes([INK]) * PANEL_BYTES
    assert panel_row(frame, 0) == edge and panel_row(frame, PANEL_ROWS - 1) == edge
    assert decode(frame, PANEL_ROW + 175, PANEL_X // 2 + 8, 13) == "VIEW S0003-01", "VIEW caption"
    for ty in (0, 41, 83):
        row = panel_row(frame, 2 + ty)
        assert row[:4] == bytes([INK, PAPER, PAPER, PAPER]), f"left frame row {ty}"
        assert row[4:4 + THUMB_W // 2] == bytes([PAPER]) * (THUMB_W // 2), f"black row {ty}"
        assert row[4 + THUMB_W // 2:4 + THUMB_W] == bytes([INK]) * (THUMB_W // 2), f"white row {ty}"
    nibbles = []
    for ty in range(84, 168):
        row = panel_row(frame, 2 + ty)[4:4 + THUMB_W]
        nibbles += [b >> 4 for b in row] + [b & 15 for b in row]
    levels = {v: nibbles.count(v) for v in set(nibbles)}
    assert len(levels) == 1 and set(levels) <= {8, 9}, f"mid-grey is dithered, not one flat ink: {levels}"
    assert panel_row(frame, 2 + THUMB_H)[4:4 + THUMB_W] == bytes([PAPER]) * THUMB_W
    # DIAL returns to the Develop page with VIEW LAST still selected and the result shown.
    f.send(CMD_DIAL_CW)
    f.step()
    assert_panel(f.frame(), tab=T_DEVELOP, page=True)
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 10, 11, paper=INK, ink=PAPER) == "> VIEW LAST"
    assert decode(f.frame(), PANEL_ROW + 90, PANEL_X // 2 + 10, 20) == "STATE:DONE CODE:0000"
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 10, 12) == "OUT:S0003-01"
    f.send(CMD_MENU)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "VIEW: panel left open"
    assert m.rd(heap + 0x20) == baseline, "VIEW leaked heap"
    assert f.card == originals and not f.fio_open, "VIEW changed the card"


def themed_view_session(rom, built, capture=None):
    """Exercise the staged menu theme, color VIEW, and Canon palette replacement."""
    f = Fixture(rom, built)
    m = f.m
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (APP_PARTITION, APP_PARTITION + 0x180000)) == 0
    f.install()
    stock = bytes(m.u.mem_read(gui.YUV_TABLE, 64))
    palette_writes = []

    def display_palette(_):
        palette = bytes(m.u.mem_read(f.reg(UC_ARM_REG_R0), 64))
        palette_writes.append(palette)
        m.u.mem_write(gui.YUV_TABLE, palette)
        return 0

    m.stubs[0xFFA1173C] = display_palette
    f.open()
    f.step()  # repaint through the palette installed after the first complete draw
    assert len(palette_writes) == 1 and palette_writes[-1] != stock, "settings palette was not installed"
    theme = palette_writes[-1]
    assert theme[24] == 0xFF, "amber theme ink missing"
    # Every themed entry is its docs/GUI_DESIGN_SPEC.md section 3 colour in full-range BT.601.
    spec = dict((name, tuple(map(int, rgb))) for name, *rgb in re.findall(
        r"^\| `(\w+)` \| \((\d+), (\d+), (\d+)\) \|",
        (ROOT / "docs/GUI_DESIGN_SPEC.md").read_text(encoding="utf-8"), re.M))
    for i, name in enumerate(("CHARCOAL", "CHARCOAL_2", "CHARCOAL_3", "CHARCOAL_4", "SILVER",
                              "SILVER_DIM", "AMBER", "AMBER_DIM", "RED_DIM", "GREEN_DIM",
                              "CYAN_DIM", "AMBER_BG")):
        r, g, b = spec[name]
        want = (round(0.299 * r + 0.587 * g + 0.114 * b),
                round(128 - 0.168736 * r - 0.331264 * g + 0.5 * b),
                round(128 + 0.5 * r - 0.418688 * g - 0.081312 * b))
        assert tuple(theme[4 * i + 1:4 * i + 4]) == want, f"theme {name} differs from GUI_DESIGN_SPEC"
    # The theme also reaches a JUMP session: f.open() pressed JUMP, which went through
    # Canon's own Menu request (GUI mode 2), and the palette was still installed.
    assert m.rd(GUI_MODE) == 2, "themed session was not a JUMP session in Canon's Menu"
    # Home (GUI_DESIGN_SPEC): large amber title, 2x3 tiles with icons, Emulsion focused,
    # Exposure marked unavailable, Live View entry in the footer.
    panel = f.frame()
    x = PANEL_X // 2
    assert decode(panel, PANEL_ROW + 4, x + 8, 14, wide=1, tall=1,
                  paper=0x11, ink=0x66) == "SILVER LANTERN"
    assert decode(panel, PANEL_ROW + 8, x + 296 - 8 - 24, 4, paper=0x11, ink=0x44) == "Home"
    tiles = ((0x22, 0x66, "Emulsion", "Look & output"), (0x11, 0x44, "Fusion", "HDR & multi-exp"),
             (0x11, 0x44, "Exposure", "Tone & metering"), (0x11, 0x44, "Low Light", "Noise & detail"),
             (0x11, 0x44, "Develop", "Render & review"), (0x11, 0x44, "System", "Status & info"))
    for i, (bg, fg, name, sub) in enumerate(tiles):
        top, left = PANEL_ROW + 27 + 48 * (i // 2), x + 6 + 146 * (i % 2)
        assert panel[(top - 0) * ROW + left] == (0x66 if i == 0 else 0x33), f"{name} tile border"
        assert decode(panel, top + 9, left + 40, len(name), paper=bg, ink=fg) == name, f"tile {name}"
        assert decode(panel, top + 20, left + 40, len(sub), paper=bg, ink=0x55) == sub, f"{name} subtitle"
        icon = b"".join(panel[(top + 10 + k) * ROW + left + 8:(top + 10 + k) * ROW + left + 32] for k in range(24))
        assert set(icon) == {bg, fg}, f"{name} icon not drawn in its tile inks"
    assert decode(panel, PANEL_ROW + 27 + 48 + 31, x + 6 + 40, 11, paper=0x11, ink=0x88) == "Unavailable"
    assert decode(panel, PANEL_ROW + 180, x + 8, 14, paper=0x11, ink=0x55) == "LV unavailable"
    assert decode(panel, PANEL_ROW + 180, x + 176, 19, paper=0x11, ink=0x44) == "Dial move  SET open"
    if capture:
        capture("Home", panel, theme)
    # SET opens Emulsion: page title, its options in the spec's mixed-case labels.
    f.send(CMD_SET)
    f.step()
    panel = f.frame()
    assert decode(panel, PANEL_ROW + 8, x + 296 - 8 - 48, 8, paper=0x11, ink=0x44) == "Emulsion"
    assert decode(panel, PANEL_ROW + 51, x + 13, 10, paper=0x22, ink=0x66) == "Film stock"
    assert decode(panel, PANEL_ROW + 59, x + 13, 26, paper=0x22, ink=0x55) == "Color and tone of the JPEG"
    if capture:
        capture("Emulsion", panel, theme)
    f.send(CMD_INFO)

    palette = bytearray(bytes((255, 0, 128, 128, 255, 255, 128, 128)) + theme[8:])
    palette[::4] = b"\xff" * 16
    palette = bytes(palette)
    n = THUMB_W * THUMB_H
    packed = bytes((0x6A,)) * n
    f.card["A:/SL/S0003_01.THM"] = struct.pack("<4I", THUMB_MAGIC, THUMB_W | THUMB_H << 16,
                                              0x000301, 0x31565559) + b"\x80" * n + palette + packed
    open_tile(f, T_DEVELOP)
    f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    f.step()
    f.step()  # repaint with color indices after the luma frame established ownership
    s = f.symbols["S"]
    assert m.rd(s + S_DEV_CODE) == 0
    assert palette_writes[-1] == palette, "saved color palette was not programmed"
    assert panel_row(f.frame(), 65)[4:4 + THUMB_W] == packed[:THUMB_W], "VIEW lost packed color"
    f.send(CMD_MENU)
    f.step()
    assert m.rd(WINDOW_HEAD) != f.bg_window and palette_writes[-1] == theme, "VIEW did not go back"
    f.send(CMD_MENU)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and palette_writes[-1] == stock, "theme survived exit"

    f.open()
    replacement = bytes((0xFF, 35, 125, 125)) + stock[4:]
    m.u.mem_write(gui.YUV_TABLE, replacement)
    f.send(CMD_MENU)
    f.step()
    assert bytes(m.u.mem_read(gui.YUV_TABLE, 64)) == replacement, "overwrote Canon replacement"

    # Begin a new activation and interrupt before all settings rows have been drawn.
    palette_writes.clear()
    row_end = BACK_FB + PANEL_ROW * ROW + PANEL_X // 2 + PANEL_BYTES - 1

    def interrupt(_uc, _access, _addr, _size, _value, _data):
        if m.rd(WINDOW_HEAD) != f.bg_window:
            f.wr(CAPTURE + 8, 0x10D)

    hook = m.u.hook_add(UC_HOOK_MEM_WRITE, interrupt, begin=row_end, end=row_end)
    f.open()
    m.u.hook_del(hook)
    assert not palette_writes and bytes(m.u.mem_read(gui.YUV_TABLE, 64)) == replacement, \
        "capture interrupted the first draw after its palette had already changed"
    assert m.rd(CAPTURE + 8) == 0x10D
    m.call(0xFF816B98)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window


def lab_session(rom, built):
    """Q8 DEVELOP LAB through the real resident: DEV dial to the third action, SET runs the
    lab job on sl_task inside the card session. Canon's playback photo is read through the
    module's pinned calls (0xFF84144C getter of [0x4198], GetDirNumFromDcfID 0xFFAA0994,
    GetFileNumFromDcfID 0xFFAA092C); the DCF manager's two message routines are stubbed with
    the folder/file Canon would answer. Refusals must leave the card, Canon's overlay
    palette [0x1B908] and the heap exactly as they were:
      - JPEG-only playback photo -> 0x10D NO RAW, naming DDD-FFFF;
      - photo whose CR2 has no preview strip -> 0x10F, palette never programmed;
      - DCF manager NULL ([0xD198] == 0): Canon's routines are never entered (they assert)
        and the lab falls back to the newest CR2 (here the same preview-less CR2)."""
    cr2 = b"II*\0\x10\0\0\0CR\x02\0" + bytes(8192)
    cases = (("noraw", 5, 0x10D, "NO RAW: JPEG ONLY PHOTO 100-0005"),
             ("nopreview", 3, 0x10F, "CR2 HAS NO PREVIEW"),
             ("no_manager", 0, 0x10F, "CR2 HAS NO PREVIEW"))
    for name, photo, code, text in cases:
        f = Fixture(rom, built)
        m = f.m
        heap = APP_PARTITION
        del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
        for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
            m.stubs[addr] = lambda _: 0
        m.wr(0xDFA8, 5)
        assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
        baseline = m.rd(heap + 0x20)
        dcf_calls = []
        m.stubs[0xFFAA0994] = lambda _: (dcf_calls.append("dir"), 100)[1]
        m.stubs[0xFFAA092C] = lambda _: (dcf_calls.append("file"), photo)[1]
        m.wr(0xD198, 0 if name == "no_manager" else 0x2A0000)
        m.wr(0x4198, 0x00640005 if photo == 5 else 0x00640003)
        f.card["A:/DCIM/100CANON/IMG_0003.CR2"] = cr2
        f.card["A:/DCIM/100CANON/IMG_0005.JPG"] = b"\xff\xd8 jpeg only"
        originals = dict(f.card)
        palette = bytes(m.u.mem_read(gui.YUV_TABLE, 64))
        f.install()
        f.press_jump()
        f.step()
        assert m.rd(WINDOW_HEAD) != f.bg_window
        open_tile(f, T_DEVELOP)
        f.send(CMD_DIAL_CW)
        f.send(CMD_DIAL_CW)                  # DEVELOP -> VIEW -> DEVELOP LAB
        f.step()
        assert decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 10, 13, paper=INK, ink=PAPER) \
            == "> DEVELOP LAB", f"{name}: LAB not selected"
        f.card_log.clear()
        f.send(CMD_SET)
        f.step()
        s = f.symbols["S"]
        got = m.rd(s + S_DEV_CODE) & 0xFFFF
        assert "creat" not in f.card_log and "write" not in f.card_log, (name, f.card_log)
        assert bytes(m.u.mem_read(gui.YUV_TABLE, 64)) == palette, f"{name}: palette changed"
        want_calls = [] if name == "no_manager" else ["dir", "file"]
        assert dcf_calls == want_calls, f"{name}: DCF calls {dcf_calls}"
        assert got == code, f"{name}: code {got:#x}"
        assert decode(f.frame(), PANEL_ROW + 90, PANEL_X // 2 + 10, 19) == \
            f"STATE:ERR CODE:{code:04X}", f"{name}: state line"
        assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 10, len(text)) == text, \
            f"{name}: error line"
        f.send(CMD_MENU)
        f.step()
        assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, f"{name}: panel left open"
        assert m.rd(heap + 0x20) == baseline, f"{name}: lab leaked heap"
        assert f.card == originals and not f.fio_open, f"{name}: lab changed the card"


def _synth_30d_cr2():
    """Minimal valid EOS 30D CR2 with Exif/MakerNote SensorInfo crop, a 384x256 uncompressed
    IFD2 strip (4 vivid quadrants), and a valid 2-component 12-bit LJPEG IFD3 header so
    sl_cr2src_probe and q8_preview_load execute end to end in Unicorn without private data."""
    def entry(tag, typ, cnt, val):
        return struct.pack("<HHII", tag, typ, cnt, val)
    make = b"Canon\x00"
    model = b"Canon EOS 30D\x00"
    ifd0_off, make_off, model_off = 0x10, 0x60, 0x68
    exif_off, mn_off, si_off = 0x80, 0xA0, 0xC0
    ifd1_off, ifd2_off, ifd3_off = 0xF0, 0x110, 0x170
    slices_off, raw_off, strip_off = 0x1C0, 0x1E0, 0x300
    strip_len = 384 * 256 * 3
    # Minimal 2-table DHT (DC 0 and DC 1, 1 symbol each) + SOF3 (12-bit, 2360x1798, 2 comps) + SOS
    dht_tbl0 = bytes([0x00]) + bytes([1] + [0] * 15) + bytes([0])
    dht_tbl1 = bytes([0x01]) + bytes([1] + [0] * 15) + bytes([0])
    dht_body = dht_tbl0 + dht_tbl1
    dht = b"\xFF\xC4" + struct.pack(">H", len(dht_body) + 2) + dht_body
    sof3_body = struct.pack(">BHHB", 12, 2360, 1798, 2) + bytes([1, 0x11, 0, 2, 0x11, 0])
    sof3 = b"\xFF\xC3" + struct.pack(">H", len(sof3_body) + 2) + sof3_body
    sos_body = bytes([2, 1, 0, 2, 0x10, 1, 0, 0])
    sos = b"\xFF\xDA" + struct.pack(">H", len(sos_body) + 2) + sos_body
    ljpeg = b"\xFF\xD8" + dht + sof3 + sos + b"\x00\x00\xFF\xD9"

    buf = bytearray(strip_off + strip_len)
    buf[0:16] = b"II*\x00" + struct.pack("<I", ifd0_off) + b"CR\x02\x00" + struct.pack("<I", ifd3_off)
    buf[make_off:make_off + len(make)] = make
    buf[model_off:model_off + len(model)] = model
    ifd0 = (struct.pack("<H", 4) +
            entry(0x010F, 2, len(make), make_off) +
            entry(0x0110, 2, len(model), model_off) +
            entry(0x0112, 3, 1, 1) +
            entry(0x8769, 4, 1, exif_off) +
            struct.pack("<I", ifd1_off))
    buf[ifd0_off:ifd0_off + len(ifd0)] = ifd0
    exif = struct.pack("<H", 1) + entry(0x927C, 7, 32, mn_off) + struct.pack("<I", 0)
    buf[exif_off:exif_off + len(exif)] = exif
    mn = struct.pack("<H", 1) + entry(0x00E0, 3, 13, si_off) + struct.pack("<I", 0)
    buf[mn_off:mn_off + len(mn)] = mn
    # SensorInfo (13 uint16s): words 5..8 are crop_l=84, crop_t=23, crop_r=3587, crop_b=2358 (30D active area)
    si = struct.pack("<13H", 26, 3596, 2360, 0, 0, 84, 23, 3587, 2358, 0, 0, 0, 0)
    buf[si_off:si_off + len(si)] = si
    ifd1 = struct.pack("<H", 1) + entry(0x0201, 4, 1, 0) + struct.pack("<I", ifd2_off)
    buf[ifd1_off:ifd1_off + len(ifd1)] = ifd1
    ifd2 = (struct.pack("<H", 6) +
            entry(256, 3, 1, 384) +
            entry(257, 3, 1, 256) +
            entry(259, 3, 1, 6) +
            entry(273, 4, 1, strip_off) +
            entry(277, 3, 1, 3) +
            entry(279, 4, 1, strip_len) +
            struct.pack("<I", ifd3_off))
    buf[ifd2_off:ifd2_off + len(ifd2)] = ifd2
    buf[slices_off:slices_off + 6] = struct.pack("<3H", 1, 1798, 1798)
    buf[raw_off:raw_off + len(ljpeg)] = ljpeg
    ifd3 = (struct.pack("<H", 4) +
            entry(259, 3, 1, 6) +
            entry(273, 4, 1, raw_off) +
            entry(279, 4, 1, len(ljpeg)) +
            entry(0xC640, 3, 3, slices_off) +
            struct.pack("<I", 0))
    buf[ifd3_off:ifd3_off + len(ifd3)] = ifd3
    # 4 distinct quadrants: red-orange, green-cyan, deep blue, warm gold.
    top_row = bytes([210, 70, 40]) * 192 + bytes([40, 195, 160]) * 192
    bot_row = bytes([45, 75, 215]) * 192 + bytes([215, 185, 65]) * 192
    for y in range(128):
        o = strip_off + y * 384 * 3
        buf[o:o + 384 * 3] = top_row
    for y in range(128, 256):
        o = strip_off + y * 384 * 3
        buf[o:o + 384 * 3] = bot_row
    return bytes(buf)


def lab_preview_session(rom, built):
    """Q8.3 Develop Lab full preview lifecycle through the real resident and Canon 1.0.6 ROM:
    regression for the physical white-preview / unpainted-SET / INFO-no-repaint bugs.
    Part 1 (live preview): middle of 3 RAW+JPEG pairs (101-2762), verifies paint_lab paints
    VRAM rows 2..171 (never leaving DEV tab under the lab palette), SetYUVPaletteToDisplayDevice
    programs [0x1B908], CMD_CLOCK_TICK (0x10000006) survives cleanly, INFO immediately repaints
    the highlighted field, dial -> BRIDGE ignores early SET then paints BRIDGE, and MENU
    cancels cleanly while restoring Canon's palette, window, heap and card.
    Part 2 (blocked repaint): simulating a failed repaint fails closed with Q8_E_DISPLAY (0x113),
    leaves Canon's palette untouched, rejects SET, and writes nothing to the card."""
    cr2 = _synth_30d_cr2()

    def setup():
        f = Fixture(rom, built)
        m = f.m
        heap = APP_PARTITION
        del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
        for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
            m.stubs[addr] = lambda _: 0
        m.wr(0xDFA8, 5)
        assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
        baseline = m.rd(heap + 0x20)
        m.stubs[0xFFAA0994] = lambda _: 101
        m.stubs[0xFFAA092C] = lambda _: 2762
        pal_calls = []
        def stub_pal(_):
            data = bytes(m.u.mem_read(f.reg(UC_ARM_REG_R0), 64))
            m.u.mem_write(gui.YUV_TABLE, data)
            pal_calls.append(data)
            return 0
        m.wr(0xD198, 0x2A0000)
        m.wr(0x4198, 0x00650ACA)
        for num in (2761, 2762, 2763):
            f.card[f"A:/DCIM/101CANON/_MG_{num}.CR2"] = cr2
            f.card[f"A:/DCIM/101CANON/_MG_{num}.JPG"] = b"\xff\xd8\xff\xd9"
        originals = dict(f.card)
        palette = bytes(m.u.mem_read(gui.YUV_TABLE, 64))
        f.install()
        # Enter via Canon Menu -> DELETE (the canonical full-control path).
        m.wr(GUI_MODE, 2)
        f.send(CMD_DELETE)
        f.step()
        assert m.rd(WINDOW_HEAD) != f.bg_window
        open_tile(f, T_DEVELOP)
        f.send(CMD_DIAL_CW)
        f.send(CMD_DIAL_CW)
        f.step()
        assert decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 10, 13, paper=INK, ink=PAPER) \
            == "> DEVELOP LAB"
        m.stubs[0xFFA1173C] = stub_pal
        return f, m, heap, baseline, pal_calls, originals, palette

    def run_to_yield(f):
        uc = f.m.u
        uc.context_restore(f.guest_context)
        f.sleep_ms = f.sleep_ticks = None
        uc.emu_start(f.reg(UC_ARM_REG_PC), 0, count=200_000_000)
        assert f.pub_violation is None, f.pub_violation
        f.guest_context = uc.context_save()
        return f.sleep_ms

    # Part 1: full live preview, clock tick, INFO repaint, dial + early SET refusal, MENU cancel.
    f, m, heap, baseline, pal_calls, originals, palette = setup()
    s = f.symbols["S"]
    f.card_log.clear()
    f.send(CMD_SET)
    for _ in range(64):
        ms = run_to_yield(f)
        if pal_calls:
            break
        assert ms == 10, f"lab exited prematurely before first preview: sleep={ms} code={m.rd(s + S_DEV_CODE):#x}"
    assert len(pal_calls) == 1, f"expected first palette call, got {len(pal_calls)}"
    dev_prog = struct.unpack("<H", m.u.mem_read(s + 0x44 + 76, 2))[0]
    assert dev_prog == 0, f"IFD2 load leaked dev_prog={dev_prog} (white-preview regression!)"
    fr = f.frame()
    # Prove paint_lab actually painted VRAM (lab palette: bg=0x00, fg=0x11).
    assert decode(fr, PANEL_ROW + 175, PANEL_X // 2 + 4, 3, paper=0x11, ink=0x00) == "STD", \
        "lab caption STD not highlighted in VRAM (paint_lab did not run!)"
    assert decode(fr, PANEL_ROW + 175, PANEL_X // 2 + 54, 3, paper=0x00, ink=0x11) == "OFF"
    assert decode(fr, PANEL_ROW + 175, PANEL_X // 2 + 92, 5, paper=0x00, ink=0x11) == "SYNC0"
    assert decode(fr, PANEL_ROW + 175, PANEL_X // 2 + 137, 8, paper=0x00, ink=0x11) == "101-2762"
    # Photo area rows 2..171 must contain quantized image indices (>= 2), not DEV tab title bar.
    photo_top = panel_row(fr, 10)[4:4 + THUMB_W]
    photo_bot = panel_row(fr, 140)[4:4 + THUMB_W]
    assert photo_top[:140] != photo_top[148:] and photo_top != photo_bot, \
        "preview photo quadrants did not paint into VRAM"
    assert any((b >> 4) >= 2 or (b & 15) >= 2 for b in photo_top), "photo area has no image colors"
    # No dithering: both screen pixels of every preview pixel carry the same palette index.
    photo = b"".join(panel_row(fr, 2 + y)[4:4 + THUMB_W] for y in range(THUMB_H))
    assert all(b >> 4 == b & 15 for b in photo), "Develop Lab preview is dithered"
    # Q7c clock tick (0x10000006) during lab preview must not cancel or disturb it.
    req_before = m.rd(s + 0x44 + 0x38)
    f.send(CMD_CLOCK_TICK)
    assert m.rd(s + 0x44 + 0x38) == req_before, "clock tick cancelled lab preview"
    assert run_to_yield(f) == 10 and m.u.mem_read(s + S_DEV_BUSY, 1)[0] == 1
    # INFO must immediately repaint the control strip with GLITCH highlighted.
    draws_before = m.rd(s + 0x18)
    f.send(CMD_INFO)
    assert run_to_yield(f) == 10
    assert m.rd(s + 0x18) == draws_before + 1, "INFO in Develop Lab did not trigger a repaint"
    fr2 = f.frame()
    assert decode(fr2, PANEL_ROW + 175, PANEL_X // 2 + 4, 3, paper=0x00, ink=0x11) == "STD"
    assert decode(fr2, PANEL_ROW + 175, PANEL_X // 2 + 54, 3, paper=0x11, ink=0x00) == "OFF", \
        "INFO did not highlight GLITCH field in VRAM"
    # Dial GLITCH OFF -> BRIDGE; immediate early SET before render must be ignored.
    f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    for _ in range(16):
        ms = run_to_yield(f)
        if len(pal_calls) >= 2:
            break
        assert ms == 10, f"early SET committed or cancelled before BRIDGE rendered (ms={ms})"
    assert len(pal_calls) == 2, "dial to BRIDGE did not render and program palette"
    assert "creat" not in f.card_log, f"early SET created a file: {f.card_log}"
    fr3 = f.frame()
    assert decode(fr3, PANEL_ROW + 175, PANEL_X // 2 + 54, 6, paper=0x11, ink=0x00) == "BRIDGE"
    assert panel_row(fr3, 10)[4:4 + THUMB_W] != photo_top, "BRIDGE did not change painted preview"
    # MENU cancels cleanly and restores Canon's palette, window, heap, and card.
    f.send(CMD_MENU)
    for _ in range(8):
        if run_to_yield(f) == 100:
            break
    assert m.rd(s + S_DEV_CODE) == 0x107
    assert bytes(m.u.mem_read(gui.YUV_TABLE, 64)) == palette, "MENU cancel left lab palette active"
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "panel left open after lab cancel"
    assert m.rd(heap + 0x20) == baseline, "lab preview leaked heap"
    assert f.card == originals and not f.fio_open and "creat" not in f.card_log

    # Part 2: blocked repaint -> fails closed with Q8_E_DISPLAY (0x113), palette untouched, SET rejected.
    f, m, heap, baseline, pal_calls, originals, palette = setup()
    s = f.symbols["S"]
    f.card_log.clear()
    # Reject window lock as soon as the first preview repaint is attempted (after busy repaint).
    f.send(CMD_SET)
    assert run_to_yield(f) == 10             # first IFD2 read yield (busy repaint already ran)
    f.reject_window_lock = True
    for _ in range(64):
        ms = run_to_yield(f)
        if ms == 100:
            break
    assert m.rd(s + S_DEV_CODE) == 0x113, f"blocked paint returned {m.rd(s + S_DEV_CODE):#x}, want 0x113"
    assert not pal_calls and bytes(m.u.mem_read(gui.YUV_TABLE, 64)) == palette, \
        "blocked paint modified Canon's palette"
    assert "creat" not in f.card_log and f.card == originals
    f.reject_window_lock = False
    f.send(CMD_DIAL_CCW)                     # repaint the Develop page (stays on it)
    f.send(CMD_DIAL_CW)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 90, PANEL_X // 2 + 10, 19) == "STATE:ERR CODE:0113", \
        "blocked paint state line missing"
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 10, 22) == "PREVIEW DISPLAY FAILED", \
        "blocked paint error text missing"
    f.send(CMD_MENU)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG
    assert m.rd(heap + 0x20) == baseline

    lab_full_colour(setup, run_to_yield)


# Canon's image plane (RESEARCH 4ao): 0xFFA12F08 latches (buffer, x, y, w, h, cb, arg) at
# 0x1BAEC.., 0xFFA13074 requests layer state 2, and the commit 0xFFA12BC0 writes the layer byte
# [0x8D66] (0xF5 for a 0xFFA12F08 request, 0x0A for state 2). Modelled at those three entries.
PLANE_ADDR, PLANE_LAYER = 0x1BAEC, 0x8D66
PLANE_W, PLANE_H, PLANE_STRIDE = 704, 240, 1080
CANON_VRAM = 0x10600040                 # the buffer playback left on the plane


def plane_rgb(buf):
    """Decode a U Y0 V Y1 Y2 Y3 (signed U/V, BT.601 full range) frame to rows of RGB."""
    out = []
    for y in range(PLANE_H):
        row = []
        line = buf[y * PLANE_STRIDE:(y + 1) * PLANE_STRIDE]
        for x in range(0, PLANE_W, 4):
            u, v = [c - 256 if c > 127 else c for c in (line[x * 3 // 2], line[x * 3 // 2 + 2])]
            for luma in (line[x * 3 // 2 + 1], *line[x * 3 // 2 + 3:x * 3 // 2 + 6]):
                row.append(tuple(max(0, min(255, round(c))) for c in (
                    luma + 1.402 * v, luma - 0.344 * u - 0.714 * v, luma + 1.772 * u)))
        out.append(row)
    return out


def lab_full_colour(setup, run_to_yield):
    """COLOR FULL: the lab render goes to Canon's image plane in full colour, the overlay's
    photo window turns transparent over it, COLOR 16 hands the plane back to Canon's buffer
    and layer state and repaints the 16-colour preview of the same render, and MENU restores
    Canon's plane before the buffer returns to the heap."""
    f, m, heap, baseline, pal_calls, originals, palette = setup()
    s = f.symbols["S"]
    canon = [CANON_VRAM, 0, 0, PLANE_W, PLANE_H]
    for i, v in enumerate(canon):
        m.wr(PLANE_ADDR + 4 * i, v)
    m.u.mem_write(PLANE_LAYER, b"\x0A")
    calls, commits, state = [], [], {"req": 0}

    def stub_set(_):
        sp = f.reg(UC_ARM_REG_SP)
        args = [f.reg(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)]
        args += [m.rd(sp + 4 * i) for i in range(3)]
        own = args[0] != CANON_VRAM
        frame = bytes(m.u.mem_read(args[0] & ~0x10000000, PLANE_H * PLANE_STRIDE)) if own else None
        for i in range(5):
            m.wr(PLANE_ADDR + 4 * i, args[i])
        state["req"] = 1
        calls.append((args, frame))
        return 0

    def stub_state2(_):
        state["req"] = 2
        return 0

    def stub_commit(_):
        m.u.mem_write(PLANE_LAYER, b"\xF5" if state["req"] == 1 else b"\x0A")
        commits.append(m.rd(PLANE_ADDR))
        state["req"] = 0
        return 0

    m.stubs[0xFFA12F08], m.stubs[0xFFA13074], m.stubs[0xFFA12BC0] = stub_set, stub_state2, stub_commit

    def run_until(done, what):
        for _ in range(64):
            ms = run_to_yield(f)
            if done():
                return
            assert ms in (10, 50), f"{what}: sleep={ms} code={m.rd(s + S_DEV_CODE):#x}"
        raise AssertionError(f"{what} never happened")

    def photo(fr):
        return b"".join(panel_row(fr, 2 + y)[4:4 + THUMB_W] for y in range(THUMB_H))

    f.card_log.clear()
    f.send(CMD_SET)
    run_until(lambda: pal_calls, "first FULL preview")
    (args, full_frame), = calls
    assert args[0] & 0x10000000 and args[1:] == [0, 0, PLANE_W, PLANE_H, 0, 0], \
        f"image plane request {[hex(a) for a in args]}"
    assert commits == [args[0]] and m.u.mem_read(PLANE_LAYER, 1) == b"\xF5", "plane not committed"
    assert pal_calls[0][8] == 0x00 and pal_calls[0][0] >= 0xF0 and pal_calls[0][4] >= 0xF0, \
        "FULL palette: entry 2 must be transparent, black and white opaque"
    fr = f.frame()
    assert photo(fr) == b"\x22" * (THUMB_W * THUMB_H), "FULL left opaque pixels in the photo window"
    assert decode(fr, PANEL_ROW + 175, PANEL_X // 2 + 206, 10, paper=0x00, ink=0x11) == "COLOR:FULL"
    rgb = plane_rgb(full_frame)
    assert rgb[10][10] == (0, 0, 0) and rgb[230][350] == (0, 0, 0), "plane outside the window not black"

    # INFO x3 -> COLOR, dial -> 16: Canon's plane and layer back, the same render in 16 colours.
    for _ in range(3):
        f.send(CMD_INFO)
        run_to_yield(f)
    f.send(CMD_DIAL_CW)
    run_until(lambda: len(pal_calls) >= 2, "COLOR 16")
    assert calls[-1][0][:5] == canon and m.u.mem_read(PLANE_LAYER, 1) == b"\x0A", \
        "COLOR 16 did not restore Canon's buffer, window and layer state"
    assert pal_calls[1][8] >= 0xF0, "16-colour palette left entry 2 transparent"
    fr16 = f.frame()
    assert decode(fr16, PANEL_ROW + 175, PANEL_X // 2 + 206, 8, paper=0x11, ink=0x00) == "COLOR:16"
    indices = photo(fr16)
    assert any(b != 0x22 for b in indices), "16-colour preview not painted"
    pal = pal_calls[1]

    def pal_rgb(i):
        luma, u, v = pal[4 * i + 1], pal[4 * i + 2] - 128, pal[4 * i + 3] - 128
        return [luma + 1.402 * v, luma - 0.344 * u - 0.714 * v, luma + 1.772 * u]

    # The plane holds the same render at the window: within quantisation of the 16-colour one.
    err, n = 0.0, 0
    for py in range(0, THUMB_H, 7):
        for px in range(0, THUMB_W, 9):
            ref = pal_rgb(indices[py * THUMB_W + px] >> 4)
            ox = 72 + 2 * px                       # overlay x of this preview pixel
            got = rgb[26 + py][min(PLANE_W - 1, round(ox * PLANE_W / 720))]
            err += sum(abs(a - b) for a, b in zip(got, ref)) / 3
            n += 1
    assert err / n < 12, f"image plane does not show the lab render (mean |dRGB| {err / n:.1f})"

    # Dial -> FULL again. Canon then latches a frame of its own (playback): COLOR 16 must keep
    # it, not put back the pre-lab one, and the next FULL saves and later restores the new one.
    f.send(CMD_DIAL_CW)
    run_until(lambda: len(pal_calls) >= 3, "COLOR FULL again")
    assert calls[-1][0][0] == args[0] and m.u.mem_read(PLANE_LAYER, 1) == b"\xF5"
    canon = [CANON_VRAM + 0x80000, 0, 0, PLANE_W, PLANE_H]
    for i, v in enumerate(canon):
        m.wr(PLANE_ADDR + 4 * i, v)
    m.u.mem_write(PLANE_LAYER, b"\x0A")
    shown = len(calls)
    f.send(CMD_DIAL_CW)
    run_until(lambda: len(pal_calls) >= 4, "COLOR 16 after Canon's own frame")
    assert len(calls) == shown and m.rd(PLANE_ADDR) == canon[0], \
        "COLOR 16 replaced Canon's newer frame with the pre-lab one"
    f.send(CMD_DIAL_CW)
    run_until(lambda: len(pal_calls) >= 5, "COLOR FULL over Canon's own frame")
    assert calls[-1][0][0] == args[0]
    # Canon latches yet another frame while FULL stays on; a stock change takes the plane again
    # and must save that frame, so MENU restores it and not an older one.
    canon = [CANON_VRAM + 0x100000, 0, 0, PLANE_W, PLANE_H]
    for i, v in enumerate(canon):
        m.wr(PLANE_ADDR + 4 * i, v)
    m.u.mem_write(PLANE_LAYER, b"\x0A")
    f.send(CMD_INFO)                        # COLOR -> stock
    run_to_yield(f)
    f.send(CMD_DIAL_CW)
    run_until(lambda: len(pal_calls) >= 6, "stock change in FULL")
    assert calls[-1][0][0] == args[0] and m.rd(PLANE_ADDR) == args[0]
    # MENU: Canon's plane is back before the heap is.
    f.send(CMD_MENU)
    for _ in range(8):
        if run_to_yield(f) == 100:
            break
    assert m.rd(s + S_DEV_CODE) == 0x107
    assert [m.rd(PLANE_ADDR + 4 * i) for i in range(5)] == canon and \
        m.u.mem_read(PLANE_LAYER, 1) == b"\x0A", "MENU left the image plane on the lab's buffer"
    assert bytes(m.u.mem_read(gui.YUV_TABLE, 64)) == palette, "MENU left the lab palette"
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG
    assert m.rd(heap + 0x20) == baseline, "full-colour preview leaked heap"
    assert f.card == originals and "creat" not in f.card_log


def clock_tick_coexistence(rom, built):
    """Q7c: Canon's Menu/Info 1 s RTC minute-rollover timer (0xFF82EF54 -> 0xFF82AFEC ->
    GuiMainTask 0xFF825C18 case 3 -> CMD_SEND 0x10000006) must coexist cleanly with
    Silver Lantern without cancelling an open menu or an active develop job, while
    non-0x10000006 commands (incl. 0x00000006 and 0x10000007), half-shutter, and
    Canon card-protect loss keep their exact cancel/loss guards."""
    # 1) Execute Canon's real 1.0.6 ROM timer/poster/dispatcher chain in Unicorn.
    f0 = Fixture(rom, built)
    m0 = f0.m
    tm_min_addr = SCRATCH + 0x100
    m0.wr(0x2A000, 0x2A004)
    m0.wr(0x1F38, 0)
    m0.wr(0x11390, 41)
    m0.wr(tm_min_addr, 41)
    posted_gui = []
    armed_timers = []
    sent_cmds = []
    m0.stubs[0xFF8339C4] = lambda _: tm_min_addr
    m0.stubs[0xFFB153D4] = lambda _: 0
    m0.stubs[0xFFB153E0] = lambda _: 0
    m0.stubs[0xFFB15EE4] = lambda mc: (
        posted_gui.append((
            mc.u.reg_read(UC_ARM_REG_R0),
            struct.unpack("<4I", bytes(mc.u.mem_read(mc.u.reg_read(UC_ARM_REG_R1), 16))),
        )),
        0,
    )[1]
    m0.stubs[0xFFB1ED50] = lambda mc: (
        armed_timers.append((mc.u.reg_read(UC_ARM_REG_R0), mc.u.reg_read(UC_ARM_REG_R1))),
        0x42,
    )[1]
    m0.stubs[0xFFB1EBFC] = lambda mc: (mc.wr(mc.u.reg_read(UC_ARM_REG_R0), 0x12345), 0)[1]
    m0.stubs[0xFF90F0F4] = lambda mc: (
        sent_cmds.append((
            mc.u.reg_read(UC_ARM_REG_R0),
            mc.u.reg_read(UC_ARM_REG_R1),
            mc.u.reg_read(UC_ARM_REG_R2),
            mc.u.reg_read(UC_ARM_REG_R3),
        )),
        0,
    )[1]
    # Unchanged minute: no GUI post, timer still re-arms for 1000 ms.
    m0.call(0xFF82EF54)
    assert posted_gui == [], f"unchanged minute posted {posted_gui}"
    assert armed_timers == [(1000, 0xFF82EF54)] and m0.rd(0x2190) == 0x42
    # Minute rolls over 41 -> 42: posts {5, 3, 0, 0} to [0x2A000], updates [0x11390], re-arms.
    m0.wr(tm_min_addr, 42)
    m0.call(0xFF82EF54)
    assert posted_gui == [(0x2A004, (5, 3, 0, 0))], f"minute rollover posted {posted_gui}"
    assert m0.rd(0x11390) == 42 and armed_timers == [(1000, 0xFF82EF54), (1000, 0xFF82EF54)]
    # GuiMainTask case 5 calls 0xFF825C18(msg[1]=3, msg[2]=0) -> CMD_SEND(0x10000006, ...).
    m0.call(0xFF825C18, (posted_gui[0][1][1], posted_gui[0][1][2]))
    assert sent_cmds == [(CMD_CLOCK_TICK, 0x12345, 0, 3)], f"0xFF825C18 sent {sent_cmds}"

    # 2) Coexistence in Canon MENU (GUI_MODE == 2) with real Canon heap and CtrlSrv.
    f = Fixture(rom, built)
    m = f.m
    heap = APP_PARTITION
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
    cr2 = b"II*\0\x10\0\0\0CR\x02\0" + bytes(8192)
    f.card["A:/DCIM/100CANON/IMG_0003.CR2"] = cr2
    originals = dict(f.card)
    f.install()
    menu_win = m.call(CREATE, (0, 0, VIEW_W, 480), (BACKGROUND_DRAW, 0xCAFE))
    assert m.call(SHOW, (menu_win,)) == 0 and m.rd(WINDOW_HEAD) == menu_win
    f.wr(GUI_MODE, 2)
    baseline = m.rd(heap + 0x20)
    s = f.symbols["S"]

    # 2a) Panel closed in MENU: 0x10000006 passes through to Canon and does not open SL.
    m.executed.clear()
    f.send(CMD_CLOCK_TICK)
    assert 0xFF8249E8 in m.executed, "0x10000006 blocked from Canon while SL was closed"
    f.step()
    assert m.rd(WINDOW_HEAD) == menu_win

    # 2b) Pending open race: non-0x10000006 (incl. 0x00000006) MUST cancel a pending DELETE
    #     before sl_task opens the panel, while exact CMD_CLOCK_TICK (0x10000006) survives.
    f.send(CMD_DELETE)
    f.send(0x00000006)
    f.step()
    assert m.rd(WINDOW_HEAD) == menu_win, \
        "0x00000006 failed to cancel pending DELETE open request (blanket 0x06 check)"
    m.executed.clear()
    f.send(CMD_DELETE)
    f.send(CMD_CLOCK_TICK)
    assert 0xFF8249E8 in m.executed, "0x10000006 blocked before controller linked"
    f.step()
    guest = m.rd(WINDOW_HEAD)
    assert guest != menu_win and m.rd(0x5958) == s + S_CTRL, \
        "0x10000006 cancelled pending DELETE open request"

    # 2c) Panel open & idle: 0x10000006 consumed cleanly, no Canon leak, no dirty repaint.
    m.executed.clear()
    f.send(CMD_CLOCK_TICK)
    assert 0xFF8249E8 not in m.executed, "0x10000006 leaked to Canon while SL menu open"
    assert m.u.mem_read(s + 0x44 + 0x50, 1)[0] == 0, "0x10000006 spuriously dirtied menu"
    f.step()
    assert m.rd(WINDOW_HEAD) == guest and m.rd(0x5958) == s + S_CTRL

    # 2d) Mid-develop: 0x10000006 fires while sl_task is preempted at creat -> NOT cancelled!
    open_tile(f, T_DEVELOP)
    f.step()
    assert_panel(f.frame(), tab=T_DEVELOP, page=True)

    def start_and_pause(after_pause):
        created = []

        def on_create(path):
            if not path.endswith(".JPG"):
                return
            created.append(path)
            f.paused = True
            m.u.emu_stop()

        f.on_create = on_create
        f.card_log.clear()
        f.send(CMD_SET)
        f.step(pause=True)
        assert created == ["A:/SL/S0003_00.JPG"] and m.u.mem_read(s + S_DEV_BUSY, 1)[0] == 1
        after_pause()
        f.step()

    def card_without_diags():
        return {k: v for k, v in f.card.items() if not k.startswith("A:/SL/Q7DIAG")}

    def inject_clock_tick():
        req_before = m.rd(s + 0x44 + 0x38)
        m.executed.clear()
        f.send(CMD_CLOCK_TICK)
        assert 0xFF8249E8 not in m.executed, "0x10000006 leaked to Canon during develop"
        assert m.rd(s + 0x44 + 0x38) == req_before, "0x10000006 moved S.ui.request during develop"

    start_and_pause(inject_clock_tick)
    code = m.rd(s + S_DEV_CODE)
    rec = struct.unpack("<14I", bytes(m.u.mem_read(s + S_DIAG, 56)))
    assert code not in (0x107, 0x108), f"0x10000006 cancelled/lost develop: code={code:#x}"
    assert not (rec[0] >> 24 & Q7_WHY_REQUEST), f"0x10000006 recorded Q7_WHY_REQUEST: {rec[0]:#x}"
    assert m.rd(WINDOW_HEAD) == guest and m.rd(0x5958) == s + S_CTRL, \
        "0x10000006 closed panel during develop"
    assert card_without_diags() == originals and (m.rd(REC_FLAG + 8) & 1) == 1

    # 2e) Differential non-blanket controls: 0x00000006 (NOT 0x10000006), 0x10000005, and
    #     CMD_PLAY (0x10000000) MUST STILL cancel develop immediately with Q7_WHY_REQUEST!
    for bad_cmd in (0x00000006, 0x10000005, CMD_PLAY):
        def send_bad(cmd=bad_cmd):
            m.executed.clear()
            f.send(cmd)
            assert 0xFF8249E8 in m.executed, f"{cmd:#010x} was swallowed instead of forwarded"

        start_and_pause(send_bad)
        code = m.rd(s + S_DEV_CODE)
        rec = struct.unpack("<14I", bytes(m.u.mem_read(s + S_DIAG, 56)))
        assert code == 0x107 and (rec[0] >> 24 & Q7_WHY_REQUEST) and rec[7] == bad_cmd, \
            f"{bad_cmd:#010x} failed to cancel develop: code={code:#x} rec0={rec[0]:#x} k={rec[7]:#x}"
        f.step()
        assert m.rd(WINDOW_HEAD) == menu_win and m.rd(0x5958) == SCRATCH + 0x30
        assert m.rd(heap + 0x20) == baseline and card_without_diags() == originals
        # Re-open in MENU: Home with Develop still focused; SET opens it for the next check.
        f.send(CMD_DELETE)
        f.step()
        f.send(CMD_SET)
        guest = m.rd(WINDOW_HEAD)
        assert guest != menu_win

    # 2f) After surviving 0x10000006, half-shutter still cancels immediately (STOCK).
    def tick_then_half_shutter():
        inject_clock_tick()
        f.wr(SHUTTER_STATE, 4)

    start_and_pause(tick_then_half_shutter)
    code = m.rd(s + S_DEV_CODE)
    rec = struct.unpack("<14I", bytes(m.u.mem_read(s + S_DIAG, 56)))
    assert code == 0x107 and (rec[0] >> 24 & Q7_WHY_STOCK), \
        f"half-shutter after clock tick failed: code={code:#x} rec0={rec[0]:#x}"
    f.step()
    f.wr(SHUTTER_STATE, 0)
    f.step()
    assert m.rd(WINDOW_HEAD) == menu_win and m.rd(heap + 0x20) == baseline
    assert card_without_diags() == originals and (m.rd(REC_FLAG + 8) & 1) == 1 and not f.fio_open
    assert m.call(DELETE, (menu_win,)) == 0


def menu_mode_and_half_shutter(rom, built):
    """Q6b: (1) half-shutter SW1 (0x286C0 bits 0..2) immediately dismisses Silver Lantern;
    (2) in Canon MENU (GUI_MODE == 2), DELETE (0x10000001) opens Silver Lantern over Canon's
    Menu window with full native DIAL + SET + INFO + MENU + DELETE + SW1, while JUMP stays
    Canon's tab-jump in MENU and DELETE stays Canon's photo-delete in PLAY (GUI_MODE == 1)."""
    f = Fixture(rom, built)
    m = f.m
    f.install()
    s_ctrl = f.symbols["S"] + S_CTRL

    # 1) Half-shutter SW1 (0x286C0 bit 2 from 0xAE, bit 0 from 0xAB, bit 1 from 0xAF) closes panel.
    for bit in (4, 1, 2):
        guest = f.open()
        f.wr(SHUTTER_STATE, bit)
        m.u.mem_write(BACK_FB, BG)
        f.redraw(guest)
        assert f.frame() == BG, f"drew while half-shutter bit {bit:#x} was active"
        f.step()
        assert m.rd(WINDOW_HEAD) == f.bg_window and m.rd(0x5958) == SCRATCH + 0x30, \
            f"half-shutter bit {bit:#x} did not close panel"
        f.wr(SHUTTER_STATE, 0)
        f.step()
        assert m.rd(WINDOW_HEAD) == f.bg_window, "releasing half-shutter reopened panel"

    # 2) PLAY (GUI_MODE == 1): DELETE must NOT open Silver Lantern (Canon photo delete).
    f.wr(GUI_MODE, 1)
    f.send(CMD_DELETE)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window, "DELETE opened Silver Lantern in PLAY mode"

    # 3) Canon MENU (GUI_MODE == 2): Canon has its Menu window above bg_window.
    menu_win = m.call(CREATE, (0, 0, VIEW_W, 480), (BACKGROUND_DRAW, 0xCAFE))
    assert m.call(SHOW, (menu_win,)) == 0 and m.rd(WINDOW_HEAD) == menu_win
    f.wr(GUI_MODE, 2)
    # JUMP stays Canon's Red/Blue/Yellow menu tab jump in MENU.
    f.send(JUMP)
    f.step()
    assert m.rd(WINDOW_HEAD) == menu_win, "JUMP opened Silver Lantern in Canon MENU"

    # DELETE opens Silver Lantern cleanly over Canon's Menu window.
    f.send(CMD_DELETE)
    f.step()
    guest = m.rd(WINDOW_HEAD)
    assert guest != menu_win and m.rd(guest + 0x2C) == menu_win and m.rd(menu_win + 0x28) == guest
    assert m.rd(0x5958) == s_ctrl
    assert_panel(f.frame(), tab=0)

    # Full native DIAL + SET + INFO work over Canon MENU without leaking to Canon.
    m.executed.clear()
    f.send(CMD_SET)
    f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    assert 0xFF8249E8 not in m.executed, "DIAL/SET leaked to Canon in MENU mode"
    f.step()
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 4, paper=INK, ink=PAPER) == "FINE"
    f.send(CMD_INFO)
    f.step()
    assert_panel(f.frame(), tab=T_EMULSION)

    # DELETE closes Silver Lantern and restores Canon's Menu window with LCD still ON.
    m.executed.clear()
    f.send(CMD_DELETE)
    assert 0xFF8249E8 not in m.executed, "DELETE leaked while closing"
    f.step()
    assert m.rd(WINDOW_HEAD) == menu_win and m.rd(menu_win + 0x28) == 0
    assert m.rd(0x5958) == SCRATCH + 0x30 and f.frame() == BG
    assert (m.rd(DISPLAY_POWER + 8) & 3) == 1, "MENU close slept Canon LCD"

    # Re-open in MENU, then half-shutter exits MENU (GUI_MODE -> 0, SHUTTER_STATE -> 4).
    f.send(CMD_DELETE)
    f.step()
    assert m.rd(WINDOW_HEAD) != menu_win
    f.wr(GUI_MODE, 0)
    f.wr(SHUTTER_STATE, 4)
    f.step()
    assert m.rd(WINDOW_HEAD) == menu_win and m.rd(0x5958) == SCRATCH + 0x30
    f.wr(SHUTTER_STATE, 0)
    assert m.call(DELETE, (menu_win,)) == 0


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
    # JUMP asks Canon for its Menu with the request Canon's IDLE handler makes for MENU.
    assert f.mode_requests == [(2, 0, True)], f"JUMP GUI-mode request {f.mode_requests}"
    assert f.menu_win is not None and f.m.rd(GUI_MODE) == 2, "Canon did not enter its Menu"
    f.step()
    guest = f.m.rd(WINDOW_HEAD)
    assert guest not in (f.bg_window, f.menu_win), "no guest window"
    assert f.m.rd(guest + 0x2C) == f.menu_win and f.m.rd(WINDOW_TAIL) == f.bg_window,         "panel is not over Canon's Menu"
    assert f.m.rd(0x5958) == f.symbols["S"] + S_CTRL, "dial/SET controller not linked"
    assert [f.m.rd(guest + k) for k in (0x10, 0x14, 0x18, 0x1C)] == \
        list(WIN_RECT), "guest window does not cover the whole 720x480 window space"
    assert_panel(f.frame())

    # Half-height clip: window-space y 3..4 of the panel is back-buffer rows 1 and 2 only.
    f.m.u.mem_write(BACK_FB, BG)
    f.redraw(guest, PANEL_X + 1, PANEL_Y + 3, 2, 2)
    changed = {i // ROW for i, (a, b) in enumerate(zip(f.frame(), BG)) if a != b}
    assert changed == {PANEL_ROW + 1, PANEL_ROW + 2}, f"half-height clip rows {sorted(changed)}"
    f.send(command)
    f.step()
    assert f.freed == [guest]
    assert f.mode_requests[1:] == [(0, 0, True)], "JUMP close did not leave Canon's Menu"
    assert f.m.rd(WINDOW_HEAD) == f.m.rd(WINDOW_TAIL) == f.bg_window and f.m.rd(GUI_MODE) == 0
    assert f.frame() == BG, "stock compositor failed to restore the underlying LCD"
    # The same MainCtrl request as Canon's own MENU press in IDLE (0xFF824BEC -> 0xFF825930).
    f.send(CMD_MENU)
    assert f.mode_requests[-1] == (2, 0, False), f"Canon MENU request {f.mode_requests[-1]}"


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
    f.m.u.mem_write(BACK_FB, BG)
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
    f.m.u.mem_write(BACK_FB, BG)
    row_end = BACK_FB + ROW - 1          # the end of the window's first (margin) row

    def start_capture(_uc, _access, _addr, _size, _value, _data):
        # Interrupt the draw at the end of its first row. The stock flag transition
        # itself is executed in capture(); here this is a scheduler seam.
        f.wr(CAPTURE + 8, 0x10D)

    hook = f.m.u.hook_add(UC_HOOK_MEM_WRITE, start_capture, begin=row_end, end=row_end)
    f.redraw(guest)
    f.m.u.hook_del(hook)
    assert f.frame()[row_end - BACK_FB] == PAPER
    assert f.frame()[ROW:] == BG[ROW:], "later rows drew after capture"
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
    f.m.u.mem_write(BACK_FB, BG)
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
                        (0x5C74, 1), (0x5C6C, 1), (0x5C2C, 0), (0x5C2C, 2), (0x597C, 1),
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

    hits = []

    def preempt_install(*_):
        # A stock owner arrives once, after the guest saw the factory callback and before
        # its compare-and-set. (Q5c's diagnostic takes the IRQ lock again later in the
        # same pass, so the preemption must not repeat.)
        if not hits and f.symbols["_start"] <= f.reg(UC_ARM_REG_LR) < f.symbols["_image_end"]:
            hits.append(f.reg(UC_ARM_REG_LR))
            f.wr(CTRL_SLOT, foreign)

    hook = f.m.u.hook_add(UC_HOOK_CODE, preempt_install, begin=0xFFB219E8, end=0xFFB219E8)
    f.step()
    f.m.u.hook_del(hook)
    assert hits, "guest never entered the registration critical section"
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
    assert f.m.rd(WINDOW_HEAD) == f.m.rd(WINDOW_TAIL) == f.menu_win, "guest left Canon's Menu"
    f.wr(GUI_MODE, 0)                   # Canon rebuilds the shooting screen
    f.follow_canon()
    assert f.m.rd(WINDOW_HEAD) == f.m.rd(WINDOW_TAIL) == 0
    f.bg_window = f.m.call(CREATE, (0, 0, VIEW_W, VIEW_ROWS << 1), (BACKGROUND_DRAW, 0))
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
    modal = f.m.call(CREATE, WIN_RECT, (BACKGROUND_DRAW, 0))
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
    assert f.m.rd(WINDOW_HEAD) == f.menu_win and f.frame() == BG, "guest reopened over Canon"
    assert not any(g and mode == 0 for mode, _, g in f.mode_requests),         "a Canon modal made the guest leave Canon's Menu"
    f.wr(GUI_MODE, 0)                   # the user leaves Canon's Menu with MENU
    f.step()
    assert f.m.rd(WINDOW_HEAD) == f.bg_window
    f.open()


def interleaving(rom, built):
    f = Fixture(rom, built)
    f.install()
    f.send(JUMP)
    f.send(JUMP)                        # reaches Canon's Menu before the panel opened
    f.step()
    assert f.m.rd(WINDOW_HEAD) == f.menu_win, "two pending JUMPs opened the menu"
    f.wr(GUI_MODE, 0)                   # the user leaves Canon's Menu
    f.step()
    f.send(JUMP)
    f.on_alloc = lambda: f.wr(GUI_MODE, 1)   # Canon starts playback during the allocation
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
    f.send(CMD_PLAY)                    # non-menu command dismisses the panel and is forwarded
    f.step()
    assert f.freed == [WINDOW + 0x40, guest]


def native_session(rom, built):
    f = Fixture(rom, built)
    m = f.m
    m.wr(CTRL_SLOT, 0)
    assert f.step() == 100 and m.rd(CTRL_SLOT) == 0 and f.frame() == BG
    m.wr(CTRL_SLOT, CTRL_DEFAULT)
    f.install()

    # One real 1.5 MiB Canon partition (0xFFB17E84). Two refusals are exercised against it:
    # the Q7_CANON_RESERVE floor, and fragmentation that 0xFFB17F1C reports via 0xFFB18640.
    heap = APP_PARTITION
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
    baseline = m.rd(heap + 0x20)
    # 1) Leave less than Q7_CANON_RESERVE (512 KiB) free: the guest must refuse before
    #    allocating anything, and must not reach Canon's fatal allocator path.
    pressure = m.call(0xFFB17F1C, (baseline - 0x40000,))
    assert pressure and m.rd(heap + 0x20) < 0x80000
    m.executed.clear()
    f.press_jump()
    f.step()
    assert 0xFFB18640 not in m.executed, "reserve floor did not refuse before allocating"
    assert 0xFFB1E6B0 not in m.executed and 0xFFB1E270 not in m.executed, "fatal allocator"
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "OOM published a window"
    assert m.rd(heap + 0x20) < 0x80000 and not f.fio_open
    m.call(0xFFB17F38, (pressure,))
    f.step()
    assert m.rd(heap + 0x20) == baseline and m.rd(WINDOW_HEAD) == f.bg_window

    # 2) Fragment it: about 768 KiB free in 16 KiB holes passes the reserve sum check
    #    (512 KiB + ENGINE.BIN storage), but no single hole fits ENGINE.BIN, so Canon's
    #    0xFFB17F1C returns NULL through 0xFFB18640 and the guest refuses cleanly.
    blocks = []
    while blk := m.call(0xFFB17F1C, (16384,)):
        blocks.append(blk)
    for blk in blocks[0::2]:
        m.call(0xFFB17F38, (blk,))
    assert m.rd(heap + 0x20) > 0x80000 + 0x10000 + len(f.engine)
    fragmented = m.rd(heap + 0x20)
    m.executed.clear()
    f.press_jump()
    f.step()
    assert 0xFFB18640 in m.executed, "guest missed real allocation exhaustion"
    assert 0xFFB1E6B0 not in m.executed and 0xFFB1E270 not in m.executed, "fatal allocator"
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "fragmented OOM published a window"
    assert m.rd(heap + 0x20) == fragmented and not f.fio_open, "fragmented refusal leaked"
    for blk in blocks[1::2]:
        m.call(0xFFB17F38, (blk,))
    f.step()
    assert m.rd(heap + 0x20) == baseline

    # Busy window lock on open must fail cleanly and free ENGINE.BIN with zero leak.
    f.reject_window_lock = True
    f.press_jump()
    f.step()
    f.reject_window_lock = False
    assert f.frame() == BG, "busy lock on open still drew"
    assert m.rd(heap + 0x20) == baseline and m.rd(WINDOW_HEAD) == f.bg_window, \
        "busy lock on open allocated or published a window"

    # Mid-repaint capture during atomic open_panel must stop after row 0, mark
    # dismissed, and reclaim both window and ENGINE.BIN with zero leak on the next idle step.
    row_end = BACK_FB + ROW - 1

    def trigger_capture_once(*_):
        f.wr(CAPTURE + 8, 0x10D)

    cap_hook = m.u.hook_add(UC_HOOK_MEM_WRITE, trigger_capture_once, begin=row_end, end=row_end)
    f.press_jump()
    f.step()
    m.u.hook_del(cap_hook)
    assert f.frame()[ROW:] == BG[ROW:], "open_panel kept drawing after mid-repaint capture"
    assert m.rd(heap + 0x20) < baseline - 60 and m.rd(WINDOW_HEAD) != f.bg_window
    m.call(0xFF816B98)
    f.step()
    assert m.rd(heap + 0x20) == baseline, "mid-repaint dismissal leaked window or ENGINE.BIN"
    assert m.rd(WINDOW_HEAD) == m.rd(WINDOW_TAIL) == f.bg_window and f.frame() == BG

    prior = None
    for cycle in range(8):
        f.press_jump()
        f.step()
        guest = m.rd(WINDOW_HEAD)
        assert heap <= guest < heap + 0x180000 and m.rd(heap + 0x20) < baseline - len(f.engine)
        assert f.frame() != BG and m.rd(guest + 0x2c) == f.menu_win
        token = m.rd(guest + 0x24)
        if prior:
            old_handle, old_token = prior
            assert guest == old_handle and token != old_token
            # Reissue an old callback with even the current compositor identity.
            m.u.mem_write(BACK_FB, BG)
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
        assert m.rd(heap + 0x20) == baseline, "native window or ENGINE.BIN allocation leaked"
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
    heap = APP_PARTITION
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (heap, heap + 0x100000)) == 0
    guest = f.open()
    open_free = m.rd(heap + 0x20)
    assert heap <= guest < heap + 0x100000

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
    assert m.rd(heap + 0x20) == open_free, "destroy_panel freed Canon's recycled window"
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
    s_base = f.symbols["S"]
    for bad_fb in (0, 7, 0x00001900, 0x0017E000, 0x00179000, 0x1017E000, 0x11000042,
                   0x07FF0000, 0x17FF0000, 0x08000040, 0x18000040,
                   0x40000000, 0xC0220000, 0xF8000000, 0xFF810000):
        m.wr(BACK_CTX + 0x10, bad_fb)
        m.wr(s_base + S_BLOCKED_DRAW, 0)
        f.redraw(guest)
        assert m.rd(s_base + S_BLOCKED_DRAW) == m.rd(s_base + S_WINDOW_REQUEST), \
            f"accepted invalid framebuffer {bad_fb:#010x}"
    # A valid cached SDRAM buffer draws as well as Canon's uncached alias.
    cached_fb = 0x01800040
    if not any(b <= cached_fb and cached_fb + FB_BYTES - 1 <= e for b, e, _ in m.u.mem_regions()):
        m.u.mem_map(cached_fb & ~0xFFF, 0x20000)
    m.u.mem_write(cached_fb, BG)
    m.wr(BACK_CTX + 0x10, cached_fb)
    m.wr(s_base + S_BLOCKED_DRAW, 0)
    f.redraw(guest)
    assert bytes(m.u.mem_read(cached_fb, FB_BYTES)) != BG, "rejected valid cached SDRAM fb"
    m.wr(BACK_CTX + 0x10, BACK_FB)

    # Mutated R-78 ROM entry word (NOOP_DRAW, unused during install) must make
    # sl_task retire before installing observer.
    bad_rom = keys.patch(rom, 0xFF92F1BC, 0xE1A00000)
    f2 = Fixture(bad_rom, built)
    assert f2.step() == 1000, "did not retire on R-78 ROM entry mismatch"
    assert f2.m.rd(CTRL_SLOT) == CTRL_DEFAULT, "installed observer despite ROM mismatch"
    # The display fact: GUI init's half-height call is part of the fingerprint.
    f3 = Fixture(keys.patch(rom, 0xFF8250B4, 0xE1A00000), built)
    assert f3.step() == 1000 and f3.m.rd(CTRL_SLOT) == CTRL_DEFAULT, \
        "installed without the traced half-height GUI init"


def stack_headroom_audit(rom, built):
    """Check static .su frame bounds and verify observed dynamic watermarks."""
    _, _, _, su, _ = built
    assert su["draw_panel"][0] <= 32, f"draw_panel frame {su['draw_panel'][0]} B > 32 B"
    assert su["draw_panel_body"][0] <= 104, f"draw_panel_body frame {su['draw_panel_body'][0]} B > 104 B"
    assert su["observe_command"][0] <= 32, f"observe_command frame {su['observe_command'][0]} B > 32 B"
    assert su["menu_controller"][0] <= 32, f"menu_controller frame {su['menu_controller'][0]} B > 32 B"
    assert su["q7_check"][0] <= 32, f"q7_check frame {su['q7_check'][0]} B > 32 B"
    assert su["q7_verify_relocate"][0] <= 96, f"q7_verify_relocate frame {su['q7_verify_relocate'][0]} B > 96 B"
    assert su["q7_load_module"][0] <= 80, f"q7_load_module frame {su['q7_load_module'][0]} B > 80 B"
    assert su["card_lock"][0] <= 80, f"card_lock frame {su['card_lock'][0]} B > 80 B"
    assert su["sl_task"][0] <= 80, f"sl_task frame {su['sl_task'][0]} B > 80 B"
    assert su["sl_r78_30d_step"][0] <= 80, f"sl_r78_30d_step frame {su['sl_r78_30d_step'][0]} B > 80 B"
    assert su["sl_boot_c"][0] <= 16, f"sl_boot_c frame {su['sl_boot_c'][0]} B > 16 B"
    assert su["sl_root"][0] <= 64, f"sl_root frame {su['sl_root'][0]} B > 64 B"
    assert all(kind == "static" and sz <= 128 for sz, kind in su.values()), f"bad .su: {su}"
    assert 0 < STACK_PEAKS["sl_task"] <= SL_TASK_MAX_STACK, f"sl_task peak {STACK_PEAKS['sl_task']}"
    assert 0 < STACK_PEAKS["ctrl_observer"] <= CTRL_OBSERVER_MAX_STACK, \
        f"ctrl_observer peak {STACK_PEAKS['ctrl_observer']}"
    assert 0 < STACK_PEAKS["gui_draw"] <= GUI_DRAW_MAX_STACK, \
        f"gui_draw peak {STACK_PEAKS['gui_draw']}"


def jump_menu_entry(rom, built):
    """JUMP from the dark shooting IDLE screen gives the full interactive menu (R-78, R-59).
    The guest makes Canon's own MENU request (0xFF825930(2, 0) -> MainCtrl event 6, the
    MPU GUI-mode handshake that hands the dials and SET to the GUI), opens over Canon's Menu,
    takes DIAL/SET/INFO, and on its own close keys asks Canon back to IDLE. Canon-driven
    endings (half-shutter, PLAY) leave the mode to Canon. The guest never drives the LCD."""
    f = Fixture(rom, built, lcd_on=False)
    m = f.m
    s_ctrl = f.symbols["S"] + S_CTRL
    lcd_calls = []

    def note_lcd(uc, addr, *_):
        if f.symbols["_start"] <= f.reg(UC_ARM_REG_LR) < f.symbols["_image_end"]:
            lcd_calls.append(addr)

    for addr in (0xFF8497BC, 0xFF8497E4):
        m.u.hook_add(UC_HOOK_CODE, note_lcd, begin=addr, end=addr)
    assert m.rd(0x8D68) == 0 and m.rd(0x8E78) == 0 and m.rd(CAPTURE + 8) == 0x10C
    f.install()

    def guest_requests():
        return [mode for mode, _, g in f.mode_requests if g]

    # A) Physical JUMP in dark IDLE: Canon's Menu comes up (LCD on), the panel opens over it.
    f.press_jump()
    assert guest_requests() == [2] and m.rd(GUI_MODE) == 2 and m.rd(0x8D68) == 1, "JUMP did not bring up Canon's Menu"
    f.step()
    guest = m.rd(WINDOW_HEAD)
    assert guest not in (f.bg_window, f.menu_win) and m.rd(guest + 0x2C) == f.menu_win, "panel not opened over Canon's Menu"
    assert m.rd(0x5958) == s_ctrl, "dial/SET controller not linked over Canon's Menu"
    assert_panel(f.frame(), tab=0)
    m.executed.clear()
    f.send(CMD_SET)
    f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    assert 0xFF8249E8 not in m.executed, "DIAL/SET leaked to Canon"
    f.step()
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 4, paper=INK, ink=PAPER) == "FINE", "DIAL/SET did not change the setting"
    f.send(CMD_INFO)
    f.step()
    assert_panel(f.frame(), tab=T_EMULSION)
    m.executed.clear()
    f.press_jump()
    assert 0xFF8249E8 not in m.executed, "closing JUMP leaked to Canon's Menu"
    f.step()
    assert f.freed == [guest] and guest_requests() == [2, 0], "JUMP close did not leave Menu"
    assert m.rd(GUI_MODE) == 0 and m.rd(WINDOW_HEAD) == m.rd(WINDOW_TAIL) == f.bg_window, "JUMP close did not return to shooting"
    assert m.rd(0x5958) == SCRATCH + 0x30 and f.frame() == BG and m.rd(0x8D68) == 0, "JUMP close left the controller or LCD"

    # B) MENU also closes a JUMP session back to shooting.
    guest = f.open()
    f.send(CMD_MENU)
    f.step()
    assert f.freed[-1] == guest and guest_requests()[-2:] == [2, 0] and m.rd(GUI_MODE) == 0, "MENU close did not return to shooting"

    # C) Half-shutter: the guest closes at once and leaves the mode to Canon.
    guest = f.open()
    before = len(f.mode_requests)
    f.wr(SHUTTER_STATE, 4)
    f.step()
    assert f.freed[-1] == guest and m.rd(WINDOW_HEAD) == f.bg_window and m.rd(GUI_MODE) == 0, "half-shutter did not close the panel"
    assert len(f.mode_requests) == before, "guest asked Canon for a mode on half-shutter"
    f.wr(SHUTTER_STATE, 0)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window, "releasing half-shutter reopened the panel"

    # D) PLAY ends the session through Canon while Canon is still in its Menu: no IDLE request.
    guest = f.open()
    before = len(guest_requests())
    f.send(CMD_PLAY)
    f.step()
    assert f.freed[-1] == guest and len(guest_requests()) == before, \
        "guest asked for IDLE while Canon's PLAY was switching modes"
    f.wr(GUI_MODE, 1)
    f.step()
    f.wr(GUI_MODE, 0)
    f.step()

    # E) MENU -> Trash (Q6b path) closes back to Canon's Menu without any guest request.
    menu = m.call(CREATE, (0, 0, VIEW_W, 480), (BACKGROUND_DRAW, 0xBEEF))
    assert m.call(SHOW, (menu,)) == 0
    m.call(0xFF8497BC)
    f.service_display_task()
    f.wr(GUI_MODE, 2)
    before = len(f.mode_requests)
    f.send(CMD_DELETE)
    f.step()
    guest = m.rd(WINDOW_HEAD)
    assert guest != menu and m.rd(guest + 0x2C) == menu and m.rd(0x5958) == s_ctrl, "Trash session not opened over Canon's Menu"
    f.send(CMD_MENU)
    f.step()
    assert m.rd(WINDOW_HEAD) == menu and len(f.mode_requests) == before, \
        "a Trash session left Canon's Menu"
    f.wr(GUI_MODE, 0)
    assert m.call(DELETE, (menu,)) == 0

    # F) Canon's own internal command while it enters the Menu does not cancel the session.
    f.send(JUMP)
    f.send(CMD_CANON_INTERNAL)
    f.step()
    guest = m.rd(WINDOW_HEAD)
    assert guest not in (f.bg_window, f.menu_win), "Canon's command cancelled the JUMP session"
    f.send(JUMP)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and m.rd(GUI_MODE) == 0, "JUMP did not close the session"

    # G) MainCtrl refuses the mode change (one in progress): the guest waits JUMP_POLLS steps
    #    without allocating or drawing, even with the LCD on, then gives up cleanly.
    m.call(0xFF8497BC)
    f.service_display_task()
    alloc_before, before = f.next_alloc, len(f.mode_requests)
    f.canon_follows = False
    f.send(JUMP)
    assert guest_requests()[-1] == 2 and len(f.mode_requests) == before + 1, "refused request not made once"
    for _ in range(21):
        f.step()
        assert f.next_alloc == alloc_before and m.rd(WINDOW_HEAD) == f.bg_window, \
            "opened without Canon's Menu"
    assert f.frame() == BG and len(f.mode_requests) == before + 1, "refused request drew or asked again"
    f.canon_follows = True
    m.call(0xFF8497E4)
    f.service_display_task()
    f.open()
    assert not lcd_calls, f"guest drove the LCD itself: {[hex(a) for a in lcd_calls]}"


LV_LOCK, LV_PARAM, LV_BUF = 0x1CA4, 0xFF98, 0x01800000
LVP_HEAD = 12 + 16 * 4 * 4 + 4 * 4 + 4 * 2      # q8_lvp_head (payload/q7/lvprobe.h)
LVP_MAGIC, LVP_NOT_CLEANING, LVP_LIVE = 0x31564C53, 1, 4


def _lvp_head(data):
    w = struct.unpack("<%dI" % (LVP_HEAD // 4), data[:LVP_HEAD])
    return {"magic": w[0], "version": w[1], "result": w[2], "buffer": w[7], "dumped": w[8],
            "before": w[9:25], "settled": w[25:41], "live": w[41:57], "after": w[57:73]}


def lv_probe_session(rom, built):
    """E1 (docs/LIVE_VIEW_PLAN_30D.md): "Live View test" on the Live View page arms
    q7_ui_state.lv_probe. With no panel, the resident runs the module's develop entry once
    when MainCtrl's GUI-lock flag [0x1CA4] is set (Canon's sensor-cleaning OK is its only
    requester). The cleaning turns the display off: the real 0xFF8496F4 (DisableTurnOnDisplay,
    called by 0xFF81CD00 while [0x1CA4] is set) sets [0x8E78], which blocked the first camera
    run's card lock while it was gated on Canon's screen state. The module posts Canon's
    own act 0x83 through the real IFControl, then act 0x84, recording A:/SL/LVPRB00.BIN.
    MainCtrl's answer is a MODEL here (a FIFO of acts: 0x83 gives state 0x400 and a buffer at
    [0xFFA4], 0x84 gives state 2). Canon's act handlers, the memory suite, the MPU and the
    sensor are not run, so this is [EMU] evidence of the probe's control flow only, never of
    Live View on the camera. Modes: "live"; "cancelled" (the lock drops during the 1.5 s
    settle: no act); "delayed" (MainCtrl handles the start only when the stop arrives: the stop
    is still posted, after it); "refused" (state 8: no stop); "lost", "stat_lost" and
    "write_lost" (Canon takes the card at the create, during the free-name stat, or with a
    failed write: no further card call, the stop is still posted)."""
    for mode in ("live", "cancelled", "delayed", "refused", "lost", "stat_lost", "write_lost"):
        f = Fixture(rom, built)
        m = f.m
        heap = APP_PARTITION
        del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
        for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
            m.stubs[addr] = lambda _: 0
        m.wr(0xDFA8, 5)
        assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
        baseline = m.rd(heap + 0x20)
        pattern = bytes((i * 7 + (i >> 9)) & 0xFF for i in range(0x100000))
        # The fixture already maps cached RAM to 32 MiB; Canon's frames sit at LV_BUF and,
        # as on DIGIC II, read the same through the uncached alias the probe uses.
        m.u.mem_write(LV_BUF, pattern)
        m.u.mem_map(LV_BUF | 0x10000000, 0x100000)
        m.u.mem_write(LV_BUF | 0x10000000, pattern)
        posts, delays, queued = [], [], []

        def handle(cls):                     # model of MainCtrl handling one act, in order
            if cls == 0x83:
                if mode == "refused":
                    m.wr(MAIN_STATE, 8)
                else:
                    m.wr(MAIN_STATE, 0x400)
                    m.wr(LV_PARAM + 12, LV_BUF)
            elif cls == 0x84 and m.rd(MAIN_STATE) & 0x600:
                m.wr(MAIN_STATE, 2)

        def main_post(cls, copy):
            n = m.u.mem_read(copy, 1)[0]
            posts.append((cls, bytes(m.u.mem_read(copy + 1, n)), copy))
            queued.append(cls)
            if mode != "delayed" or cls == 0x84:
                while queued:
                    handle(queued.pop(0))

        loop = f.symbols["sl_task"] & ~1
        loop_end = min(a & ~1 for a in f.symbols.values() if a & ~1 > loop)

        def delay(ticks):
            if loop <= f.sleep_lr < loop_end:    # sl_task, up to the next symbol
                return False                 # sl_task's yield between steps
            if not 0x200000 <= f.sleep_lr < 0x400000:
                return True                  # q7_check's cooperative yield inside the job
            delays.append(ticks)
            if mode == "cancelled" and ticks == 150:
                m.wr(LV_LOCK, 0)             # owner cancels the cleaning during the settle
            return True

        def lose():                          # Canon 0xFF812570: CfProtectOn + [0x1BEC]++
            m.u.mem_write(0x1BEC, bytes([(m.u.mem_read(0x1BEC, 1)[0] + 1) & 0xFF]))
            m.wr(REC_FLAG + 8, m.rd(REC_FLAG + 8) & ~1)
            f.card_lost = True

        def on_create(path):
            if mode == "lost":
                lose()

        def stat(mm):
            path, rc = f._cstr(f.reg(UC_ARM_REG_R0)), f._fio_stat(mm)
            if mode == "stat_lost" and "LVPRB" in path:
                lose()
            return rc

        def write(mm):
            if mode != "write_lost":
                return f._fio_write(mm)
            f._card_call("write")
            lose()
            return 0xFFFFFFFF                # the write failed as Canon took the card

        f.on_main_post, f.on_delay, f.on_create = main_post, delay, on_create
        m.stubs[0xFFB4A268], m.stubs[0xFFB46C5C] = stat, write
        lamp = lamp_stubs(f)                 # called only by the SL_LV_DIAG build
        f.install()
        s = f.symbols["S"]
        lv_probe = s + S_DIAG + 0x53
        # Disarmed: the cleaning lock alone loads nothing and touches no card.
        m.wr(LV_LOCK, 1)
        f.card_log.clear()
        for _ in range(3):
            f.step()
        assert not f.card_log and not posts and m.rd(heap + 0x20) == baseline, \
            "the GUI lock alone started the probe"
        m.wr(LV_LOCK, 0)

        # Arm on the Live View page: row 3 shows LV TEST OFF, SET arms it.
        f.press_jump()
        f.step()
        open_tile(f, T_LIVE_VIEW)
        f.step()
        assert_panel(f.frame(), tab=None, page=True)
        assert m.u.mem_read(lv_probe, 1) == b"\x00", "Live View test armed at first open"
        f.send(CMD_DIAL_CW)
        f.send(CMD_DIAL_CW)
        f.step()
        assert focused_row(f.frame(), PANEL_ROW + 74, "LV TEST"), "Live View test row not focused"
        value = decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER)
        assert value == "OFF", f"Live View test shows {value!r} before SET"
        f.send(CMD_SET)
        f.step()
        value = decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 150, 5, paper=INK, ink=PAPER)
        assert value == "ARMED", f"SET left Live View test showing {value!r}"
        assert m.u.mem_read(lv_probe, 1) == b"\x01", "SET did not arm the Live View test"
        f.send(CMD_MENU)
        f.step()
        if os.environ.get("SL_LV_DIAG"):     # the diagnostic build leaves Canon's Menu up
            assert m.rd(s) == 0 and m.rd(GUI_MODE) == 2, "panel left open"
        else:
            assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "panel left open"
        f.card_log.clear()
        for _ in range(3):                   # armed, no cleaning: nothing happens
            f.step()
        assert not f.card_log and not posts and m.u.mem_read(lv_probe, 1) == b"\x01", \
            "the armed probe ran without Canon's sensor-cleaning lock"

        # Canon's sensor-cleaning OK: GUI mode 0x13 sets the lock and 0xFF81CD00 turns the
        # display off (the real 0xFF8496F4 sets [0x8E78]; the LCD went dark on the camera).
        m.wr(GUI_MODE, 0x13)
        m.wr(LV_LOCK, 1)
        m.call(0xFF8496F4)                   # [DISPPOW] DisableTurnOnDisplay
        m.call(0xFF8497E4)                   # RequestTurnOffDisplay
        m.wr(0x8D68, 0)
        assert m.rd(0x8E78) == 1, "DisableTurnOnDisplay did not set [0x8E78]"
        f.step()
        assert m.u.mem_read(lv_probe, 1) == b"\x00", "the probe stayed armed"
        code = m.rd(s + S_DEV_CODE)
        data = f.card.get("A:/SL/LVPRB00.BIN")
        assert (data is None) == (mode == "stat_lost"), f"{mode}: record {sorted(f.card)}"
        acts = [(c, d) for c, d, _ in posts]
        start, stop = (0x83, bytes((1, 0, 0x60, 0))), (0x84, b"\0")
        assert mode != "cancelled" or not acts, f"cancelled cleaning still posted {posts}"
        if mode in ("live", "delayed", "lost", "stat_lost", "write_lost"):
            assert acts == [start, stop], f"{mode}: MainCtrl acts {posts}"
            assert m.rd(MAIN_STATE) == 2, f"{mode}: Live View left running"
        if mode == "live":
            assert code == 0, f"probe returned {code:#x}"
            assert len(data) == 2 * LVP_HEAD + 0x100000, f"record is {len(data)} B"
            first, final = _lvp_head(data), _lvp_head(data[-LVP_HEAD:])
            assert data[LVP_HEAD:LVP_HEAD + 0x100000] == pattern, "dump is not Canon's buffer"
            assert first["after"] == (0,) * 16 and final["after"][0] == 2, "stop not recorded"
            for h in (first, final):
                assert (h["magic"], h["version"], h["result"]) == (LVP_MAGIC, 1, LVP_LIVE), h
                assert (h["buffer"], h["dumped"]) == (LV_BUF, 0x100000), h
                assert h["settled"][2] == 1 and h["live"][0] == 0x400 and h["live"][9] == LV_BUF
            assert delays[:1] == [150] and 100 in delays, f"probe waits {delays}"
        elif mode in ("lost", "stat_lost", "write_lost"):
            last = {"lost": "creat", "stat_lost": "stat", "write_lost": "write"}[mode]
            assert code == 0x108, f"{mode}: lost session returned {code:#x}"
            assert f.card_log[-1] == last, f"{mode}: card calls after loss: {f.card_log}"
            assert data in (None, b""), f"{mode}: wrote after the session was lost"
            assert len(f.fds) == (mode != "stat_lost")  # Canon owns the card: no close
            m.wr(REC_FLAG + 8, m.rd(REC_FLAG + 8) | 1)   # card door closed: CfProtectOff
            f.card_lost = False
            f.fds.clear()
        else:
            assert code == 0, f"probe returned {code:#x}"
            assert len(data) == 2 * LVP_HEAD, f"record is {len(data)} B"
            h = _lvp_head(data[-LVP_HEAD:])
            assert h["magic"] == LVP_MAGIC and h["dumped"] == 0, h
            if mode == "cancelled":
                assert h["result"] == LVP_NOT_CLEANING, h
                assert h["before"][2] == 1 and h["settled"][2] == 0, "lock snapshots wrong"
            elif mode == "delayed":                 # start still queued after the 3 s wait
                assert h["result"] == 2 and h["after"][0] == 2, h
            else:                                   # refused: no stop for a refused start
                assert acts == [start], f"refused start was stopped {posts}"
                assert h["result"] == 3 and m.rd(MAIN_STATE) == 8, h
        for _, _, copy in posts:             # MainCtrl frees each act copy after handling it
            m.call(0xFFB17F38, (copy,))
        # One-shot: later ticks, even with the lock still held, write and post nothing more.
        before, count = dict(f.card), len(posts)
        f.card_log.clear()
        for _ in range(3):
            f.step()
        assert f.card == before and len(posts) == count and not f.card_log, "the probe repeated"
        if os.environ.get("SL_LV_DIAG") and mode == "live":
            assert blink_code(f, lamp) == 4, "the probe ran without lamp code 4"
        assert bool(lamp) == bool(os.environ.get("SL_LV_DIAG")), "lamp use differs from the build"
        assert m.rd(heap + 0x20) == baseline, "probe leaked heap or left the module loaded"
        assert m.rd(REC_FLAG + 8) & 1 == 1 and not f.fio_open


LAMP_ON, LAMP_OFF = 0xFFACD70C, 0xFFACD6D0          # Canon's CF-lamp routines (rom30d.h)


def lamp_stubs(f):
    """Record the resident's calls to Canon's CF-lamp routines as (on, hold)."""
    calls = []
    f.m.stubs[LAMP_ON] = lambda _: calls.append((1, f.reg(UC_ARM_REG_R0)))
    f.m.stubs[LAMP_OFF] = lambda _: calls.append((0, f.reg(UC_ARM_REG_R0)))
    return calls


def blink_code(f, calls, ticks=64):
    """Step 64 ticks (two 3.2 s cycles) and return the flashes per cycle."""
    calls.clear()
    for _ in range(ticks):
        assert f.step() == 100, "the diagnostic guest stopped stepping"
    assert len(calls) == ticks and all(hold == 0 for _, hold in calls), f"lamp calls {calls}"
    on = [v for v, _ in calls]
    runs = sum(1 for i in range(ticks) if on[i] and not on[i - 1])
    assert runs % 2 == 0, f"uneven lamp cycles {on}"
    return runs // 2


def lv_probe_diag(rom, built):
    """SL_LV_DIAG=1 diagnostic build only (run with --only): while MainCtrl's GUI lock [0x1CA4]
    holds, the CF lamp flashes the furthest gate the armed E1 probe reached, every 32 ticks:
    1 capture busy, 2 card lock refused, 3 module load failed (4, the module ran:
    lv_probe_session). A retired guest holds the lamp lit. Every lamp call goes to Canon's own
    routines with hold 0. [EMU] control flow only."""
    assert os.environ.get("SL_LV_DIAG"), "lv_probe_diag needs the SL_LV_DIAG=1 build"
    for mode, want in (("capture", 1), ("recorder", 2), ("heap", 3), ("retired", None)):
        f = Fixture(rom, built)
        m = f.m
        calls = lamp_stubs(f)
        f.install()
        m.u.mem_write(f.symbols["S"] + S_DIAG + 0x53, b"\x01")    # Live View test armed
        for _ in range(3):
            f.step()
        assert not calls and not f.card_log, f"{mode}: lamp or card used without the lock"
        if mode == "capture":
            m.wr(CAPTURE + 8, 0x10D)
        elif mode == "recorder":
            m.wr(REC_FLAG, 4)                         # SRec_Cf's flag is not the parked object
        elif mode == "heap":
            m.wr(HEAP_MOCK + 0x20, 0x1000)
        else:
            m.wr(MAIN_STATE, 0x40)                    # MainCtrl's shutdown phase
        m.wr(LV_LOCK, 1)
        if want is None:
            for _ in range(3):
                assert f.step() == 1000, "powering off did not retire the guest"
            assert calls and set(calls) == {(1, 0)}, f"retired lamp calls {calls}"
        else:
            got = blink_code(f, calls)
            assert got == want, f"{mode}: lamp code {got}, expected {want}"
            assert not f.card_log and not f.fio_open, f"{mode}: card used {f.card_log}"
        m.wr(LV_LOCK, 0)
        if want is not None:
            calls.clear()
            f.step()
            assert not calls, f"{mode}: lamp driven after the lock dropped"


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


def require_build_rejection(name, directory, mutation, pair_dir=None):
    try:
        build(directory, mutation, pair_dir=pair_dir)
    except subprocess.CalledProcessError:
        print(f"REJECTED {name}: build.sh rejected control")
    else:
        raise AssertionError(f"build.sh accepted control for {name}")


def main():
    if not __debug__:
        raise SystemExit("run without Python optimization so assertions are active")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("main_firmware", type=Path)
    parser.add_argument("--only", action="append", default=[],
                        help="Run a named scenario or behavioral control (repeatable).")
    args = parser.parse_args()
    rom = args.main_firmware.read_bytes()
    assert args.only or not os.environ.get("SL_LV_DIAG"),         "SL_LV_DIAG builds the diagnostic resident: run only lv_probe_diag / lv_probe_session"
    assert hashlib.sha256(rom).hexdigest() == ROM_HASH, "requires the pinned Canon 30D 1.0.6 image"

    with tempfile.TemporaryDirectory(prefix="sl-r78-") as tmp:
        directory = Path(tmp)
        cases = (canon_gui_geometry, neutral_chroma_palette, interactive_menu, develop_session,
                 view_session, themed_view_session, lab_session, lab_preview_session, clock_tick_coexistence,
                 menu_mode_and_half_shutter, jump_and_restore, playback, capture, draw_preemption,
                 shutdown, guards_and_ownership, registration_race, background_replacement,
                 stock_modal, interleaving, native_session, delete_recycled_window_race,
                 framebuffer_and_rom_guards, jump_menu_entry, lv_probe_session, failed_start,
                 stack_headroom_audit)
        controls = [
            ("recycled_handle_token", native_session, ("user != pending", "((void)user, 0)")),
            ("fatal_allocator", native_session,
             ("ROM(SL_MM_FN_ALLOC,", "ROM(SL_MM_FN_ALLOC_MEMORY,")),
            ("window_free_leak", native_session,
             ("if (record) { free_win(record); return 1; }",
              "if (record) { return 1; }")),
            ("draw_blocked_not_recorded", draw_preemption,
             ("if (!may_draw(pending, owned)) { S.blocked_draw = pending; break; }",
              "if (!may_draw(pending, owned)) { break; }")),
            ("delete_recycled_race", delete_recycled_window_race,
             ("    } else if (!powering_off() && capture_idle()) {\n        record = find_owned_window_locked();",
              "    } else if (!powering_off() && capture_idle()) {\n        record = (native_window *)S.window;")),
            ("fb_guard_bypass", framebuffer_and_rom_guards,
             ("if ((fb & 0xE0000003u) || phys < SL_MM_SYS_POOL_START",
              "if (fb == 0 || phys < 0x1000u")),
            ("rom_fingerprint_bypass", framebuffer_and_rom_guards,
             ("if (!rom_verified()) return retire_guest(0);",
              "if (0 && !rom_verified()) return retire_guest(0);")),
            ("publication_order", jump_and_restore,
             ("S.window_request = pending;\n                S.window = (uintptr_t)record;\n"
              "                WORD(head + 0x28) = (uintptr_t)record;\n"
              "                WORD(GUI_WINDOW_HEAD) = (uintptr_t)record;",
              "WORD(head + 0x28) = (uintptr_t)record;\n"
              "                WORD(GUI_WINDOW_HEAD) = (uintptr_t)record;\n"
              "                S.window_request = pending;\n                S.window = (uintptr_t)record;")),
            ("playback", playback, ("if (pending & 1u) S.ui.request = pending + 1u;\n    return 1;",
                                    "if (pending & 1u) S.ui.request = pending + 1u;\n    return 0;")),
            ("capture", capture, ("(b & 0x0Du) == 0x0Cu", "(b & 0x0Du) != 0")),
            ("q5_capture_polarity_inverted", jump_menu_entry,
             ("(b & 0x0Du) == 0x0Cu", "(b & 0x0Fu) == 0x0Du")),
            ("q5_lcd_disabled_inverted", jump_menu_entry,
             ("return WORD(LCD_ON) == 1 && WORD(LCD_DISABLED) == 0;",
              "return WORD(LCD_ON) == 1 && WORD(LCD_DISABLED) == 1;")),
            # JUMP full-control entry through Canon's Menu.
            ("jump_menu_not_requested", jump_menu_entry,
             ("rc1(R_GUI_MODE_REQ, 2u);", "(void)0;")),
            ("jump_opens_without_canon_menu", jump_menu_entry,
             ("(WORD(GUI_MODE) != 2u || !lcd_is_on() || !stock_allows_panel())", "(0)")),
            ("jump_close_stays_in_canon_menu", jump_menu_entry,
             ("rc1(R_GUI_MODE_REQ, 0);", "(void)0;")),
            ("jump_close_ignores_dismissal", jump_menu_entry,
             ("session == S.jump_request && session != S.dismissed &&", "session == S.jump_request &&")),
            ("jump_play_requests_idle", jump_menu_entry,
             ("        S.jump_request = 0;   /* Canon's own command", "        /* Canon's own command")),
            ("jump_internal_cmd_cancels", jump_menu_entry,
             ("    if ((pending & 1u) && pending == S.jump_request && !S.window && !is_menu_cmd(command))\n        return 1;\n",
              "")),
            ("draw_preemption", draw_preemption,
             ("if (!may_draw(pending, owned)) { S.blocked_draw = pending; break; }",
              "if (0) { S.blocked_draw = pending; break; }")),
            ("shutdown", shutdown, ("0x4040u", "0u")),
            ("guards_and_ownership", guards_and_ownership,
             ("!S.retired && (!manager_alive()", "0 && (!manager_alive()")),
            ("registration_race", registration_race,
             ("WORD(CTRL_PREFILTER) == (uintptr_t)expected", "((void)expected, 1)")),
            ("background_replacement", background_replacement,
             ("if (!manager_alive()) {",
              "if (!shooting_background(WORD(GUI_WINDOW_TAIL), 1)) {")),
            ("stock_modal", stock_modal,
             ("ok = mode == S.open_mode &&\n"
              "                 guest_window_matches(head, S.window, S.window_request) &&\n"
              "                 WORD(head + 0x28) == 0 && WORD(head + 0x2C) == u &&\n"
              "                 ram_object(u, sizeof(native_window)) && WORD(u + 0x28) == head;",
              "ok = head != 0 && u != 0;")),
            ("interleaving", interleaving,
             ("} else if (!can_open_head(pending, head, mode)) {",
              "} else if (pending != S.ui.request || !capture_idle()) {")),
            # Q5c display regressions: each assumption, restored alone, loses the panel.
            ("q5b_half_height_guard", jump_and_restore,
             ("return hh <= 1 && WORD(GUI_BACKGROUND)", "return hh == 0 && WORD(GUI_BACKGROUND)")),
            ("q5b_320_context", jump_and_restore,
             ("WORD(ctx + 4) != VIEW_STRIDE || WORD(ctx + 8) != VIEW_W ||\n"
              "        WORD(ctx + 0xC) != VIEW_ROWS",
              "WORD(ctx + 4) != 320 || WORD(ctx + 8) != 320 ||\n"
              "        WORD(ctx + 0xC) != 240")),
            ("full_height_rows", jump_and_restore,
             ("last = (unsigned)(y + h - 1) >> hh;",
              "last = (unsigned)(y + h - 1);")),
            ("q5b_palette_rule", jump_and_restore,
             ("ui", "if (e[0] <= fl) return 0;",
              "if (((void)fl, e[0] != 0 && e[0] != 0xFF)) return 0;")),
            ("lower_level_ink", jump_and_restore,
             ("ui", "unsigned fl = p < 2u ? 0xEFu : 0x3Fu",
              "unsigned fl = 0x3Fu")),
            # Q6/Q6b/Q7 interactive menu, neutral-chroma, MENU+DELETE, half-shutter, and loader controls.
            ("q6_green_info_palette", neutral_chroma_palette,
             ("ui", "mc = (p & 1u) ? 512u : 24u;", "mc = 512u;")),
            ("q6_ctrl_leaks_menu_to_canon", interactive_menu,
             ("ui", "if (cmd == CMD_JUMP || cmd == CMD_MENU || cmd == CMD_DELETE) {\n        u->request = pending + 1u;\n        return 0;",
              "if (cmd == CMD_JUMP || cmd == CMD_MENU || cmd == CMD_DELETE) {\n        u->request = pending + 1u;\n        return 1;")),
            ("q6_ctrl_not_detached_on_close", interactive_menu,
             ("ctrl_stack_op(0);\n        int rc = destroy_panel();",
              "int rc = destroy_panel();")),
            ("q6_keep_cr2_mutable", interactive_menu,
             ("ui", "static const uint8_t OPT_CNT[9]  = {14, 4,  3,  5,  1,",
              "static const uint8_t OPT_CNT[9]  = {14, 4,  3,  5,  2,")),
            ("q6b_half_shutter_ignored", menu_mode_and_half_shutter,
             ("(WORD(SHUTTER_STATE) & 7u) == 0", "1")),
            ("q6b_jump_opens_in_menu", menu_mode_and_half_shutter,
             ("(command == CMD_JUMP && mode == 0)", "(command == CMD_JUMP)")),
            ("q7_module_heap_leak", interactive_menu,
             ("if (rc > 0) { q7_unload_module(1); leave_jump_menu(session); }",
              "if (rc > 0) { q7_unload_module(0); leave_jump_menu(session); }")),
            ("q7_menu_does_not_cancel", develop_session,
             ("(req != u->request ? Q7_WHY_REQUEST : 0u) |", "0u |")),
            ("q7_lost_session_released", develop_session,
             ("    int restore = BYTE(CF_PROTECT_GEN) == S.cf_gen;\n", "    int restore = 1;\n")),
            # The per-call poll is the module's loss latch: taking LOST for GO lets the job read
            # the CR2s after Canon took the card. (Cleanup's close/remove guards are a second,
            # redundant layer, so mutating only one of them is an equivalent mutant.)
            ("q7_module_io_after_loss", develop_session,
             ("main", "    if (st == Q7_LOST) { io->lost = 1; return Q7_LOST; }",
              "    if (st == Q7_LOST) st = Q7_GO;")),
            ("q7_partial_output_kept", develop_session,
             ("main", "            else svc->remove(io->out_path);", "            else (void)0;")),
            # Q7b diagnostic record, card log and VIEW controls.
            ("q7b_why_bits_dropped", develop_session,
             ("if (why) return (int)(why | Q7_CANCEL);", "if (why) return Q7_CANCEL;")),
            ("q7b_diag_not_recorded", develop_session,
             ("main", "    if (st != Q7_GO) diag_event(io, st);", "    (void)0;")),
            ("q7b_card_log_not_saved", develop_session,
             ("main", "    if (u && (u->diag_flags & Q7D_UNSAVED)) save_diag(&g_io);", "    (void)u;")),
            ("q7b_view_not_painted", view_session,
             ("ui", "    if (q7_viewing) {\n        paint_view(dst, r, ink);", "    if (0) {\n        paint_view(dst, r, ink);")),
            ("q84_no_settings_palette", themed_view_session,
             ("main", "    svc->palette(theme_live);", "    (void)svc;")),
            ("q84_theme_drifts_from_spec", themed_view_session,
             ("main", "{166, 75, 161}", "{165, 75, 162}")),
            ("q84_multi_exp_shows_auto_size", interactive_menu,
             ("ui", "multi ? 2u : ", "0u ? 2u : ")),
            ("q84_no_color_view", themed_view_session,
             ("ui", "        if (q8_view_color_visible()) return VIEW_COLOR;", "        if (0) return VIEW_COLOR;")),
            ("six_tile_home_skipped", interactive_menu,
             ("ui", "static uint8_t g_open, g_row;", "static uint8_t g_open = 1, g_row;")),
            ("lv_film_set_ignored", interactive_menu,
             ("ui", "            u->lv_film = (uint8_t)!u->lv_film;", "            (void)0;")),
            # E1 Live View probe: armed by SET, run only inside Canon's sensor cleaning, once.
            ("lv_probe_set_ignored", lv_probe_session,
             ("ui", "            u->lv_probe = (uint8_t)!u->lv_probe;   /* E1: 0 or 1 */", "            (void)0;")),
            ("lv_probe_without_lock", lv_probe_session,
             ("if (S.ui.lv_probe & WORD(GUI_LOCK_FLAG)) q7_run_develop(0);",
              "if (S.ui.lv_probe) q7_run_develop(0);")),
            ("lv_probe_display_gate", lv_probe_session,
             ("    if (S.ui.lv_probe & WORD(GUI_LOCK_FLAG)) return 1;\n", "")),
            ("lv_probe_not_one_shot", lv_probe_session,
             ("main", "    if (lv_probe) ctx->ui->lv_probe = 0;\n", "")),
            ("lv_probe_ignores_cancel", lv_probe_session,
             ("lvprobe", "if (WORD(LOCK_FLAG) != 1u || (WORD", "if ((WORD")),
            ("lv_probe_stop_needs_state", lv_probe_session,
             ("lvprobe", "    if (WORD(MAIN_STATE) != ST_FAILED) {",
              "    if (WORD(MAIN_STATE) & (ST_LIVE | ST_DEFERRED)) {")),
            ("lv_probe_close_after_loss", lv_probe_session,
             ("lvprobe", "if (held(f, ctx) && svc->close(f->fd) != 0)", "if (svc->close(f->fd) != 0)")),
            ("lv_probe_create_after_loss", lv_probe_session,
             ("lvprobe", "        if (held(f, ctx)) f->fd = svc->create(path, 0x1A4);",
              "        f->fd = svc->create(path, 0x1A4);")),
            ("info_does_not_return_home", interactive_menu,
             ("ui", "        g_open = 0;              /* INFO: back to the tiles */", "        (void)0;")),
            ("q7b_view_dithered", view_session,
             ("ui", "p = (e >> 8) >= 8u ?", "p = (e >> 8) > ((tx ^ ty) & 15u) ?")),
            ("q8_lab_preview_dithered", lab_preview_session,
             ("lab", "packed[i] = (uint8_t)(q << 4 | q);",
              "packed[i] = (uint8_t)(q << 4 | (q ^ 1u));")),
            ("q7b_view_takes_oldest", view_session,
             ("main", "if (key > best_key) { best_key = key;", "if (!best_key || key < best_key) { best_key = key;")),
            # Q7c clock-tick coexistence and non-blanket controls.
            ("q7c_clock_tick_cancels_develop", clock_tick_coexistence,
             ("if (command == CMD_CLOCK_TICK) return 1;",
              "if (0 && command == CMD_CLOCK_TICK) return 1;")),
            ("q7c_clock_tick_leaks_to_canon", clock_tick_coexistence,
             ("ui", "if (cmd == CMD_CLOCK_TICK) return 0;",
              "if (0 && cmd == CMD_CLOCK_TICK) return 0;")),
            ("q7c_clock_tick_blanket_06", clock_tick_coexistence,
             ("if (command == CMD_CLOCK_TICK) return 1;",
              "if ((command & 0xFFu) == 6u) return 1;")),
            # Q8 Develop Lab: Canon's DCF routines assert on a NULL manager; JPEG-only is named.
            ("q8_lab_skips_manager_check", lab_session,
             ("main", "    if (!WORD(DCF_MANAGER)) return -1;", "    (void)0;")),
            ("q8_lab_noraw_not_reported", lab_session,
             ("main", "    if (!has_cr2) return has_jpg ? Q8_E_NORAW : Q8_E_PHOTO;",
              "    if (!has_cr2) return Q8_E_PHOTO;")),
            ("q8_lab_skips_dirty_repaint", lab_preview_session,
             ("    if (u->menu_dirty) repaint_panel(req);",
              "    (void)0;")),
            ("q8_lab_allows_unpainted_set", lab_preview_session,
             ("main", "            if (q8_lab.painted_gen != gen) { rc = Q8_E_DISPLAY; break; }",
              "            (void)gen;")),
            # JUMP owns the whole screen; the Lab's FULL colour lives on Canon's image plane.
            ("jump_leaves_canon_margin", interactive_menu,
             ("ui", "        fill_bytes(a->dst, LEFT, edge);\n", "")),
            ("lab_full_opaque_overlay", lab_preview_session,
             ("main", "if (full) g_lab.yuv[2u * 4u] = 0x00u;", "if (full) (void)0;")),
            ("lab_color16_keeps_plane", lab_preview_session,
             ("main", "if (!full && svc->image && svc->image(NULL) != 0)", "if (0)")),
            ("lab_plane_not_restored", lab_preview_session,
             ("main", "    if (svc->image && svc->image(NULL) != 0) plane_raw = NULL;", "    (void)0;")),
            ("lab_keeps_stale_saved_frame", lab_preview_session,
             ("main", " || WORD(PLANE_ADDR) != g_plane.ours;", ";")),
            ("lab_restores_over_canon_frame", lab_preview_session,
             ("main", "if (WORD(PLANE_ADDR) == g_plane.ours) {", "if (1) {")),
            ("q7_skip_icache_inv", interactive_menu,
             ("rc0(R_DC_CLEAN_ALL);\n            rc0(R_IC_INV_ALL);",
              "rc0(R_DC_CLEAN_ALL);")),
        ]
        dirs = [directory / f"build{i}" for i in range(len(controls) + 6)]
        for path in dirs:
            path.mkdir()
        mod_a, mod_b = dirs[0] / "mod", dirs[1] / "mod"
        mod_a.mkdir()
        mod_b.mkdir()
        eng_a = build_module(mod_a)
        eng_b = build_module(mod_b)
        assert eng_a == eng_b, "SL/ENGINE.BIN did not reproduce byte-for-byte"
        built = build(dirs[0], pair_dir=mod_a)
        if args.only:
            selected = set(args.only)
            named_cases = {case.__name__: case for case in cases + (lv_probe_diag,)}
            named_controls = {name: (case, mutation) for name, case, mutation in controls}
            named_controls["lv_probe_diag_skips_gate"] = (lv_probe_diag, ("    DIAG(3);\n", ""))
            assert selected <= set(named_cases) | set(named_controls), f"unknown checks {selected}"
            for name in args.only:
                if name in named_cases:
                    named_cases[name](rom, built)
                    print(f"PASS {name}")
                else:
                    case, mutation = named_controls[name]
                    out = directory / name
                    out.mkdir()
                    require_rejection(case, name, rom, build(out, mutation, pair_dir=mod_a))
            return 0
        built2 = build(dirs[1], pair_dir=mod_b)
        assert built[0] == built2[0], "r78.bin did not reproduce byte-for-byte"
        assert built[1] == built2[1], "r78.elf did not reproduce byte-for-byte"
        assert built[2] == built2[2] and built[3] == built2[3], "symbols/.su did not reproduce"
        for case in cases:
            case(rom, built)
            print(f"PASS {case.__name__}")

        # Build-time stack gate control: a 192-byte local buffer must fail build.sh.
        require_build_rejection(
            "stack_frame_budget", dirs[2],
            ("    uint32_t pending;\n    S.tick_count++;\n",
             "    volatile uint8_t pad[192];\n    pad[S.tick_count & 191u] = 1;\n"
             "    uint32_t pending;\n    S.tick_count += pad[0];\n"),
            pair_dir=mod_a)
        # Build-time ARMv5TE ROM-boundary control: tail-calling ROM must fail build.sh.
        require_build_rejection(
            "arm_rom_boundary_gate", dirs[3],
            ("static ARM_ROM unsigned lock_irq(void)",
             "static NOINLINE unsigned lock_irq(void)"),
            pair_dir=mod_a)

        # Mutate only the mapped copies. The source firmware file stays read-only.
        require_rejection(jump_and_restore, "dispatch bypasses the observer",
                          keys.patch(rom, 0xFF90F438, 0xE3A00001), built)
        require_rejection(jump_and_restore, "window deletion skips stock repaint",
                          keys.patch(rom, 0xFF92F984, 0xE1A00000), built)
        for path, (name, case, mutation) in zip(dirs[4:4 + len(controls)], controls, strict=True):
            require_rejection(case, name, rom, build(path, mutation, pair_dir=mod_a))
        code, elf, symbols, su, eng = built
        version = subprocess.check_output([os.getenv("CROSS", "arm-none-eabi-") + "gcc",
                                           "--version"], text=True, timeout=10).splitlines()[0]
        print(f"{version}")
        print(f"reproduced BIN {len(code)} B (SHA-256 {hashlib.sha256(code).hexdigest()})")
        print(f"reproduced ELF {len(elf)} B (SHA-256 {hashlib.sha256(elf).hexdigest()})")
        print(f"reproduced ENGINE.BIN {len(eng)} B (SHA-256 {hashlib.sha256(eng).hexdigest()})")
        print(f"load + BSS {symbols['_bss_end'] - symbols['_start']} B / 8192 B reserve")
        print("static stack worst frame:", max((v[0], k) for k, v in su.items()),
              f"draw_panel={su['draw_panel'][0]} B draw_panel_body={su['draw_panel_body'][0]} B "
              f"observe_command={su['observe_command'][0]} B menu_controller={su['menu_controller'][0]} B "
              f"q7_check={su['q7_check'][0]} B sl_task={su['sl_task'][0]} B "
              f"sl_r78_30d_step={su['sl_r78_30d_step'][0]} B")
        print(f"dynamic stack peaks: sl_task={STACK_PEAKS['sl_task']} B / {TASK_STACK_SIZE - VX_NAME_RESERVE} B "
              f"(headroom {TASK_STACK_SIZE - VX_NAME_RESERVE - STACK_PEAKS['sl_task']} B), "
              f"ctrl_observer={STACK_PEAKS['ctrl_observer']} B, gui_draw={STACK_PEAKS['gui_draw']} B")
        print(f"PASS {len(cases)} scenario groups, {len(controls) + 4} controls rejected")


if __name__ == "__main__":
    main()
