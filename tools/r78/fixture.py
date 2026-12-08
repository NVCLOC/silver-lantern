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

import sys as _sys
_TOOLS_DIR = str(Path(__file__).resolve().parent.parent)
if _TOOLS_DIR not in _sys.path:
    _sys.path.insert(0, _TOOLS_DIR)

import normal_input_check as keys
import verify_native_gui as gui
import startup_lifecycle_emu as startup

ROOT = Path(__file__).resolve().parent.parent.parent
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


