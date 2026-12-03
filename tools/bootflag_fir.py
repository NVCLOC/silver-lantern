#!/usr/bin/env python3
"""bootflag_fir.py -- package and verify Q2, the EOS 30D bootflag enabler FIR (M4).

The enabler (payload/text/bootflag.c, built by build_bootflag.sh) is a client of the
hardware-verified SL text and SL input glue, packaged exactly like the SL input FIR
(sl_input_fir.place: the dialog draw-callback word and the message-task case-7 word, nothing
else; Canon's FIR check still fails, so the flasher only shows its error dialog). Its one
persistent write is made by Canon's own block read-modify-write 0x8022A8(0xF8000004, -1), from
Canon's message task, after a read-only decision on the first key and a two-SET confirmation on
the action page. Design, operator sheet and acceptance criteria:
docs/Q2_BOOTFLAG_ENABLER_30D.md.

Usage:
  bootflag_fir.py <30d00106.fir> <30d00106 decrypted> <bootflag.bin> <bootloader 64K>
                  [<out 30D00107.FIR>] [--no-controls]

Offline verification (aborts on any failure; host/emulator results only, no camera evidence):
  EN1 container   cfw_fir.selfcheck: round trip, checksum, ModelID, flasher differs only in the
                  two words, emulated FIR check takes the error (dialog) path
  EN2 [RE]        flasher anchors: the entry writes the flash key, the MTD install precedes the
                  FIR check on the straight-line path, Canon's case 2 calls the same RMW on the
                  same sector, the RMW's lookup/erase/program calls (+ a moved-anchor control)
  EN3 decision    every precondition: already set, marker, RAM-exec, word 3 / rest, MTD
                  geometry, sector changed between read and write; refusals write nothing
  EN4 write       one RMW call (0xF8000004, -1); Canon's driver erases sector 0 and programs
                  4096 halfwords; result {w0, -1, w2, w3}, rest and sectors 1-7 unchanged,
                  DONE_OK; the bootloader model then gives FLAGGED_STOCK / CARD_BOOT
  EN5 arming      no write on the first key, on pages 0/1, on one SET, after a dial disarm,
                  or a second time after DONE; zero flash reads before the first key or in draws
  EN6 failures    incomplete erase, DQ5 timeouts, silent program misses -> WRITE FAILED
  EN7 tears       every power-loss point of the write, as replayed and as a real cut, classified
                  by the bootloader model; each class's exit run end to end with the recovery
                  images; the only class without a card exit is {marker -1, flag != -1, RAM-exec -1}
  EN8 confinement blob code writes only its stack and itself; flash is written only inside
                  0x8022A8; message-task stack measured on Canon's own task; no forbidden
                  instruction; every glyph exists and fits; preview PNG
  controls        source-mutated builds (and two packaging mutations) must each be rejected

The flasher is Canon's, booted in Unicorn as the camera boots it: entry 0x800030 (writes the
flash key), usrRoot's memInit, the heap partition 0x8C2BEC(0x1000000, 0x8000000) and task library
as 0x801104..0x801110, the MTD install 0x8D2928(0xF8000000) as 0x801178..0x80117C, and the
message task created by Canon's CreateTask as on the error path. Flash is the gated NOR model
of recovery_payloads_check (write gate, DQ5, incomplete erase, cuts).
GPLv2. Part of Silver Lantern.
"""
import hashlib, os, shutil, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cfw_fir
from cfw_fir import LOAD, u32
import sl_text_fir as T
from sl_text_fir import CB_POOL, SL_BASE, WIN, CTX, USER, FULL, STOP
from sl_input_fir import (MSG7_JT, RELAY, RELAY_END, SHOW, FLUSH, GUI_POST, TIMESTAMP, EV,
                          canon_relay, mpu_post, place)
import bootloader_check as blc
import dflags_check as dfc
import recovery_payloads_check as rpc

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ON, S0, SECTOR = dfc.ON, dfc.FLASH, dfc.SECTOR
FIND, INFO, RMW = 0x8CD080, 0x8CCF50, 0x8022A8        # MTD lookup, geometry, block RMW [RE]
ERASE, PROGRAM = 0x8CCDE0, 0x8CCCDC                   # called by the RMW [RE]
MEM_INIT, HEAP, TASKLIB, INSTALL = 0x8ED0F8, 0x8C2BEC, 0x8C1A50, 0x8D2928
CREATE, ALLOC, MSG_TASK = 0x8C1F28, 0x8C2C84, 0x806210
HEAP_LO, HEAP_HI, UNCACHED = 0x1000000, 0x8000000, 0x10000000
STOCK = (0, 0, ON, ON)                                # after Canon's launch rewrite (DF1)
BOARD_ID = 0x80000213                                 # synthetic; shown only
STUBS = {**T.PRIMS, SHOW: ("show", 1), FLUSH: ("flush", 0), GUI_POST: ("post", 4),
         TIMESTAMP: ("ts", 1)}

SET, CW, CCW = (0xA6, 0x00), (0xAA, 0x01), (0xAA, 0xFF)   # [EXEC] SL input: SET, QCD +-1
MAIN_CW, CW2, CW3, OTHER = (0xA9, 0x01), (0xAA, 0x02), (0xAA, 0x03), (0xA0, 0x01)
KEYS = (SET, CW, CCW, MAIN_CW, CW2, CW3, OTHER)
ORACLE = {}                                           # key -> Canon's GUI events (canon_relay)

IDLE, READY, ARMED, WRITING, ALREADY, REFUSED, DONE_OK, DONE_FAIL = range(8)
STATE = [b"", b"CLEAR: SET TWICE WRITES", b"ARMED: SET WRITES", b"WRITING: DO NOT TOUCH",
         b"ALREADY SET: NO WRITE", b"REFUSED: NO WRITE", b"BOOTFLAG SET: VERIFIED", b"WRITE FAILED"]
R_MARKER, R_RAMEXEC, R_LAUNCH, R_MTD, R_CHANGED = range(1, 6)


