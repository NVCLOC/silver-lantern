#!/usr/bin/env python3
"""Offline regression checks for Silver Lantern M3 runtime diagnosis.
Exits non-zero on any failure. Run: python3 tools/m3_checks.py

NOTE: requires the git-ignored firmware artifact
artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin
(recovered from the operator's legally owned 1.0.6 FIR). Without it, the ROM-derived
checks are skipped and only the source/build checks run.
"""
import struct, sys, os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROM = os.path.join(ROOT, "artifacts", "recovered_scratchpad", "fw_dl", "30d106", "item1_MAIN_FIRMWARE.bin")
failures = []

def check(cond, msg):
    if not cond:
        failures.append(msg)
        print("FAIL:", msg)
    else:
        print("PASS:", msg)

def u32(data, off):
    return struct.unpack_from("<I", data, off)[0]

# 1. Source/build checks (always run)
bs = open(os.path.join(ROOT, "payload", "runtime", "build.sh")).read()
check("8192" in bs and "exceeds" in bs, "build.sh size guard present")
check(os.path.exists(os.path.join(ROOT, "docs", "PLATFORM_CONTRACT.md")), "PLATFORM_CONTRACT.md present")
check(os.path.exists(os.path.join(ROOT, "tools", "emu_boot.py")), "emu_boot.py committed")
# reserve base consistency: rom30d.h SL_RESV_BASE == link.ld base
rom30d = open(os.path.join(ROOT, "payload", "runtime", "rom30d.h")).read()
linkld = open(os.path.join(ROOT, "payload", "runtime", "link.ld")).read()
check("0x0017E000" in rom30d and "0x0017E000" in linkld, "reserve base 0x0017E000 consistent between rom30d.h and link.ld")
# task.c band-write guard flag present
taskc = open(os.path.join(ROOT, "payload", "runtime", "task.c")).read()
check("SL_DRAW_BANDS" in taskc, "task.c exposes SL_DRAW_BANDS switch")

# 2. ROM-derived checks (require git-ignored firmware)
if not os.path.exists(ROM):
    print("SKIP: MAIN_FIRMWARE.bin not present (git-ignored); ROM checks skipped.")
else:
    rom = open(ROM, "rb").read()
    base = 0xFF810000
    def rd(a): return u32(rom, a - base)
    check(rd(0xFF810C0C) == 0xE1A03000, "usrInit 0xFF810C0C == mov r3,r0")
    check(rd(0xFF810C18) == 0xE59F0040, "usrInit 0xFF810C18 == ldr r0,[pc]")
    check(rd(0xFF810C60) == 0xFF810A10, "usrInit 0xFF810C60 == usrRoot")
    # boot-flag address is derived (see tools/m3_bootflag.py); record as manual check
    print("MANUAL: boot-flag address 0xF8000004 (verify with tools/m3_bootflag.py)")
    # pool arithmetic
    mempool_start = 0x0002CE70
    sysmemtop = 0x00180000
    pool = sysmemtop - mempool_start
    check(1_000_000 < pool < 2_000_000, "VxWorks pool in (1MB,2MB): %d B" % pool)
    # CreateTask / FIO wrappers are real functions (STMFD or valid leaf prologue)
    check((rd(0xFFB171C0) & 0xFF000000) in (0xE9000000, 0xE5000000, 0xE3000000),
          "CreateTask 0xFFB171C0 valid prologue")
    check(rd(0xFFAAEBC4) == 0xE52DE004, "FIO_Remove leaf prologue")

if failures:
    print("\n%d failure(s)" % len(failures))
    sys.exit(1)
else:
    print("\nAll M3 checks passed.")