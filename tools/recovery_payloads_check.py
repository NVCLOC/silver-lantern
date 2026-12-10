#!/usr/bin/env python3
"""Offline verification of Silver Lantern's Q1/Q3 qualification and M4 recovery images (RP1-RP5).

Verifies five offline-only EOS 30D 1.0.6 mechanisms against this body's bootloader
(SHA-256 8b0ec62d...1080e) and 1.0.6 main firmware (SHA-256 0eb3bf7f...88e3) under
Unicorn with an unstubbed, controller-gated AMD/JEDEC NOR flash model:

  RP1 reproducible builds   passthrough, repair_ramexec, clear_bootflag and disarm_marker build with
                            byte-identical .bin AND .elf across directories, pass static
                            .su stack gates (<= 128 B), and pass FAT16 card verification
  RP2 Q1 D-FLAGS-0 card     tools/autoload_card.py build-dflags0 produces a marked FAT16
                            card with empty root / unallocated FAT; on Canon's real stage 1
                            + stage 2: flag set -> UART menu (modes [1, 6]), flag clear ->
                            stock boot (0 card reads), 0 flash/CF writes, 9/9 card controls
  RP3 Q3 passthrough        mode 6 -> passthrough.bin -> 0xFF810000 -> ROM usrInit matches
                            Canon's flag-set fallback identically (c1, TCM, CF GPIO, cold IO,
                            sp, r0, .data DMA, 0 cache coherence violations, 0 flash writes);
                            mutating any of the 4 checked ROM words refuses cleanly (lamp ON)
  RP4 M4 RAM-exec repair    mode 6 -> repair_ramexec.bin repairs all 4 RAM-exec tear patterns
                            ([0xF8000008] != -1) via resident FLAG_WRITE(0) (0x103A50) to
                            flagged stock {0, -1, -1, -1}, closes Canon's DF2 8-byte verify gap
                            and unchecked erase, boots Canon card-less after the card check
                            and keeps the marked-card path (also for the RAM-exec tears that
                            Canon's own launch rewrite leaves on a marker-armed body), reaches
                            stock {0, 0, -1, -1} with clear_bootflag (0 erases), refuses with
                            0 writes on non-RAM-exec / wrong stage-2 states, and adds no new
                            dead-end tear across all 11 flash ops
  RP5 M4 erase-free clear   mode 6 -> clear_bootflag.bin clears [0xF8000004] (-1 -> 0) via
                            resident unlock-bypass primitives (0x101BAC/1017CC/1017BC/1017F4/
                            101BD0) with 0 erases and 2 halfword programs, leaves words 0/2/3
                            and bytes 16..8191 untouched, boots stock WITH a marked card
                            (0 card reads), catches silent misses and DQ5 timeouts (with
                            0x00F0 reset), refuses with 0 writes on non-flagged / wrong
                            stage-2 states, and produces 0 RAM_EXEC / 0 SECTOR0_TORN across
                            all power-loss cuts and partial bit clears
  RP6 M4 marker disarm      mode 6 -> disarm_marker.bin programs the update marker [0xF8000000]
                            (-1 -> 0) with 0 erases and 2 halfword programs when sector 0 reads
                            marker -1, bootflag -1, RAM-exec -1 (the Q2 enabler's tear between
                            its erase and its first program), giving flagged stock; refuses with
                            0 writes on every other state; catches silent misses and DQ5; every
                            power-loss cut leaves the state unchanged or flagged stock

Nothing here touches a camera, card, flash, or NVRAM. All M4 images remain offline-verified
only and withheld from hardware deployment.

Usage (WSL):
    python3 -I tools/recovery_payloads_check.py BOOTLOADER_64K --main item1_MAIN_FIRMWARE.bin
"""
import argparse
import hashlib
import os
import struct
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

import autoload_card as card_tool  # noqa: E402
import bootloader_check as blc     # noqa: E402
import dflags_check as dfc         # noqa: E402
import loader_contract_check as lcc  # noqa: E402
from unicorn import UC_HOOK_CODE   # noqa: E402
from unicorn.arm_const import (UC_ARM_REG_CPSR, UC_ARM_REG_PC, UC_ARM_REG_R0,  # noqa: E402
                               UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_SP)

ON = blc.ON
GPIO_BASE = 0xC0220000
HALT_LOOP = 0xEAFFFFFE
FLASH_EN_MASK = 0x01000000
FLASH_KEY = 0xD9C50000
DTCM_SP_INIT = 0x40000F00
DTCM_GUARD_BYTES = 0x400