def anchors(dec):
    """EN2 [RE]: the flasher facts the enabler relies on, read from Canon's 1.0.6 flasher."""
    w = lambda a: u32(dec, a - LOAD)
    bl = lambda at, to: 0xEB000000 | (((to - at - 8) >> 2) & 0xFFFFFF)
    # FIR entry: r0 = 2, then 0x800084 stores the flash key 0xD9C50000 to [0xC0000010].
    assert (w(0x800030), w(0x800034)) == (0xE3A00002, 0xEA000012), "FIR entry moved"
    assert [w(a) for a in range(0x800090, 0x80009C, 4)] == [0xE3A00103, 0xE59F101C, 0xE5801010] \
        and w(0x8000B8) == rpc.FLASH_KEY, "entry no longer writes the flash key"
    # 0x801150: MTD install on 0xF8000000, then only calls (no branch) up to the FIR check.
    assert (w(0x801178), w(0x80117C)) == (0xE3A0033E, bl(0x80117C, INSTALL)), "MTD install moved"
    for a in range(0x801180, 0x801250, 4):
        x = w(a)
        assert x >> 24 in (0xEB, 0xE3, 0xE5, 0xE1) and not (x >> 24 == 0xE5 and (x >> 12) & 0xF == 15), \
            "not straight-line between the MTD install and the FIR check at 0x%X" % a
    assert w(0x801248) == bl(0x801248, 0x8012B4) and w(0x8012C4) == bl(0x8012C4, 0x801624), \
        "FIR check call moved"
    # Canon's case 2: 0x8022A8(0xF8000000, -1) before the update, (0xF8000000, 0) after.
    assert [w(a) for a in (0x806358, 0x80635C, 0x806360, 0x806388, 0x80638C, 0x806390)] == [
        0xE3A0033E, 0xE3E01000, bl(0x806360, RMW), 0xE3A0033E, 0xE3A01000, bl(0x806390, RMW)], \
        "Canon's case-2 marker RMW calls moved"
    # The RMW: lookup + geometry as the blob's mtd_ok, word store, erase, program.
    assert (w(0x8022CC), w(0x8022E8), w(0x802390), w(0x802398), w(0x8023C0)) == (
        bl(0x8022CC, FIND), bl(0x8022E8, INFO), 0xE5832000, bl(0x802398, ERASE),
        bl(0x8023C0, PROGRAM)), "0x8022A8 changed"
    assert w(MSG7_JT) == RELAY, "case-7 jump-table word moved"


# ---- the flasher, booted ----------------------------------------------------------------

class Flash(rpc.GatedFlash):
    """GatedFlash that knows which Canon call is running (set by Machine) and keeps the
    sector-0 state before every operation (words 0-3, bytes 16..8191 not 0xFF)."""

    def __init__(self, image, **kw):
        super().__init__(image, **kw)
        self.where, self.snaps, self.stray, self.blob_reads = None, [], 0, 0

    def _op(self, uc, op):
        rest = self.mem[16:SECTOR]
        self.snaps.append((struct.unpack_from("<4I", self.mem, 0), len(rest) - rest.count(0xFF)))
        return super()._op(uc, op)

    def write(self, uc, off, size, value, ud):
        if self.where != RMW:
            self.stray += 1
        super().write(uc, off, size, value, ud)

    def read(self, uc, off, size, ud):
        if self.where is None:
            self.blob_reads += 1
        return super().read(uc, off, size, ud)


class Machine:
    """Canon's flasher booted in Unicorn with the packaged image and a sector-0 state; then
    keys through Canon's MPU dispatcher and the patched case 7 on Canon's own message-task
    stack, and draws through the patched callback. Canon's GUI primitives are stubs; Canon's
    MTD code (0x8CD080, 0x8CCF50, 0x8022A8 and all they call) runs as is."""
    _mpu = {}

    def __init__(self, img, words=STOCK, rest=None, board=BOARD_ID, **flash):
        from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
        from unicorn import arm_const as A
        self.A, self.img, self.end = A, img, LOAD + len(img)
        self.R = [getattr(A, "UC_ARM_REG_R%d" % i) for i in range(4)]
        self.SAVED = [getattr(A, "UC_ARM_REG_R%d" % i) for i in range(4, 11)]
        mu = self.mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        mu.ctl_set_cpu_model(A.UC_CPU_ARM_946)
        mu.mem_map(0, 0x200000)                               # flasher RAM, sysMemTop [RE]
        mu.mem_map(LOAD, (len(img) + 0xFFFF) & ~0xFFFF)
        mu.mem_write(LOAD, bytes(img))
        mu.mem_map(0xC0000000, 0x1000000)
        mu.mem_map(HEAP_LO, HEAP_HI - HEAP_LO)

        def unc_r(uc, off, size, _):                          # uncached alias (BL12)
            return int.from_bytes(uc.mem_read(HEAP_LO + off, size), "little")

        def unc_w(uc, off, size, val, _):
            uc.mem_write(HEAP_LO + off, (val & ((1 << 8 * size) - 1)).to_bytes(size, "little"))
        mu.mmio_map(UNCACHED + HEAP_LO, 0x1000000, unc_r, None, unc_w, None)
        self.fl = Flash(dfc.flash_image(words, rest, board), **flash)
        mu.mmio_map(S0, dfc.FLASH_LEN, self.fl.read, None, self.fl.write, None)

        def dma(uc, addr, size, _):                           # 0x8000FC(src, dst, words)
            s, t, n = (uc.reg_read(r) for r in self.R[:3])
            uc.mem_write(t, bytes(uc.mem_read(s, 4 * n)))
            uc.reg_write(A.UC_ARM_REG_PC, uc.reg_read(A.UC_ARM_REG_LR))
        mu.hook_add(UC_HOOK_CODE, dma, begin=0x8000FC, end=0x8000FC)
        mu.reg_write(A.UC_ARM_REG_SP, 0x1900)
        mu.reg_write(self.R[0], 2)
        mu.mem_write(0xC0000000, struct.pack("<I", rpc.FLASH_EN_MASK))  # stage 2's FLASH_EN [RE]
        mu.emu_start(0x800030, 0x80108C, count=5_000_000)
        assert mu.reg_read(A.UC_ARM_REG_PC) == 0x80108C, "flasher boot did not reach usrRoot"
        a0, a1 = (mu.reg_read(r) for r in self.R[:2])
        self._boot(MEM_INIT, a0, a1)
        self._boot(HEAP, HEAP_LO, HEAP_HI)
        self._boot(TASKLIB)
        assert self._boot(INSTALL, S0) == 0, "Canon's MTD install failed"
        self.dev = self._boot(FIND, S0 + 4)
        out = self._boot(ALLOC, 8)
        assert self._boot(INFO, self.dev, out, out + 4) == 0
        self.base, self.table = struct.unpack("<II", mu.mem_read(out, 8))
        obj = self._boot(CREATE, 0, 0x19, 0, MSG_TASK, 0)     # the error path's message task
        self.tcb = struct.unpack("<I", mu.mem_read(obj + 0x5C, 4))[0]
        self.stack_lo = self.tcb - 0x1000 + 12                # below: the task name (taskStackAllot)
        self.fp = self.tcb - 0x40                             # generous room for vxTaskEntry
        self.msgbuf = self._boot(ALLOC, 12)
        self.draw_hi = self._boot(ALLOC, 0x1000) + 0x1000     # the GUI task's draw, elsewhere
        mu.mem_write(self.stack_lo, b"\xee" * (self.fp - 0x40 - self.stack_lo))
        mu.mem_write(T.WIN_VAR, struct.pack("<II", WIN, CTX))
        assert self.fl.ops == [] and self.fl.writes == 0, "boot wrote flash"
        self.fl.blob_reads = 0
        self.draw, self.msg7 = struct.unpack_from("<II", img, SL_BASE - LOAD)
        self.calls, self.bad, self.seen, self.rmw, self.ret = [], [], set(), [], None
        self.low = self.fp - 0x40
        self._hooks()

    def _boot(self, fn, *args):
        A, mu = self.A, self.mu
        for r, v in zip(self.R, args[:4]):
            mu.reg_write(r, v)
        sp = mu.reg_read(A.UC_ARM_REG_SP) - 4 * len(args[4:])
        mu.mem_write(sp, struct.pack("<%dI" % len(args[4:]), *args[4:]))
        mu.reg_write(A.UC_ARM_REG_SP, sp)
        mu.reg_write(A.UC_ARM_REG_LR, STOP)
        mu.emu_start(fn, STOP, count=50_000_000)
        assert mu.reg_read(A.UC_ARM_REG_PC) == STOP, "0x%X did not return" % fn
        mu.reg_write(A.UC_ARM_REG_SP, sp + 4 * len(args[4:]))
        return mu.reg_read(self.R[0])

    def _hooks(self):
        from unicorn import UC_HOOK_CODE, UC_HOOK_BLOCK, UC_HOOK_MEM_WRITE
        A, mu = self.A, self.mu

        def stub(uc, addr, size, _):
            if self.fl.where is not None:                     # Canon's own code runs unstubbed
                return
            name, n = STUBS[addr]
            args = [uc.reg_read(r) for r in self.R][:n]
            if n > 4:
                args += struct.unpack("<%dI" % (n - 4), uc.mem_read(uc.reg_read(A.UC_ARM_REG_SP), 4 * (n - 4)))
            if name == "text":
                s = bytes(uc.mem_read(args[4], 64))
                args[4] = s[:s.index(0)] if 0 in s else s
            self.calls.append((name, tuple(args)))
            for r in self.R[1:] + [A.UC_ARM_REG_R12]:
                uc.reg_write(r, 0xDEAD0000 | r)
            uc.reg_write(A.UC_ARM_REG_CPSR, uc.reg_read(A.UC_ARM_REG_CPSR) ^ 0xF0000000)
            uc.reg_write(self.R[0], T.FONT_H if name == "font" else 0)
            uc.reg_write(A.UC_ARM_REG_PC, uc.reg_read(A.UC_ARM_REG_LR))
        for a in STUBS:
            mu.hook_add(UC_HOOK_CODE, stub, begin=a, end=a)

        def block(uc, addr, size, _):
            if self.fl.where is not None:
                if addr != self.ret:
                    return
                if self.fl.where == RMW:
                    self.rmw[-1]["rc"] = uc.reg_read(self.R[0])
                self.fl.where = self.ret = None
            if SL_BASE <= addr < self.end:
                self.seen.update(range(addr, addr + size, 4))
            elif addr in (FIND, INFO, RMW):
                lr = uc.reg_read(A.UC_ARM_REG_LR)
                if not SL_BASE <= lr < self.end:
                    self.bad.append("Canon 0x%X entered from 0x%X" % (addr, lr))
                    uc.emu_stop()
                    return
                self.fl.where, self.ret = addr, lr
                self.calls.append(("mtd", (addr,)))
                if addr == RMW:
                    self.rmw.append({"args": (uc.reg_read(self.R[0]), uc.reg_read(self.R[1])),
                                     "sp": uc.reg_read(A.UC_ARM_REG_SP), "rc": None})
            elif not (addr in STUBS or addr == STOP or RELAY <= addr <= RELAY_END):
                self.bad.append("exec 0x%X" % addr)
                uc.emu_stop()
        mu.hook_add(UC_HOOK_BLOCK, block)

        def write(uc, access, addr, size, value, _):
            if self.fl.where is not None:
                return
            if (self.stack_lo <= addr < self.tcb or self.draw_hi - 0x1000 <= addr < self.draw_hi
                    or SL_BASE <= addr < self.end):
                return
            self.bad.append("write 0x%X at pc 0x%X" % (addr, uc.reg_read(A.UC_ARM_REG_PC)))
            uc.emu_stop()
        mu.hook_add(UC_HOOK_MEM_WRITE, write)
        mu.ctl_flush_tb()           # blocks translated during the boot must see the new hooks

    def key(self, k):
        """One raw MPU key message through Canon's dispatcher, then sl_msg7 -> Canon's case 7.
        Returns False if power was cut inside it (Flash cut), else True."""
        from unicorn import UcError
        A, mu = self.A, self.mu
        tag = (hashlib.sha256(self.img).digest(), k)
        if tag not in Machine._mpu:
            Machine._mpu[tag] = mpu_post(self.img, *k)
        assert Machine._mpu[tag] == (7,) + k, "key %r reached the task as %r" % (k, Machine._mpu[tag])
        msg = struct.pack("<III", 7, *k)
        mu.mem_write(self.msgbuf, msg)
        mu.mem_write(self.fp - 0x10, struct.pack("<I", self.msgbuf))
        mu.reg_write(A.UC_ARM_REG_R11, self.fp)
        mu.reg_write(A.UC_ARM_REG_SP, self.fp - 0x40)
        mu.reg_write(A.UC_ARM_REG_LR, STOP)
        for n, r in enumerate(self.SAVED):
            mu.reg_write(r, 0xCA4A0000 + n)
        del self.calls[:]
        n_rmw = len(self.rmw)
        try:
            mu.emu_start(self.msg7, RELAY_END, count=60_000_000)
        except UcError as e:
            raise AssertionError("key %r faulted at 0x%X: %s" % (k, mu.reg_read(A.UC_ARM_REG_PC), e))
        if self.fl.cut_hit is not None:
            return False
        assert not self.bad, "confinement violated: %s" % self.bad[:4]
        assert mu.reg_read(A.UC_ARM_REG_PC) == RELAY_END, "key %r: case 7 did not reach the loop" % (k,)
        assert (mu.reg_read(A.UC_ARM_REG_R11), mu.reg_read(A.UC_ARM_REG_SP)) == (self.fp, self.fp - 0x40), \
            "key %r: task frame not kept" % (k,)
        assert [mu.reg_read(r) for r in self.SAVED] == [0xCA4A0000 + n for n in range(7)], \
            "key %r: r4-r10 not preserved" % (k,)
        assert bytes(mu.mem_read(self.msgbuf, 12)) == msg, "message overwritten"
        posts = [a[0] for name, a in self.calls if name == "post"]
        assert posts == ORACLE[k], "key %r: Canon's case 7 posted %r, standalone %r" % (k, posts, ORACLE[k])
        flow = [c for c in self.calls if c[0] not in ("post", "ts")]
        show = [("show", (WIN,)), ("flush", ())]
        wrote = len(self.rmw) > n_rmw
        assert len(self.rmw) - n_rmw <= 1, "key %r: more than one RMW" % (k,)
        if wrote:
            want = [("mtd", (FIND,)), ("mtd", (INFO,))] + show + [("mtd", (RMW,))] + show
            assert flow[-len(want):] == want and all(c[0] == "mtd" for c in flow[:-len(want)]), \
                "key %r: write sequence %r" % (k, flow)
        else:
            assert flow[-2:] == show and all(c[0] == "mtd" for c in flow[:-2]), "key %r: %r" % (k, flow)
        region = bytes(mu.mem_read(self.stack_lo, self.fp - 0x40 - self.stack_lo))
        self.low = min(self.low, self.stack_lo + len(region) - len(region.lstrip(b"\xee")))
        return True

    def lines(self):
        """One full draw through the patched callback; returns the three lines."""
        from unicorn import UcError
        A, mu = self.A, self.mu
        del self.calls[:]
        reads = self.fl.blob_reads
        sp = self.draw_hi - 0x104
        mu.mem_write(sp, struct.pack("<II", FULL[2], FULL[3]))
        for r, v in zip(self.R, (WIN, USER) + FULL[:2]):
            mu.reg_write(r, v)
        mu.reg_write(A.UC_ARM_REG_SP, sp)
        mu.reg_write(A.UC_ARM_REG_LR, STOP)
        saved = self.SAVED + [A.UC_ARM_REG_R11]
        for n, r in enumerate(saved):
            mu.reg_write(r, 0xCA4A0000 + n)
        try:
            mu.emu_start(self.draw, STOP, count=300_000)
        except UcError as e:
            raise AssertionError("draw faulted at 0x%X: %s" % (mu.reg_read(A.UC_ARM_REG_PC), e))
        assert not self.bad, "confinement violated: %s" % self.bad[:4]
        assert mu.reg_read(A.UC_ARM_REG_PC) == STOP and mu.reg_read(A.UC_ARM_REG_SP) == sp, "draw"
        assert [mu.reg_read(r) for r in saved] == [0xCA4A0000 + n for n in range(8)], "draw: r4-r11"
        assert self.fl.blob_reads == reads, "the draw read flash"
        text = [c for c in self.calls if c[0] == "text"]
        assert self.calls[:2] == [("box", (WIN,) + FULL + (USER,)), ("font", (0xC,))], self.calls[:2]
        assert [c[1][:4] for c in text] == [(WIN, CTX, 0x14, 0x14 + 0x32 * i) for i in range(3)]
        self.text = text
        return [c[1][4] for c in text]

    def sector(self):
        rest = self.fl.mem[16:SECTOR]
        return struct.unpack_from("<4I", self.fl.mem, 0), len(rest) - rest.count(0xFF)

    def check_insns(self):
        from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
        md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
        for a in sorted(self.seen):
            i = next(md.disasm(bytes(self.img[a - LOAD:a - LOAD + 4]), a))
            assert i.mnemonic not in T.FORBIDDEN, "forbidden %s at 0x%X" % (i.mnemonic, a)