# ---------------------------------------------------------------------------------------
# Build helpers
def build_one(script_rel, bin_name, elf_name, out_dir, src_override=None, su_name=None):
    env = dict(os.environ)
    env["OUT"] = out_dir
    if src_override is not None:
        env["RECOVERY_TEST_SOURCE"] = src_override
    else:
        env.pop("RECOVERY_TEST_SOURCE", None)
    r = subprocess.run(["bash", os.path.join(ROOT, script_rel)], cwd=ROOT, env=env,
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError("build %s failed:\n%s%s" % (script_rel, r.stdout, r.stderr))
    b = open(os.path.join(out_dir, bin_name), "rb").read()
    e = open(os.path.join(out_dir, elf_name), "rb").read()
    su = {}
    if su_name is not None:
        su_path = os.path.join(out_dir, su_name)
        if not os.path.exists(su_path) or os.path.getsize(su_path) == 0:
            raise RuntimeError("missing stack-usage report %s" % su_name)
        for line in open(su_path, encoding="utf-8"):
            parts = line.strip().split("\t")
            if len(parts) == 3:
                fn = parts[0].rsplit(":", 1)[-1].split(".")[0]
                su[fn] = (int(parts[1]), parts[2])
        if not su:
            raise RuntimeError("no parseable entries in stack-usage report %s" % su_name)
    return {
        "bin": b,
        "elf": e,
        "bin_sha": hashlib.sha256(b).hexdigest(),
        "elf_sha": hashlib.sha256(e).hexdigest(),
        "su": su,
    }


def build_all_artifacts(tmp_root, overrides=None):
    overrides = overrides or {}
    specs = {
        "passthrough": ("payload/recovery/passthrough/build.sh",
                        "passthrough.bin", "passthrough.elf", None),
        "repair": ("payload/recovery/repair_ramexec/build.sh",
                   "repair_ramexec.bin", "repair_ramexec.elf", "repair_ramexec.su"),
        "clear": ("payload/recovery/clear_bootflag/build.sh",
                  "clear_bootflag.bin", "clear_bootflag.elf", "clear_bootflag.su"),
        "disarm": ("payload/recovery/disarm_marker/build.sh",
                   "disarm_marker.bin", "disarm_marker.elf", "disarm_marker.su"),
    }
    out = {}
    for k, (sc, bn, en, sn) in specs.items():
        d = os.path.join(tmp_root, k)
        out[k] = build_one(sc, bn, en, d, overrides.get(k), sn)
    return out


# ---------------------------------------------------------------------------------------
# Controller-gated NOR flash model (extends dflags_check.Flash)
class GatedFlash(dfc.Flash):
    """Extends dflags_check.Flash with DIGIC II write-enable gating ([0xC0000000] bit 24 +
    [0xC0000010] == 0xD9C50000), optional DQ5 hardware timeout injection, 0x00F0 read-array
    reset clearing fail state, and optional incomplete-erase residue."""

    def __init__(self, image, cut=None, silent=None, dq5_fail=None, leave_dirty=None):
        super().__init__(image, cut=cut, silent=silent)
        self.dq5_fail = set(dq5_fail or ())
        self.leave_dirty = leave_dirty
        self.ungated_writes = 0
        self.reset_cycles = 0

    @staticmethod
    def _gate_open(uc):
        r0 = struct.unpack("<I", uc.mem_read(0xC0000000, 4))[0]
        r10 = struct.unpack("<I", uc.mem_read(0xC0000010, 4))[0]
        return bool(r0 & FLASH_EN_MASK) and r10 == FLASH_KEY

    def write(self, uc, off, size, value, user_data):
        if not self._gate_open(uc):
            self.ungated_writes += 1
            self.writes += 1
            return
        v16 = value & 0xFFFF
        was_prog = self.prog
        was_bypass = self.bypass
        # AMD/JEDEC read-array reset (0xF0) outside bypass/program clears DQ5 error state.
        if not was_prog and not was_bypass and v16 == 0x00F0:
            self.writes += 1
            self.seq = []
            self.fail.clear()
            self.reset_cycles += 1
            return
        if was_prog and off in self.dq5_fail:
            self.writes += 1
            self.prog = False
            if self._op(uc, ("program", off, v16)):
                self.fail[off] = v16
            return
        before_ops = len(self.ops)
        super().write(uc, off, size, value, user_data)
        if self.leave_dirty is not None and len(self.ops) > before_ops and self.ops[-1][0] == "erase":
            self.mem[self.leave_dirty] = 0xFE   # bit 7 (DQ7) still 1, bit 0 stuck 0


# ---------------------------------------------------------------------------------------
# End-to-end bootloader -> AUTOEXEC.BIN runner with DTCM stack watermarking
def run_recovery(d, payload, words, rest=None, boot_via_stage1=True, cut=None,
                 silent=None, dq5_fail=None, leave_dirty=None, patch_s2=None,
                 clear_flash_gate=False):
    fl = GatedFlash(dfc.flash_image(words, rest), cut=cut, silent=silent,
                    dq5_fail=dq5_fail, leave_dirty=leave_dirty)
    u = dfc.machine(d, fl, stage2=not boot_via_stage1)
    u.mem_write(blc.MAIN_FW, b"\xff" * 0x1000)

    if boot_via_stage1:
        for o in range(0, blc.S2_ROM, 4):
            if (blc.u32(d, o) & 0x0FFF0F10) == 0x0E090F10:
                u.mem_write(blc.BASE + o, struct.pack("<I", dfc.NOP))
    else:
        u.mem_write(blc.RAM_EXEC, bytes(payload))
        if patch_s2:
            for addr, word in patch_s2.items():
                u.mem_write(addr, struct.pack("<I", word))

    # Start with CF powered (as mode 6 leaves it) and CF lamp lit so clearing bit 1 is proven.
    u.mem_write(GPIO_BASE + 0x84, struct.pack("<I", 0x46))
    u.mem_write(GPIO_BASE + 0x88, struct.pack("<I", 0x48))
    u.mem_write(GPIO_BASE + 0xA0, struct.pack("<I", 0x02))

    card_img = card_tool.build_image(payload, size_mb=64)
    card = lambda lba: card_img[lba * 512:(lba + 1) * 512]  # noqa: E731
    log, modes = [], []
    wm = {"sp0": None, "low": None}
    stubs = dict(dfc.text(log))
    stubs.update({blc.S1_IO_INIT: None, blc.S1_PUTS: None, blc.FAT_INIT: 0, blc.CF_POWER: 0,
                  blc.CF_INIT: 0, blc.CF_WRITE: 0, blc.CF_CLOSE: 0, blc.SCREEN: 0})

    def cf_read(uc):
        lba, n, buf = (uc.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
        uc.mem_write(buf, b"".join(card(lba + i) for i in range(n)))
        return 0

    def file_read(full):
        def fn(uc):
            name = blc.cstr(uc, uc.reg_read(UC_ARM_REG_R0))
            if name != "AUTOEXEC.BIN":
                return 1
            dst = uc.reg_read(UC_ARM_REG_R1)
            chunk = payload if full else payload[:0x200]
            uc.mem_write(dst, chunk)
            # DIGIC II SDRAM uncached alias [0x10000000, 0x11000000) maps to [0, 0x1000000) (BL12).
            if 0x10000000 <= dst < 0x11000000:
                uc.mem_write(dst - 0x10000000, chunk)
            blc.put32(uc, uc.reg_read(UC_ARM_REG_R2), len(payload))
            return 0
        return fn

    stubs.update({blc.CF_READ: cf_read, blc.READ_FULL: file_read(True),
                  blc.READ_HDR: file_read(False)})

    def on_enter_payload(uc):
        if patch_s2 and boot_via_stage1:
            for addr, word in patch_s2.items():
                uc.mem_write(addr, struct.pack("<I", word))
        if clear_flash_gate:
            r0 = struct.unpack("<I", uc.mem_read(0xC0000000, 4))[0]
            uc.mem_write(0xC0000000, struct.pack("<I", r0 & ~FLASH_EN_MASK))
            uc.mem_write(0xC0000010, struct.pack("<I", 0))
        sp = uc.reg_read(UC_ARM_REG_SP)
        lo = max(0x40000000, sp - DTCM_GUARD_BYTES)
        uc.mem_write(lo, b"\xee" * (sp - lo))
        wm["sp0"] = sp
        wm["low"] = lo

    stops = {blc.MAIN_FW: "MAIN", blc.S1_MENU: "MENU1", blc.S2_MENU: "MENU", 0xFFFF15C8: "FACTORY"}
    observe = {blc.S2_RAM: lambda uc: modes.append(uc.reg_read(UC_ARM_REG_R0)),
               blc.RAM_EXEC: on_enter_payload}

    halt_hit = {"stop": None}

    def on_payload_code(uc, addr, size, _):
        w = struct.unpack("<I", uc.mem_read(addr, 4))[0]
        if w == HALT_LOOP:
            halt_hit["stop"] = "HALT"
            uc.emu_stop()

    u.hook_add(UC_HOOK_CODE, on_payload_code, begin=blc.RAM_EXEC, end=blc.RAM_EXEC + len(payload) - 4)

    u.reg_write(UC_ARM_REG_CPSR, 0xD3)
    if not boot_via_stage1:
        u.reg_write(UC_ARM_REG_SP, DTCM_SP_INIT)
        on_enter_payload(u)
        start = blc.RAM_EXEC
    else:
        start = blc.BASE

    stop = dfc.emulate(u, start, stubs, stops, observe, count=40_000_000)
    if fl.cut_hit is not None:
        stop = "CUT"
    elif halt_hit["stop"] is not None:
        stop = halt_hit["stop"]

    stack_peak = None
    if wm["sp0"] is not None:
        region = bytes(u.mem_read(wm["low"], wm["sp0"] - wm["low"]))
        first_touched = next((i for i, b in enumerate(region) if b != 0xEE), len(region))
        stack_peak = len(region) - first_touched

    g84 = struct.unpack("<I", u.mem_read(GPIO_BASE + 0x84, 4))[0]
    g88 = struct.unpack("<I", u.mem_read(GPIO_BASE + 0x88, 4))[0]
    ga0 = struct.unpack("<I", u.mem_read(GPIO_BASE + 0xA0, 4))[0]
    fdis = struct.unpack("<I", u.mem_read(0xC0000010, 4))[0] == 0
    return {
        "stop": stop,
        "modes": modes,
        "lamp": bool(ga0 & 2),
        "cf_off": (g84 == 0 and g88 == 0x40),
        "flash_disabled": fdis,
        "bypass_left_open": fl.bypass,
        "fail_left_active": bool(fl.fail),
        "reset_cycles": fl.reset_cycles,
        "ungated_writes": fl.ungated_writes,
        "writes": fl.writes,
        "ops": list(fl.ops),
        "cut": fl.cut_hit,
        "mem": bytes(fl.mem),
        "words": struct.unpack_from("<4I", fl.mem, 0),
        "rest": bytes(fl.mem[16:dfc.SECTOR]),
        "stack_peak": stack_peak,
        "cpsr": u.reg_read(UC_ARM_REG_CPSR),
    }


# ---------------------------------------------------------------------------------------
# RP1: reproducible builds, static stack gates, FAT16 card verification
def rp1_builds(d, m, art, ctx):
    bad, lines = [], []
    with tempfile.TemporaryDirectory(prefix="sl_rp1_") as td:
        a = build_all_artifacts(os.path.join(td, "a"))
        b = build_all_artifacts(os.path.join(td, "b"))
    for k in ("passthrough", "repair", "clear", "disarm"):
        if a[k]["bin_sha"] != b[k]["bin_sha"] or a[k]["elf_sha"] != b[k]["elf_sha"]:
            bad.append((k, "non-reproducible", a[k]["bin_sha"][:12], b[k]["bin_sha"][:12],
                        a[k]["elf_sha"][:12], b[k]["elf_sha"][:12]))
        if a[k]["bin_sha"] != art[k]["bin_sha"] or a[k]["elf_sha"] != art[k]["elf_sha"]:
            bad.append((k, "mismatch vs base build"))
        img = card_tool.build_image(a[k]["bin"], size_mb=64)
        cbad = [c for c in card_tool.verify_image(img, a[k]["bin"]) if not c[1]]
        if cbad:
            bad.append((k, "card verify", cbad[0]))
        max_su = max((sz for sz, _ in a[k]["su"].values()), default=0)
        if any(kind != "static" or sz > 128 for sz, kind in a[k]["su"].values()):
            bad.append((k, "stack usage", a[k]["su"]))
        lines.append("%s bin=%dB(%s) elf=%s su_max=%dB" % (
            k, len(a[k]["bin"]), a[k]["bin_sha"][:12], a[k]["elf_sha"][:12], max_su))
    return not bad, ("; ".join(lines) if not bad else "%r" % (bad[0],))


# ---------------------------------------------------------------------------------------
# RP2: Q1 D-FLAGS-0 zero-write card mode
def rp2_dflags0(d, m, art, ctx):
    bad = []
    img = card_tool.build_dflags0_image(size_mb=64)
    cbad = [c for c in card_tool.verify_dflags0_image(img) if not c[1]]
    if cbad:
        bad.append(("verify_dflags0", cbad[0]))
    if not ctx.get("skip_card_selftest"):
        # Quiet self-test of all 9 card mutations.
        vbr = card_tool.PART_START * card_tool.SECTOR
        fat_sectors = struct.unpack_from("<H", img, vbr + 0x16)[0]
        fat_off = (card_tool.PART_START + card_tool.RESERVED) * card_tool.SECTOR
        fat2_off = fat_off + fat_sectors * card_tool.SECTOR
        root_off = (card_tool.PART_START + card_tool.RESERVED + card_tool.FATS * fat_sectors) * card_tool.SECTOR
        fir_ent = bytearray(card_tool._dirent(2, 64))
        fir_ent[0:11] = b"30D00106FIR"
        muts = [
            ("marker1", vbr + card_tool.MARKER1_OFF, b"XOS_DEVELOP"),
            ("marker2", vbr + card_tool.MARKER2_OFF, b"X00TDISK"),
            ("fat32", 450, b"\x0B"),
            ("mbr-sig", 510, b"\x00\x00"),
            ("fstype", vbr + 0x36, b"FAT32   "),
            ("autoexec", root_off, card_tool._dirent(2, 64)),
            ("fir", root_off, bytes(fir_ent)),
            ("fat-alloc", fat_off + 4, b"\xFF\xFF"),
            ("fat2-diff", fat2_off + 4, b"\xFF\xFF"),
        ]
        for name, off, patch in muts:
            b = bytearray(img)
            b[off:off + len(patch)] = patch
            if not [c for c in card_tool.verify_dflags0_image(bytes(b)) if not c[1]]:
                bad.append(("dflags0-ctl-missed", name))

    dflags0 = lambda lba: img[lba * 512:(lba + 1) * 512]  # noqa: E731
    plain_img = bytearray(img)
    p0 = card_tool.PART_START * card_tool.SECTOR
    plain_img[p0 + 0x2B:p0 + 0x48] = bytes(0x1D)
    plain = lambda lba: bytes(plain_img[lba * 512:(lba + 1) * 512])  # noqa: E731

    r_set = dfc.power_on(d, (0, ON, ON, ON), dflags0, {})
    r_clr = dfc.power_on(d, (0, 0, ON, ON), dflags0, {})
    r_unm = dfc.power_on(d, (0, ON, ON, ON), plain, {})

    if r_set["stop"] != "MENU" or r_set["modes"] != [1, 6] or r_set["flash_writes"] or r_set["cf_writes"] or r_set["screens"]:
        bad.append(("flag-set", r_set["stop"], r_set["modes"], r_set["flash_writes"]))
    if r_clr["stop"] != "MAIN" or r_clr["modes"] != [] or r_clr["card_reads"] or r_clr["flash_writes"] or r_clr["cf_writes"]:
        bad.append(("flag-clear", r_clr["stop"], r_clr["modes"], r_clr["card_reads"]))
    if r_unm["stop"] != "MAIN" or r_unm["modes"] != [1] or r_unm["flash_writes"] or r_unm["cf_writes"]:
        bad.append(("unmarked", r_unm["stop"], r_unm["modes"]))

    return not bad, ("24 card checks + 9/9 card controls; flag set -> MENU [1,6]; flag clear -> "
                     "MAIN [] (0 card reads); unmarked -> MAIN [1]; 0 flash/CF writes"
                     if not bad else "%r" % (bad[0],))


# ---------------------------------------------------------------------------------------
# RP3: Q3 route-B passthrough AUTOEXEC.BIN
def rp3_passthrough(d, m, art, ctx):
    bad = []
    pt = art["passthrough"]["bin"]

    # 1. End-to-end Canon stage 1 -> stage 2 mode 1 -> mode 6 enters 0x00800000 with 0 flash writes.
    card_img = card_tool.build_image(pt, size_mb=64)
    marked = lambda lba: card_img[lba * 512:(lba + 1) * 512]  # noqa: E731
    po = dfc.power_on(d, (0, ON, ON, ON), marked, {"AUTOEXEC.BIN": pt})
    if po["stop"] != "JUMP" or po["modes"] != [1, 6] or po["flash_writes"] or po["cf_writes"]:
        bad.append(("stage1-jump", po["stop"], po["modes"], po["flash_writes"]))

    # 2. Side-by-side cold start to ROM usrInit vs Canon's flag-set stock fallback.
    ref_coh = lcc.Coherence()
    ref = lcc.Machine(m, lcc.HANDOFF_C1, coh=ref_coh)
    ref.stops[lcc.USRINIT] = "USRINIT"
    ref_stop = ref.run(lcc.COLD, {UC_ARM_REG_CPSR: 0xD3, UC_ARM_REG_SP: DTCM_SP_INIT})
    ref_data = hashlib.sha256(bytes(ref.u.mem_read(lcc.DATA_DST, lcc.DATA_LEN))).hexdigest()

    pt_coh = lcc.Coherence()
    pm = lcc.Machine(m, lcc.HANDOFF_C1, payload=pt, coh=pt_coh)
    pm.u.mem_write(GPIO_BASE + 0x84, struct.pack("<I", 0x46))
    pm.u.mem_write(GPIO_BASE + 0x88, struct.pack("<I", 0x48))
    pm.stops[lcc.USRINIT] = "USRINIT"
    pt_stop = pm.run(blc.RAM_EXEC, {UC_ARM_REG_CPSR: 0xD3, UC_ARM_REG_SP: DTCM_SP_INIT})
    pt_data = hashlib.sha256(bytes(pm.u.mem_read(lcc.DATA_DST, lcc.DATA_LEN))).hexdigest()

    want_io = [(GPIO_BASE + 0x84, 0), (GPIO_BASE + 0x88, 0x40)] + list(lcc.COLD_IO)
    if ref_stop != "USRINIT" or pt_stop != "USRINIT":
        bad.append(("stop", ref_stop, pt_stop))
    if pm.c1 != ref.c1 or pm.cp[(9, 1, 0)] != ref.cp[(9, 1, 0)] or pm.cp[(9, 1, 1)] != ref.cp[(9, 1, 1)]:
        bad.append(("cp15", hex(pm.c1), hex(ref.c1)))
    if pm.ops:
        bad.append(("unexpected-cp15-ops", pm.ops))
    if (pm.u.reg_read(UC_ARM_REG_CPSR) & 0xFF) != (ref.u.reg_read(UC_ARM_REG_CPSR) & 0xFF) or \
            pm.u.reg_read(UC_ARM_REG_SP) != ref.u.reg_read(UC_ARM_REG_SP) or \
            pm.u.reg_read(UC_ARM_REG_R0) != ref.u.reg_read(UC_ARM_REG_R0):
        bad.append(("regs", hex(pm.u.reg_read(UC_ARM_REG_CPSR)),
                    hex(pm.u.reg_read(UC_ARM_REG_SP)), hex(pm.u.reg_read(UC_ARM_REG_R0))))
    if pm.dma != ref.dma or pt_data != ref_data:
        bad.append(("dma", pm.dma, ref.dma))
    if pm.io != want_io:
        bad.append(("io", [(hex(a), hex(v)) for a, v in pm.io]))
    if pt_coh.violations or pt_coh.dirty != ref_coh.dirty:
        bad.append(("coherence", pt_coh.violations, sorted(pt_coh.dirty), sorted(ref_coh.dirty)))

    # 3. ROM identity refusal on each of the 4 checked 30D 1.0.6 words.
    for addr in (0xFF810000, 0xFF810004, 0xFF810C0C, 0xFF810C60):
        mut_m = bytearray(m)
        off = addr - lcc.MAIN
        struct.pack_into("<I", mut_m, off, struct.unpack_from("<I", mut_m, off)[0] ^ 1)
        rm = lcc.Machine(mut_m, lcc.HANDOFF_C1, payload=pt)
        rm.u.mem_write(GPIO_BASE + 0xA0, struct.pack("<I", 0))
        rm.stops[lcc.COLD] = "COLD"
        halt = {"hit": False}

        def on_halt(uc, a, sz, _):
            if struct.unpack("<I", uc.mem_read(a, 4))[0] == HALT_LOOP:
                halt["hit"] = True
                rm.stop = "REFUSED"
                uc.emu_stop()

        rm.u.hook_add(UC_HOOK_CODE, on_halt, begin=blc.RAM_EXEC, end=blc.RAM_EXEC + len(pt) - 4)
        st = rm.run(blc.RAM_EXEC, {UC_ARM_REG_CPSR: 0xD3, UC_ARM_REG_SP: DTCM_SP_INIT})
        lamp = bool(struct.unpack("<I", rm.u.mem_read(GPIO_BASE + 0xA0, 4))[0] & 2)
        cpsr = rm.u.reg_read(UC_ARM_REG_CPSR)
        if st != "REFUSED" or not halt["hit"] or not lamp or (cpsr & 0xC0) != 0xC0:
            bad.append(("refusal", hex(addr), st, lamp, hex(cpsr)))

    return not bad, ("mode 6 -> 0x00800000 -> ROM 0xFF810000 -> usrInit matches stock fallback "
                     "(c1=0x%X, sp=0x1900, r0=0xC0000000, CF GPIO off, 0 CP15 ops, 0 coherence "
                     "violations, 0 flash writes); 4/4 ROM mismatch refusals (lamp ON, IRQ/FIQ "
                     "masked)" % pm.c1 if not bad else "%r" % (bad[0],))


# ---------------------------------------------------------------------------------------
# RP4: M4 RAM-exec tear repair AUTOEXEC.BIN
def rp4_repair_ramexec(d, m, art, ctx):
    bad = []
    rep = art["repair"]["bin"]
    pattern = bytes((i * 53 + 19) & 0xFF for i in range(dfc.REST))
    # Flagged stock: marker clear, bootflag kept -1, RAM-exec clear. The pre-tear words are
    # indeterminate after an erase-phase tear, so the repair must not close the marked-card path
    # (a torn main firmware behind an armed marker would otherwise have no exit at all).
    want_words = (0, ON, ON, ON)
    peaks = []

    def escape_hatch(label, pre, words):
        # Card-less power-on reaches Canon after the card check; a marked card still boots.
        plain, marked = dfc.outcome(d, words, dfc.PLAIN), dfc.outcome(d, words, dfc.MARKED)
        if plain != "FLAGGED_STOCK" or marked != "CARD_BOOT":
            bad.append((label, pre, [hex(x) for x in words], plain, marked))

    # 1. All 4 RAM-exec tear word patterns repaired end-to-end via stage 1 -> stage 2 -> mode 6.
    for w0 in (0, ON):
        for w1 in (0, ON):
            pre = (w0, w1, 0, 0x5A5A5A5A)
            r = run_recovery(d, rep, pre, rest=pattern, boot_via_stage1=True)
            peaks.append(r["stack_peak"])
            if (r["stop"] != "HALT" or r["modes"] != [1, 6] or r["lamp"] or not r["cf_off"] or
                    not r["flash_disabled"] or r["bypass_left_open"] or r["ungated_writes"] or
                    not dfc.ops_match(r["ops"], want_words) or r["words"] != want_words or
                    any(b != 0xFF for b in r["rest"])):
                bad.append(("repair", pre, r["stop"], r["lamp"], r["cf_off"], r["flash_disabled"],
                            r["ungated_writes"], len(r["ops"]), [hex(x) for x in r["words"]]))
            escape_hatch("post-boot", pre, r["words"])
            # Second, erase-free step to pristine stock: clear_bootflag on the repaired sector.
            c = run_recovery(d, art["clear"]["bin"], r["words"], rest=r["rest"], boot_via_stage1=True)
            if (c["stop"] != "HALT" or c["lamp"] or c["words"] != (0, 0, ON, ON) or
                    any(op[0] == "erase" for op in c["ops"]) or
                    dfc.outcome(d, c["words"], dfc.PLAIN) != "STOCK"):
                bad.append(("repair-then-clear", pre, c["stop"], c["lamp"], [hex(x) for x in c["words"]]))

    # 1b. RAM-exec tears produced by Canon's own update-mode launch rewrite (real FLAG_WRITE) on a
    #     marker-armed body (official update interrupted: main firmware torn, RESEARCH.md §4d).
    #     After the repair a marked card must still boot, so the torn image is not the only exit.
    armed_tears = set()
    for pre in ((ON, 0, ON, ON), (ON, ON, ON, ON)):
        for _, w in dfc.torn_states(d, pre)[1]:
            if w[2] != ON:
                armed_tears.add(w)
    if not armed_tears:
        bad.append(("no marker-armed RAM-exec tear generated",))
    for w in sorted(armed_tears):
        r = run_recovery(d, rep, w, rest=pattern, boot_via_stage1=True)
        if r["stop"] != "HALT" or r["lamp"] or r["words"] != want_words:
            bad.append(("armed-tear-repair", [hex(x) for x in w], r["stop"], r["lamp"]))
        escape_hatch("armed-tear-hatch", w, r["words"])

    # 2. Refusal with 0 flash writes on non-RAM-exec states and wrong stage-2 fingerprint.
    refusals = [
        ("healthy-stock", (0, 0, ON, ON), False, None),
        ("flagged-stock", (0, ON, ON, ON), True, None),
        ("marker-armed", (ON, 0, ON, ON), False, None),
        ("marker-and-flag", (ON, ON, ON, ON), True, None),
        ("wrong-stage2", (0, 0, 0, ON), False, {0x103A50: dfc.NOP}),
    ]
    for label, words, via_s1, patch_s2 in refusals:
        r = run_recovery(d, rep, words, rest=pattern, boot_via_stage1=via_s1, patch_s2=patch_s2)
        if r["stop"] != "HALT" or not r["lamp"] or r["writes"] != 0 or r["words"] != words:
            bad.append(("refusal", label, r["stop"], r["lamp"], r["writes"]))

    # 3. Failure detection: DF2 silent stuck-0 on word 2 (no DQ5; Canon's 8-byte FLAG_WRITE
    #    verify misses bytes 8..15 and returns 0!), word 0 silent miss, and incomplete erase
    #    residue in bytes 16..8191.
    for label, kwargs in (
        ("df2-stuck-w2", {"leave_dirty": 8, "silent": {8: 0xFFFF}}),
        ("silent-w0", {"silent": {0: 0x0001}}),
        ("incomplete-erase", {"leave_dirty": 0x10}),
    ):
        r = run_recovery(d, rep, (0, 0, 0, ON), rest=pattern, boot_via_stage1=True, **kwargs)
        if r["stop"] != "HALT" or not r["lamp"] or not r["flash_disabled"]:
            bad.append(("detect", label, r["stop"], r["lamp"], r["flash_disabled"]))

    # 4. Power-loss tear enumeration across all 11 flash ops: no new dead-end class.
    seen_plain, seen_marked = set(), set()
    for cut in range(len(dfc.EXPECTED_OPS)):
        r = run_recovery(d, rep, (0, 0, 0, ON), rest=pattern, boot_via_stage1=True, cut=cut)
        if r["stop"] != "CUT" or r["cut"] is None:
            bad.append(("cut-miss", cut, r["stop"]))
            continue
        _, op, mem = r["cut"]
        if op[0] == "erase":
            ws = [tuple(ON if (k >> j) & 1 else 0 for j in range(3)) + (ON,) for k in range(8)]
        elif op[0] == "program":
            off, val = op[1], op[2]
            ws = []
            for pv in {0xFFFF, val}:
                mm = bytearray(mem)
                struct.pack_into("<H", mm, off, pv)
                ws.append(struct.unpack_from("<4I", mm, 0))
        else:
            ws = [struct.unpack_from("<4I", mem, 0)]
        for w in ws:
            op_p = dfc.outcome(d, w, dfc.PLAIN)
            op_m = dfc.outcome(d, w, dfc.MARKED)
            seen_plain.add(op_p)
            seen_marked.add(op_m)
            if op_p not in ("STOCK", "FLAGGED_STOCK", "UPDATE", "RAM_EXEC"):
                bad.append(("tear-plain", cut, w, op_p))
            if (w[1] == ON or w[2] != ON) and op_m != "CARD_BOOT":
                bad.append(("tear-marked", cut, w, op_m))

    max_sp = max(peaks) if peaks else -1
    if max_sp <= 0 or max_sp > 256:
        bad.append(("stack-peak", max_sp))

    return not bad, ("4/4 RAM-exec patterns -> FLAGGED_STOCK {0,-1,-1,-1} (11 ops, 8 KB erased; "
                     "plain card -> MAIN after card check, marked card -> CARD_BOOT); then "
                     "clear_bootflag -> STOCK {0,0,-1,-1} with 0 erases; %d marker-armed launch "
                     "tears (Canon FLAG_WRITE) keep the card path; 5/5 refusals (0 flash writes); "
                     "3/3 DF2/erase failure detections (lamp ON); 11-op tear classes=%s; DTCM "
                     "stack peak=%d B" % (len(armed_tears), sorted(seen_plain), max_sp)
                     if not bad else "%r" % (bad[0],))


# ---------------------------------------------------------------------------------------
# RP5: M4 erase-free bootflag clear AUTOEXEC.BIN
def rp5_clear_bootflag(d, m, art, ctx):
    bad = []
    clr = art["clear"]["bin"]
    pattern = bytes((i * 71 + 23) & 0xFF for i in range(dfc.REST))
    want_ops = [("bypass", True), ("program", 4, 0), ("program", 6, 0), ("bypass", False)]
    peaks = []

    # 1. Positive erase-free clear from flagged stock (with arbitrary word 3 and sector residue).
    #    clear_flash_gate=True proves clear_bootflag enables [0xC0000000]/[0xC0000010] via 0x101BAC.
    for w3, clear_gate in ((ON, True), (0xA5A55A5A, False)):
        pre = (0, ON, ON, w3)
        r = run_recovery(d, clr, pre, rest=pattern, boot_via_stage1=True,
                         clear_flash_gate=clear_gate)
        peaks.append(r["stack_peak"])
        if (r["stop"] != "HALT" or r["modes"] != [1, 6] or r["lamp"] or not r["cf_off"] or
                not r["flash_disabled"] or r["bypass_left_open"] or r["ungated_writes"] or
                r["ops"] != want_ops or r["words"] != (0, 0, ON, w3) or r["rest"] != pattern):
            bad.append(("clear", hex(w3), r["stop"], r["lamp"], r["cf_off"], r["flash_disabled"],
                        r["bypass_left_open"], r["ungated_writes"], r["ops"],
                        [hex(x) for x in r["words"]], r["rest"] == pattern))
        # Next power-on WITH a marked card boots STOCK with 0 card reads.
        card_img = card_tool.build_image(clr, size_mb=64)
        marked = lambda lba: card_img[lba * 512:(lba + 1) * 512]  # noqa: E731
        po = dfc.power_on(d, r["words"], marked, {"AUTOEXEC.BIN": clr})
        if po["stop"] != "MAIN" or po["modes"] != [] or po["card_reads"] or po["flash_writes"]:
            bad.append(("post-marked-boot", hex(w3), po["stop"], po["modes"], po["card_reads"]))

    # 2. Refusal with 0 flash writes on non-flagged / marker-armed / RAM-exec / wrong stage-2 states.
    refusals = [
        ("already-clear", (0, 0, ON, ON), False, None),
        ("marker-armed", (ON, ON, ON, ON), True, None),
        ("ramexec-set", (0, ON, 0, ON), True, None),
        ("wrong-stage2", (0, ON, ON, ON), False, {0x1017BC: dfc.NOP}),
    ]
    for label, words, via_s1, patch_s2 in refusals:
        r = run_recovery(d, clr, words, rest=pattern, boot_via_stage1=via_s1, patch_s2=patch_s2)
        if r["stop"] != "HALT" or not r["lamp"] or r["writes"] != 0 or r["words"] != words or r["rest"] != pattern:
            bad.append(("refusal", label, r["stop"], r["lamp"], r["writes"]))

    # 3. Failure detection: silent misses on halfword 0 / halfword 1, plus DQ5 timeout on halfword 0.
    for label, off in (("silent-hw0", 4), ("silent-hw1", 6)):
        r = run_recovery(d, clr, (0, ON, ON, ON), rest=pattern, boot_via_stage1=True,
                         silent={off: 0x0001})
        if r["stop"] != "HALT" or not r["lamp"] or not r["flash_disabled"] or r["bypass_left_open"]:
            bad.append(("detect", label, r["stop"], r["lamp"], r["flash_disabled"], r["bypass_left_open"]))

    r_dq5 = run_recovery(d, clr, (0, ON, ON, ON), rest=pattern, boot_via_stage1=True, dq5_fail={4})
    if (r_dq5["stop"] != "HALT" or not r_dq5["lamp"] or not r_dq5["flash_disabled"] or
            r_dq5["bypass_left_open"] or r_dq5["fail_left_active"] or r_dq5["reset_cycles"] != 1 or
            len([op for op in r_dq5["ops"] if op[0] == "program"]) != 1):
        bad.append(("dq5-timeout", r_dq5["stop"], r_dq5["lamp"], r_dq5["flash_disabled"],
                    r_dq5["bypass_left_open"], r_dq5["fail_left_active"], r_dq5["reset_cycles"],
                    r_dq5["ops"]))

    # 4. Exhaustive power-loss cuts and partial 1 -> 0 bit-clear tears: 0 RAM_EXEC, 0 UPDATE/TORN.
    seen_plain, seen_marked = set(), set()
    partial_vals = (0xFFFF, 0xFFFE, 0x7FFF, 0x0001, 0x0000)
    for cut in range(len(want_ops)):
        r = run_recovery(d, clr, (0, ON, ON, ON), rest=pattern, boot_via_stage1=True, cut=cut)
        if r["stop"] != "CUT" or r["cut"] is None:
            bad.append(("cut-miss", cut, r["stop"]))
            continue
        _, op, mem = r["cut"]
        if op[0] == "program":
            off = op[1]
            ws = []
            for pv in partial_vals:
                mm = bytearray(mem)
                struct.pack_into("<H", mm, off, pv)
                ws.append(struct.unpack_from("<4I", mm, 0))
        else:
            ws = [struct.unpack_from("<4I", mem, 0)]
        for w in ws:
            op_p = dfc.outcome(d, w, dfc.PLAIN)
            op_m = dfc.outcome(d, w, dfc.MARKED)
            seen_plain.add(op_p)
            seen_marked.add(op_m)
            if op_p not in ("FLAGGED_STOCK", "STOCK"):
                bad.append(("erase-free-tear-plain", cut, [hex(x) for x in w], op_p))
            want_m = "CARD_BOOT" if w[1] == ON else "STOCK"
            if op_m != want_m:
                bad.append(("erase-free-tear-marked", cut, [hex(x) for x in w], op_m, want_m))

    if seen_plain != {"FLAGGED_STOCK", "STOCK"} or seen_marked != {"CARD_BOOT", "STOCK"}:
        bad.append(("tear-coverage", seen_plain, seen_marked))

    max_sp = max(peaks) if peaks else -1
    if max_sp <= 0 or max_sp > 256:
        bad.append(("stack-peak", max_sp))

    return not bad, ("0 erases, 4 ops (bypass+2x prog+bypass off), bytes 16..8191 preserved; "
                     "marked card after clear -> MAIN [] (0 card reads); 4/4 refusals (0 writes); "
                     "3/3 silent/DQ5(+0x00F0 reset) detections; tears: plain=%s marked=%s "
                     "(0 RAM_EXEC, 0 SECTOR0_TORN); DTCM stack peak=%d B"
                     % (sorted(seen_plain), sorted(seen_marked), max_sp)
                     if not bad else "%r" % (bad[0],))


def rp6_disarm_marker(d, m, art, ctx):
    """The Q2 enabler's erased-sector tear (marker -1, bootflag -1, RAM-exec -1) -> flagged stock."""
    bad = []
    dis = art["disarm"]["bin"]
    pattern = bytes((i * 37 + 11) & 0xFF for i in range(dfc.REST))
    want_ops = [("bypass", True), ("program", 0, 0), ("program", 2, 0), ("bypass", False)]
    peaks = []

    # 1. Positive: from the erased-sector class, through stage 1 with the marked card (the flag is
    #    -1, so the card is checked before update mode), with arbitrary word 3 and residue.
    for w3, clear_gate in ((ON, True), (0x5AA5A55A, False)):
        pre = (ON, ON, ON, w3)
        r = run_recovery(d, dis, pre, rest=pattern, boot_via_stage1=True, clear_flash_gate=clear_gate)
        peaks.append(r["stack_peak"])
        if (r["stop"] != "HALT" or r["modes"] != [1, 6] or r["lamp"] or not r["cf_off"] or
                not r["flash_disabled"] or r["bypass_left_open"] or r["ungated_writes"] or
                r["ops"] != want_ops or r["words"] != (0, ON, ON, w3) or r["rest"] != pattern):
            bad.append(("disarm", hex(w3), r["stop"], r["modes"], r["lamp"], r["ops"],
                        [hex(x) for x in r["words"]]))
        plain, marked = dfc.outcome(d, r["words"], dfc.PLAIN), dfc.outcome(d, r["words"], dfc.MARKED)
        if plain != "FLAGGED_STOCK" or marked != "CARD_BOOT":
            bad.append(("post-disarm", hex(w3), plain, marked))

    # 2. Refusal with 0 flash writes on every other state (direct entry where stage 1 would not
    #    check the card), and on a wrong stage-2 fingerprint.
    refusals = [
        ("flagged-stock", (0, ON, ON, ON), True, None),
        ("stock", (0, 0, ON, ON), False, None),
        ("marker-only", (ON, 0, ON, ON), False, None),
        ("ramexec-erased", (ON, ON, 0, ON), True, None),
        ("ramexec", (0, 0, 0, ON), True, None),
        ("wrong-stage2", (ON, ON, ON, ON), True, {0x1017BC: dfc.NOP}),
    ]
    for label, words, via_s1, patch_s2 in refusals:
        r = run_recovery(d, dis, words, rest=pattern, boot_via_stage1=via_s1, patch_s2=patch_s2)
        if r["stop"] != "HALT" or not r["lamp"] or r["writes"] != 0 or r["words"] != words:
            bad.append(("refusal", label, r["stop"], r["lamp"], r["writes"]))

    # 3. Failure detection: silent misses on each halfword, DQ5 on halfword 0 (+0x00F0 reset).
    for label, off in (("silent-hw0", 0), ("silent-hw1", 2)):
        r = run_recovery(d, dis, (ON, ON, ON, ON), rest=pattern, boot_via_stage1=True,
                         silent={off: 0x0001})
        if r["stop"] != "HALT" or not r["lamp"] or not r["flash_disabled"] or r["bypass_left_open"]:
            bad.append(("detect", label, r["stop"], r["lamp"], r["flash_disabled"]))
    r = run_recovery(d, dis, (ON, ON, ON, ON), rest=pattern, boot_via_stage1=True, dq5_fail={0})
    if (r["stop"] != "HALT" or not r["lamp"] or not r["flash_disabled"] or r["bypass_left_open"] or
            r["fail_left_active"] or r["reset_cycles"] != 1 or
            len([op for op in r["ops"] if op[0] == "program"]) != 1):
        bad.append(("dq5-timeout", r["stop"], r["lamp"], r["reset_cycles"], r["ops"]))

    # 4. Every power-loss cut and partial 1 -> 0 clear: unchanged (run again) or flagged stock.
    seen = set()
    for cut in range(len(want_ops)):
        r = run_recovery(d, dis, (ON, ON, ON, ON), rest=pattern, boot_via_stage1=True, cut=cut)
        if r["stop"] != "CUT" or r["cut"] is None:
            bad.append(("cut-miss", cut, r["stop"]))
            continue
        _, op, mem = r["cut"]
        ws = [struct.unpack_from("<4I", mem, 0)]
        if op[0] == "program":
            ws = []
            for pv in (0xFFFF, 0xFFFE, 0x7FFF, 0x0001, 0x0000):
                mm = bytearray(mem)
                struct.pack_into("<H", mm, op[1], pv)
                ws.append(struct.unpack_from("<4I", mm, 0))
        for w in ws:
            p, k = dfc.outcome(d, w, dfc.PLAIN), dfc.outcome(d, w, dfc.MARKED)
            seen.add(p)
            want_p = "UPDATE" if w[0] == ON else "FLAGGED_STOCK"
            if p != want_p or k != "CARD_BOOT" or w[1:3] != (ON, ON):
                bad.append(("tear", cut, [hex(x) for x in w], p, k))
    if seen != {"UPDATE", "FLAGGED_STOCK"}:
        bad.append(("tear-coverage", seen))

    max_sp = max(peaks) if peaks else -1
    if max_sp <= 0 or max_sp > 256:
        bad.append(("stack-peak", max_sp))

    return not bad, ("erased-sector class {-1,-1,-1} -> flagged stock {0,-1,-1,-1} with 0 erases "
                     "(4 ops), rest preserved; plain card -> MAIN after the card check, marked "
                     "card -> CARD_BOOT; 6/6 refusals (0 writes); 3/3 silent/DQ5 detections; "
                     "tears: plain=%s, marked always CARD_BOOT (0 RAM_EXEC); DTCM stack peak=%d B"
                     % (sorted(seen), max_sp) if not bad else "%r" % (bad[0],))


CHECKS = (
    ("RP1 reproducible builds", rp1_builds),
    ("RP2 Q1 D-FLAGS-0 card", rp2_dflags0),
    ("RP3 Q3 passthrough", rp3_passthrough),
    ("RP4 M4 RAM-exec repair", rp4_repair_ramexec),
    ("RP5 M4 erase-free clear", rp5_clear_bootflag),
    ("RP6 M4 marker disarm", rp6_disarm_marker),
)


# ---------------------------------------------------------------------------------------
# Negative controls: each mutates a real payload source, rebuilds, and must fail its target check.
def _sub(text, old, new):
    assert old in text, "mutation anchor not found: %r" % (old,)
    return text.replace(old, new, 1)


CONTROLS = (
    ("passthrough_skip_cf_off", "passthrough", "payload/recovery/passthrough/passthrough.S",
     "RP3 Q3 passthrough",
     lambda s: _sub(s, "    str     r2, [r1, #0x84]\n    mov     r2, #0x40\n    str     r2, [r1, #0x88]",
                       "    nop\n    mov     r2, #0x40\n    nop")),
    ("passthrough_skip_rom_check", "passthrough", "payload/recovery/passthrough/passthrough.S",
     "RP3 Q3 passthrough",
     lambda s: _sub(s, "    bne     refuse\n    ldr     r2, [r0, #4]",
                       "    nop\n    ldr     r2, [r0, #4]")),
    ("passthrough_no_refusal_lamp", "passthrough", "payload/recovery/passthrough/passthrough.S",
     "RP3 Q3 passthrough",
     lambda s: _sub(s, "    orr     r2, r2, #2\n    str     r2, [r1, #0xA0]",
                       "    nop\n    nop")),
    ("repair_skip_ramexec_guard", "repair", "payload/recovery/repair_ramexec/repair.c",
     "RP4 M4 RAM-exec repair",
     lambda s: _sub(s, "    if (cur[2] == 0xFFFFFFFFu || rd32(FLASH_SECTOR0 + 8u) != cur[2])\n        halt_status(0);",
                       "    (void)cur;")),
    ("repair_skip_16byte_verify", "repair", "payload/recovery/repair_ramexec/repair.c",
     "RP4 M4 RAM-exec repair",
     lambda s: _sub(s, "    for (i = 0; i < 4u; i++) {\n        if (rd32(FLASH_SECTOR0 + i * 4u) != want[i])\n            halt_status(0);\n    }",
                       "    /* DF2 regression: skip 16-byte verify */")),
    ("repair_skip_erase_verify", "repair", "payload/recovery/repair_ramexec/repair.c",
     "RP4 M4 RAM-exec repair",
     lambda s: _sub(s, "    for (i = 4u; i < SECTOR0_WORDS; i++) {\n        if (rd32(FLASH_SECTOR0 + i * 4u) != 0xFFFFFFFFu)\n            halt_status(0);\n    }",
                       "    /* DF2 regression: skip erase verify */")),
    ("repair_skip_stage2_sig", "repair", "payload/recovery/repair_ramexec/repair.c",
     "RP4 M4 RAM-exec repair",
     lambda s: _sub(s, "        if (rd32(sig[i].addr) != sig[i].word0)\n            return 0;",
                       "        if (rd32(sig[i].addr) == 0xDEADBEEFu)\n            return 0;")),
    # The 96176b6 target {0, 0, -1, -1}: closes the marked-card path together with the marker.
    ("repair_clears_bootflag", "repair", "payload/recovery/repair_ramexec/repair.c",
     "RP4 M4 RAM-exec repair",
     lambda s: _sub(s, "    want[1] = 0xFFFFFFFFu;", "    want[1] = 0u;")),
    ("clear_skip_flag_guard", "clear", "payload/recovery/clear_bootflag/clear.c",
     "RP5 M4 erase-free clear",
     lambda s: _sub(s, "    if (w0 == 0xFFFFFFFFu || w1 != 0xFFFFFFFFu || w2 != 0xFFFFFFFFu)\n        halt_status(0);",
                       "    (void)w1;")),
    ("clear_skip_flash_en", "clear", "payload/recovery/clear_bootflag/clear.c",
     "RP5 M4 erase-free clear",
     lambda s: _sub(s, "    ((void_fn)FN_FLASH_EN)();",
                       "    /* omit flash write enable */")),
    ("clear_skip_bypass_off", "clear", "payload/recovery/clear_bootflag/clear.c",
     "RP5 M4 erase-free clear",
     lambda s: _sub(s, "    ((void_fn)FN_BYPASS_OFF)();",
                       "    /* leave unlock bypass active */")),
    ("clear_skip_stage2_sig", "clear", "payload/recovery/clear_bootflag/clear.c",
     "RP5 M4 erase-free clear",
     lambda s: _sub(s, "        if (rd32(sig[i].addr) != sig[i].word0)\n            return 0;",
                       "        if (rd32(sig[i].addr) == 0xDEADBEEFu)\n            return 0;")),
    ("clear_skip_verify", "clear", "payload/recovery/clear_bootflag/clear.c",
     "RP5 M4 erase-free clear",
     lambda s: _sub(s, "    if (rd32(FLASH_SECTOR0 + 0u) != w0 ||\n"
                       "        rd32(FLASH_SECTOR0 + 4u) != 0u ||\n"
                       "        rd32(FLASH_SECTOR0 + 8u) != w2 ||\n"
                       "        rd32(FLASH_SECTOR0 + 12u) != w3)\n"
                       "        halt_status(0);",
                       "    (void)w0; (void)w2; (void)w3;")),
    ("disarm_skip_guard", "disarm", "payload/recovery/disarm_marker/disarm.c",
     "RP6 M4 marker disarm",
     lambda s: _sub(s, "    if (w0 != 0xFFFFFFFFu || w1 != 0xFFFFFFFFu || w2 != 0xFFFFFFFFu)\n        halt_status(0);",
                       "    (void)w0;")),
    ("disarm_wrong_word", "disarm", "payload/recovery/disarm_marker/disarm.c",
     "RP6 M4 marker disarm",
     lambda s: _sub(s, "(FLASH_SECTOR0 + 0u, 0u)", "(FLASH_SECTOR0 + 4u, 0u)")),
    ("disarm_skip_flash_en", "disarm", "payload/recovery/disarm_marker/disarm.c",
     "RP6 M4 marker disarm",
     lambda s: _sub(s, "    ((void_fn)FN_FLASH_EN)();", "    /* omit flash write enable */")),
    ("disarm_skip_verify", "disarm", "payload/recovery/disarm_marker/disarm.c",
     "RP6 M4 marker disarm",
     lambda s: _sub(s, "    if (rd32(FLASH_SECTOR0 + 0u) != 0u ||\n"
                       "        rd32(FLASH_SECTOR0 + 4u) != w1 ||\n"
                       "        rd32(FLASH_SECTOR0 + 8u) != w2 ||\n"
                       "        rd32(FLASH_SECTOR0 + 12u) != w3)\n"
                       "        halt_status(0);",
                       "    (void)w3;")),
)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image", nargs="?", default=blc.DEFAULTS["image"])
    ap.add_argument("--main", default=os.path.join(
        ROOT, "artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"))
    ap.add_argument("--no-controls", action="store_true")
    args = ap.parse_args()

    for p in (args.image, args.main):
        if not os.path.exists(p):
            print("FAIL: input %s not found (Canon data stays outside git)" % p)
            return 2

    d = bytearray(open(args.image, "rb").read())
    m = bytearray(open(args.main, "rb").read())
    if hashlib.sha256(d).hexdigest() != blc.IMAGE_SHA256:
        print("FAIL: image is not the 30D bootloader window (sha256 %s)" % hashlib.sha256(d).hexdigest())
        return 2
    if hashlib.sha256(m).hexdigest() != lcc.MAIN_SHA256:
        print("FAIL: main firmware is not 30D 1.0.6 (sha256 %s)" % hashlib.sha256(m).hexdigest())
        return 2

    print("inputs: bootloader %s… main %s…" % (
        hashlib.sha256(d).hexdigest()[:12], hashlib.sha256(m).hexdigest()[:12]))

    failures = []
    with tempfile.TemporaryDirectory(prefix="sl_recovery_check_") as td:
        art = build_all_artifacts(os.path.join(td, "base"))
        check_map = dict(CHECKS)
        for name, fn in CHECKS:
            ok, detail = fn(d, m, art, {})
            print("%s %-24s %s" % ("PASS" if ok else "FAIL", name, detail))
            if not ok:
                failures.append(name)
        print("positive: %s" % ("PASS" if not failures else "FAIL"))

        if not args.no_controls:
            rejected = 0
            for cname, key, src_rel, target_check, mutate in CONTROLS:
                src_text = open(os.path.join(ROOT, src_rel), encoding="utf-8").read()
                mut_text = mutate(src_text)
                mut_path = os.path.join(td, cname + os.path.splitext(src_rel)[1])
                with open(mut_path, "w", encoding="utf-8", newline="\n") as f:
                    f.write(mut_text)
                mut_art = dict(art)
                mut_art[key] = build_all_artifacts(os.path.join(td, "ctl_" + cname), {key: mut_path})[key]
                ok, detail = check_map[target_check](d, m, mut_art, {"skip_card_selftest": True})
                if not ok:
                    rejected += 1
                    print("control %-28s rejected (%s)" % (cname, target_check))
                else:
                    print("control %-28s ACCEPTED (%s)" % (cname, target_check))
                    failures.append("control:" + cname)
            print("controls: %s (%d/%d rejected)" % (
                "PASS" if rejected == len(CONTROLS) else "FAIL", rejected, len(CONTROLS)))

    print("RESULT: %s" % ("PASS" if not failures else "FAIL"))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