# ---- independent host model of the enabler (docs/Q2_BOOTFLAG_ENABLER_30D.md section 3) ----

class Model:
    def __init__(self, words, used=0, board=BOARD_ID, mtd=True):
        self.w, self.used, self.board, self.mtd = list(words), used, board, mtd
        self.st, self.page, self.why, self.rc, self.writes = IDLE, 0, 0, 0, 0
        self.changed, self.result = False, None

    def event(self, b):
        if self.st == IDLE:
            w0, w1, w2, w3 = self.w
            self.why = (0 if w1 == ON else R_MARKER if w0 == ON else R_RAMEXEC if w2 != ON else
                        R_LAUNCH if w3 != ON or self.used else R_MTD if not self.mtd else 0)
            self.st = ALREADY if w1 == ON else REFUSED if self.why else READY
        elif b in "UD":
            self.st = READY if self.st == ARMED else self.st
            self.page = (self.page + (1 if b == "D" else -1)) % 3
        elif b == "S" and self.page == 2:
            if self.st == READY:
                self.st = ARMED
            elif self.st == ARMED and self.changed:
                self.st, self.why = REFUSED, R_CHANGED
            elif self.st == ARMED:
                self.writes += 1
                self.rc, words, self.used = self.result()
                ok = (self.rc == 0 and self.used == 0 and words[1] == ON and
                      (words[0], words[2], words[3]) == (self.w[0], self.w[2], self.w[3]))
                self.st, self.w = DONE_OK if ok else DONE_FAIL, list(words)

    def key(self, k):
        for e in ORACLE[k]:
            self.event(EV[e])

    def screen(self):
        w = self.w
        if self.st == IDLE:
            return [b"Q2 BOOTFLAG ENABLER 1", b"SET: READ SECTOR 0", b"NOTHING WRITTEN"]
        if self.page == 0:
            return [b"00 SECTOR 0 F8000000", b"W0 %08X W1 %08X" % (w[0], w[1]),
                    b"W2 %08X W3 %08X" % (w[2], w[3])]
        if self.page == 1:
            return [b"01 REST AND BOARD ID", b"REST USED %04X" % self.used, b"ID %08X" % self.board]
        return [b"02 ENABLE BOOTFLAG", STATE[self.st], b"WHY %02X RC %08X" % (self.why, self.rc)]


def run(img, keys, words=STOCK, rest=None, board=BOARD_ID, mtd=True, between=None, ctx=None, **flash):
    """Machine and Model side by side: after every key the shown lines and the write count
    must agree. `between` = {index: fn(machine, model)} runs before that key. Returns both."""
    m = Machine(img, words, rest, board, **flash)
    used = 0 if rest is None else len(rest) - rest.count(0xFF)
    mdl = Model(words, used, board, mtd)
    mdl.result = lambda: (m.rmw[-1]["rc"],) + m.sector()
    if not mtd:                                          # Canon's geometry: block 0 not 8 KB
        m.mu.mem_write(m.table + 4, struct.pack("<I", 0x4000))
    got = m.lines()
    assert got == mdl.screen() and m.fl.blob_reads == 0, "before any key: %r, %d flash reads" % (
        got, m.fl.blob_reads)
    for i, k in enumerate(keys):
        if between and i in between:
            between[i](m, mdl)
        if not m.key(k):
            return m, mdl
        mdl.key(k)
        got = m.lines()
        assert got == mdl.screen(), "after key %d %r: shown %r, model %r" % (i, k, got, mdl.screen())
        assert len(m.rmw) == mdl.writes, "after key %d %r: %d writes, model %d" % (i, k, len(m.rmw), mdl.writes)
    m.check_insns()
    if ctx is not None:
        ctx.setdefault("machines", []).append(m)
    return m, mdl


TO_ACTION = [SET, CW, CW]                       # first key reads; the QCD steps to page 2


def en3_decision(img, ctx):
    """Every precondition, against the host model; refusals and ALREADY write nothing."""
    rnd = bytearray(b"\xff" * dfc.REST)
    rnd[100] = 0x7F
    cases = [("already set", (0, ON, ON, ON), None, True, ALREADY, 0),
             ("erased sector", (ON, ON, ON, ON), None, True, ALREADY, 0),
             ("marker armed", (ON, 0, ON, ON), None, True, REFUSED, R_MARKER),
             ("RAM-exec", (0, 0, 0, ON), None, True, REFUSED, R_RAMEXEC),
             ("word 3", (0, 0, ON, 0x0000FFFF), None, True, REFUSED, R_LAUNCH),
             ("rest used", STOCK, bytes(rnd), True, REFUSED, R_LAUNCH),
             ("MTD geometry", STOCK, None, False, REFUSED, R_MTD)]
    for name, words, rest, mtd, st, why in cases:
        m, mdl = run(img, TO_ACTION + [SET, SET, SET], words, rest, mtd=mtd, ctx=ctx)
        assert (mdl.st, mdl.why) == (st, why), "%s: model %r" % (name, (mdl.st, mdl.why))
        assert m.rmw == [] and m.fl.ops == [] and m.fl.writes == 0, "%s: wrote" % name
    # Changed between the read and the write: refused, nothing written.
    for name, change in (("word 3 changed", lambda m: struct.pack_into("<I", m.fl.mem, 12, 0)),
                         ("rest changed", lambda m: m.fl.mem.__setitem__(0x1FFF, 0xFE)),
                         ("geometry changed", lambda m: m.mu.mem_write(m.table, struct.pack("<I", 4)))):
        def between(m, mdl, change=change):
            change(m)
            mdl.changed = True
        m, mdl = run(img, TO_ACTION + [SET, SET, SET], between={4: between}, ctx=ctx)
        assert (mdl.st, mdl.why) == (REFUSED, R_CHANGED) and m.rmw == [] and m.fl.writes == 0, name
    # Any clear (not -1) flag and any disarmed (not -1) marker are writable; both are kept.
    for words in ((0, 0x12345678, ON, ON), (0x00000001, 0xFFFF0000, ON, ON)):
        m, mdl = run(img, TO_ACTION + [SET, SET], words, ctx=ctx)
        assert mdl.st == DONE_OK and m.sector() == ((words[0], ON, ON, ON), 0), m.sector()
    return "%d precondition cases + 3 changed-before-write cases == host model; refusals 0 writes" % (
        len(cases))


def en4_write(img, ctx):
    """The positive write: exactly Canon's RMW of word 1, verified, flagged stock."""
    rest = bytes(b"\xff" * dfc.REST)
    m, mdl = run(img, TO_ACTION + [SET, SET], STOCK, rest, ctx=ctx)
    assert mdl.st == DONE_OK and len(m.rmw) == 1 and m.rmw[0]["args"] == (S0 + 4, ON) \
        and m.rmw[0]["rc"] == 0, m.rmw
    want = bytearray(dfc.flash_image(STOCK, rest, BOARD_ID))
    before = bytes(want)
    struct.pack_into("<I", want, 4, ON)
    ops = [("erase", 0)] + [("program", o, struct.unpack_from("<H", want, o)[0]) for o in range(0, SECTOR, 2)]
    assert m.fl.ops == ops, "ops: %r ... (%d)" % (m.fl.ops[:4], len(m.fl.ops))
    assert bytes(m.fl.mem) == bytes(want) and bytes(m.fl.mem[SECTOR:]) == before[SECTOR:], "flash"
    assert m.fl.ungated_writes == 0 and m.fl.stray == 0 and not m.fl.bypass and not m.fl.fail
    words = m.sector()[0]
    plain, marked = dfc.outcome(ctx["d"], words, dfc.PLAIN), dfc.outcome(ctx["d"], words, dfc.MARKED)
    assert (plain, marked) == ("FLAGGED_STOCK", "CARD_BOOT"), (plain, marked)
    ctx["snaps"], ctx["ops"], ctx["text"] = list(m.fl.snaps), list(m.fl.ops), m.text
    # A real power cut right after the erase stops inside the RMW with that replayed state.
    c, _ = run(img, TO_ACTION + [SET, SET], STOCK, rest, cut=1)
    assert c.fl.cut_hit is not None and c.fl.cut_hit[0] == 1 and \
        struct.unpack_from("<4I", c.fl.cut_hit[2], 0) == m.fl.snaps[1][0] == (ON, ON, ON, ON), "cut"
    return ("1 RMW (0xF8000004, -1) rc 0; erase + %d programs; {0,-1,-1,-1}, rest and sectors 1-7 "
            "unchanged; 0 ungated/stray writes; plain=%s marked=%s; cut after erase == replay"
            % (len(ops) - 1, plain, marked))


def en5_arming(img, ctx):
    """Arming: only SET, SET on the action page writes, once."""
    no = [[SET], [SET, SET, SET], [SET, CW, SET, SET], TO_ACTION + [SET],
          TO_ACTION + [SET, CW, CCW, SET], TO_ACTION + [SET, MAIN_CW, CCW, SET],
          TO_ACTION + [SET, OTHER, CCW, CW, SET], [OTHER, OTHER, SET, SET]]
    yes = [[SET, CCW, SET, SET], [CW, CW2, SET, SET], [CW3, SET, SET], [MAIN_CW, CCW, SET, SET],
           TO_ACTION + [SET, SET, SET, SET, CW, CW, CW, SET, SET, CCW, SET, SET]]
    for seq in no:
        m, mdl = run(img, seq, ctx=ctx)
        assert m.rmw == [] and m.fl.writes == 0, "wrote on %r" % (seq,)
    for seq in yes:
        m, mdl = run(img, seq, ctx=ctx)
        assert len(m.rmw) == 1 and mdl.st == DONE_OK, "%r: %d writes" % (seq, len(m.rmw))
    m = Machine(img)
    m.lines()
    m.lines()
    assert m.fl.blob_reads == 0, "flash read before the first key"
    m.key(OTHER)
    assert m.fl.blob_reads == 0, "flash read on a key without an event"
    m.key(SET)
    assert m.fl.blob_reads == 4 + (SECTOR - 16) // 4 + 1, "first key: %d reads" % m.fl.blob_reads
    return "%d no-write sequences, %d single-write sequences; 0 flash reads before the first event" % (
        len(no), len(yes))


def classify(d, words):
    """Bootloader model outcome of a sector-0 state and the exit the operator sheet gives."""
    plain, marked = dfc.outcome(d, words, dfc.PLAIN), dfc.outcome(d, words, dfc.MARKED)
    if plain == "FLAGGED_STOCK":
        ex = "done"
    elif plain == "STOCK":
        ex = "retry Q2"
    elif plain == "RAM_EXEC" and marked == "CARD_BOOT":
        ex = "repair"
    elif plain == "UPDATE" and marked == "CARD_BOOT" and words[:3] == (ON, ON, ON):
        ex = "disarm"
    elif plain == "UPDATE" and marked == "UPDATE":
        ex = "canon"
    else:
        raise AssertionError("unclassified state %r: plain %s marked %s" % (
            [hex(x) for x in words], plain, marked))
    return plain, marked, ex


def exit_ok(d, art, ex, words):
    """Run a card exit end to end: the recovery image must reach flagged stock."""
    payload = art["repair" if ex == "repair" else "disarm"]["bin"]
    residue = bytes((i * 29 + 3) & 0xFF for i in range(dfc.REST))
    r = rpc.run_recovery(d, payload, words, rest=residue, boot_via_stage1=True)
    assert r["stop"] == "HALT" and not r["lamp"] and r["modes"] == [1, 6], \
        "%s exit from %r: %s lamp %s modes %r" % (ex, [hex(x) for x in words], r["stop"], r["lamp"], r["modes"])
    assert dfc.outcome(d, r["words"], dfc.PLAIN) == "FLAGGED_STOCK", (ex, r["words"])


def en6_failures(img, ctx):
    """Failures Canon's driver reports, and ones it does not, end in WRITE FAILED."""
    out = []
    for name, kw in (("incomplete erase, word 1", {"leave_dirty": 4}),
                     ("incomplete erase, rest", {"leave_dirty": 0x10}),
                     ("DQ5 on word 0", {"dq5_fail": {0}}),
                     ("DQ5 on the rest", {"dq5_fail": {0x10}}),
                     ("silent miss, word 0", {"silent": {0: 0x0001}}),
                     ("silent miss, rest", {"leave_dirty": 0x10, "silent": {0x10: 0x0001}})):
        m, mdl = run(img, TO_ACTION + [SET, SET, SET, SET], ctx=ctx, **kw)
        assert mdl.st == DONE_FAIL and len(m.rmw) == 1, "%s: %s" % (name, STATE[mdl.st])
        words, used = m.sector()
        plain, marked, ex = classify(ctx["d"], words)
        if ex in ("repair", "disarm"):
            exit_ok(ctx["d"], ctx["art"], ex, words)
        out.append("%s: rc %X -> %s/%s, %s" % (name, m.rmw[0]["rc"], plain, marked, ex))
        ctx.setdefault("failures", []).append((name, m.rmw[0]["rc"], words, used, plain, marked, ex))
    return "6/6 WRITE FAILED (" + "; ".join(out) + ")"


def en7_tears(img, ctx):
    """Every power-loss point of the positive write, classified; each card exit run."""
    d, snaps, ops = ctx["d"], ctx["snaps"], ctx["ops"]
    assert len(snaps) == len(ops) and ops[0] == ("erase", 0)
    states = {snaps[0][0]}                                   # cut before the erase: unchanged
    w0, w1, w2, w3 = snaps[0][0]
    for x0 in (w0, 0x7FFF0000, ON):                          # inside the erase (pre-program
        for x1 in (w1, 0x0000FFFF, ON):                      # to 0, then erase): any mix of
            for x2 in (w2, 0, 0xFF00FF00):                   # old, partial and erased words
                for x3 in (w3, 0, 0x12345678):
                    states.add((x0, x1, x2, x3))
    for k in range(1, len(ops)):                             # inside or after each program
        words, _ = snaps[k]
        states.add(words)
        _, off, v = ops[k]
        if off < 16:
            mem = bytearray(struct.pack("<4I", *words))
            for pv in {0xFFFF, 0xFFFE, 0x7FFF, 0x0001, v}:
                struct.pack_into("<H", mem, off, pv | v)     # programming only clears bits
                states.add(struct.unpack("<4I", mem))
    classes, seen_exits = {}, {}
    for words in sorted(states):
        plain, marked, ex = classify(d, words)
        key = tuple(x == ON for x in words[:3])
        classes.setdefault(key, set()).add(ex)
        if ex in ("repair", "disarm") and (ex, key) not in seen_exits:
            exit_ok(d, ctx["art"], ex, words)
            seen_exits[(ex, key)] = words
    canon = {k for k, ex in classes.items() if "canon" in ex}
    assert canon == {(True, False, True)}, "classes without a card exit: %r" % canon
    assert all(len(v) == 1 for v in classes.values()), classes
    return ("%d torn states in %d decision classes; exits %s; card exits run end to end: %d; only "
            "{marker -1, flag != -1, RAM-exec -1} needs Canon's FIR" % (
                len(states), len(classes),
                sorted("%s%s%s:%s" % (tuple("1" if b else "0" for b in k) + (next(iter(v)),))
                       for k, v in classes.items()), len(seen_exits)))


def en8_confinement(img, ctx):
    """Stack, glyphs and the preview text over every machine run in EN3-EN6."""
    ms = ctx["machines"]
    peak = max(m.tcb - m.low for m in ms)
    extra = max((m.fp - 0x40) - r["sp"] for m in ms for r in m.rmw)
    budget = 0x1000 - 12
    assert peak <= budget - 0x200, "message-task stack: %d of %d B" % (peak, budget)
    font = T.Font(img)
    for m in ms:
        for _, (_, _, x, _, s, *_r) in m.text:
            assert len(s) <= T.COLS and all(ch in font.glyph for ch in s), "unrenderable %r" % s
            assert x + sum(font.bitmap(ch)[0] for ch in s) <= T.BOX_W, "overflows: %r" % s
    for st in STATE[1:]:
        assert len(st) <= T.COLS and all(ch in font.glyph for ch in st), st
        assert 0x14 + sum(font.bitmap(ch)[0] for ch in st) <= T.BOX_W, st
    ctx["stack"] = (peak, extra, budget)
    return ("%d machines confined; message-task stack peak %d of %d B (blob adds %d B over Canon's "
            "own case-2 RMW call); glyphs fit" % (len(ms), peak, budget, extra))


CHECKS = (("EN3 decision", en3_decision), ("EN4 write", en4_write), ("EN5 arming", en5_arming),
          ("EN6 failures", en6_failures), ("EN7 tears", en7_tears), ("EN8 confinement", en8_confinement))


def verify(img, dec, d, art, only=None):
    """Runs the checks (or only the named one) on a packaged image; returns ctx."""
    if not ORACLE:
        known = {SET: [0x812], CW: [0x80D], CCW: [0x80B], MAIN_CW: [0x80D], CW2: [0x80D] * 2,
                 CW3: [0x80D] * 3, OTHER: []}
        got = canon_relay(dec, list(KEYS))
        assert got == [known[k] for k in KEYS], "control: Canon's relay disagrees with the RE: %r" % got
        ORACLE.update(known)
    draw, msg7 = struct.unpack_from("<II", img, SL_BASE - LOAD)
    assert u32(img, CB_POOL - LOAD) == draw and u32(img, MSG7_JT - LOAD) == msg7, \
        "flasher words do not point at the blob's entries"
    ctx = {"d": d, "art": art}
    for name, fn in CHECKS:
        if only and name != only:
            continue
        ctx[name] = fn(img, ctx)
        if only is None:
            print("PASS %-16s %s" % (name, ctx[name]))
    return ctx


# ---- packaging and negative controls ----------------------------------------------------

def image(enc, dec, blob, mutate=None):
    img, ks = cfw_fir.load(enc, dec)
    tail = bytearray(place(img, blob))
    if mutate:
        mutate(img, tail)
    return cfw_fir.finish(img, ks, bytes(tail))


def build(src_text=None):
    """Build the blob from payload/text (optionally with a mutated bootflag.c) in a temp copy."""
    with tempfile.TemporaryDirectory(prefix="sl_bootflag_") as td:
        src = os.path.join(td, "text")
        shutil.copytree(os.path.join(ROOT, "payload", "text"), src,
                        ignore=shutil.ignore_patterns("*.o", "*.elf", "*.bin"))
        if src_text is not None:
            with open(os.path.join(src, "bootflag.c"), "w", encoding="utf-8", newline="\n") as f:
                f.write(src_text)
        env = dict(os.environ, OUT=os.path.join(td, "out"))
        r = subprocess.run(["bash", os.path.join(src, "build_bootflag.sh")], env=env,
                           capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError("build failed:\n%s%s" % (r.stdout, r.stderr))
        return open(os.path.join(td, "out", "bootflag.bin"), "rb").read()


def _sub(text, old, new):
    assert text.count(old) == 1, "mutation anchor not unique: %r" % (old,)
    return text.replace(old, new)


SRC_CONTROLS = (
    ("already-set check removed", "EN3 decision", "    if (w[1] == ON)\n        st = ALREADY;\n    else if",
     "    if (0)\n        st = ALREADY;\n    else if"),
    ("marker check removed", "EN3 decision", "else if (w[0] == ON)", "else if (0)"),
    ("RAM-exec check removed", "EN3 decision", "else if (w[2] != ON)", "else if (0)"),
    ("word 3 / rest check removed", "EN3 decision", "else if (w[3] != ON || used)", "else if (0)"),
    ("MTD geometry check removed", "EN3 decision", "    else if (!mtd_ok())\n        why = R_MTD;", ""),
    ("no re-read before the write", "EN3 decision", "    if (n || !mtd_ok()) {", "    if (0) {"),
    ("one SET writes", "EN5 arming", "        if (st == READY)\n            st = ARMED;\n        else if (st == ARMED)",
     "        if (st == READY || st == ARMED)"),
    ("dial does not disarm", "EN5 arming", "        if (st == ARMED)\n            st = READY;\n", ""),
    ("SET acts on every page", "EN5 arming", "btn == SL_BTN_SET && page == PAGES - 1", "btn == SL_BTN_SET"),
    ("reads flash before a key", "EN5 arming", '        sl_text_line(2, "NOTHING WRITTEN");',
     '        board = RD32(BOARD);\n        sl_text_line(2, "NOTHING WRITTEN");'),
    ("second write after DONE", "EN5 arming", "? DONE_OK : DONE_FAIL", "? READY : DONE_FAIL"),
    ("writes word 2", "EN4 write", "canon_rmw(S0 + 4, ON)", "canon_rmw(S0 + 8, ON)"),
    ("word 0 not verified", "EN6 failures", "v[0] == w[0] && ", ""),
    ("rest not verified", "EN6 failures", " && n == 0\n", "\n"),
    ("Canon's rc ignored", "EN6 failures", "rc == 0 && v[0]", "v[0]"),
)


def controls(enc, dec, d, art):
    """Each mutated build must be rejected by its target check."""
    base = open(os.path.join(ROOT, "payload", "text", "bootflag.c"), encoding="utf-8").read()
    mutants = [(name, target, build(_sub(base, old, new)), None) for name, target, old, new in SRC_CONTROLS]
    blob = build()
    mutants += [("case-7 hook not patched", "EN5 arming", blob,
                 lambda img, t: struct.pack_into("<I", img, MSG7_JT - LOAD, RELAY)),
                ("Canon's draw callback kept", "EN5 arming", blob,
                 lambda img, t: struct.pack_into("<I", img, CB_POOL - LOAD, 0x8019F0))]
    for name, target, b, m in mutants:
        _, img, _ = image(enc, dec, b, m)
        try:
            verify(img, dec, d, art, only=target)
        except AssertionError as e:
            print("  control %-30s rejected by %s: %s" % (name, target, str(e)[:70]))
            continue
        sys.exit("FAIL control %s: %s accepted a bad build" % (name, target))
    return len(mutants)


def main():
    args = [a for a in sys.argv[1:] if a != "--no-controls"]
    if len(args) not in (4, 5):
        sys.exit(__doc__)
    enc, dec, blob, d = (open(p, "rb").read() for p in args[:4])
    if hashlib.sha256(d).hexdigest() != blc.IMAGE_SHA256:
        sys.exit("FAIL: %s is not the 30D bootloader window" % args[3])
    anchors(dec)
    bad = bytearray(dec)
    struct.pack_into("<I", bad, 0x80117C - LOAD, 0xE1A00000)          # control: install removed
    try:
        anchors(bad)
        sys.exit("FAIL control: anchors accepted a flasher without the MTD install")
    except AssertionError:
        pass
    print("PASS %-16s entry flash key, MTD install before the FIR check, case-2 RMW calls, RMW "
          "lookup/store/erase/program; removed-install control rejected" % "EN2 anchors")
    img, ks = cfw_fir.load(enc, dec)
    assert SL_BASE - LOAD + len(blob) <= len(enc), "blob ends beyond Canon's own FIR extent"
    out, img, ks = cfw_fir.finish(img, ks, place(img, blob))
    n = cfw_fir.selfcheck(out, img, dec, ks, allowed=[(CB_POOL, CB_POOL + 4), (MSG7_JT, MSG7_JT + 4)])
    print("PASS %-16s %d flasher bytes changed (words 0x%X, 0x%X only); FIR check -> error dialog"
          % ("EN1 container", n, CB_POOL, MSG7_JT))
    with tempfile.TemporaryDirectory(prefix="sl_bootflag_rec_") as td:
        art = rpc.build_all_artifacts(td)
    ctx = verify(img, dec, d, art)
    if "--no-controls" not in sys.argv:
        nc = controls(enc, dec, d, art)
        print("controls: %d/%d mutated builds rejected" % (nc, nc))
    print("blob   %d B  sha256 %s" % (len(blob), hashlib.sha256(blob).hexdigest()))
    if len(args) == 5:
        open(args[4], "wb").write(out)
        T.preview(img, ctx["text"], args[4] + ".preview.png")
        print("wrote  %s  %d B  sha256 %s" % (args[4], len(out), hashlib.sha256(out).hexdigest()))
    for _, (_, _, x, y, s, *_r) in ctx["text"]:
        print("  (%3d,%3d) %s" % (x, y, s.decode()))
    print("RESULT: PASS (offline only; emulated flasher and NOR model; no camera evidence)")


if __name__ == "__main__":
    main()
