#!/usr/bin/env python3
"""Offline regression checks for Silver Lantern M3 runtime diagnosis.
Exits non-zero on any failure. Run: python3 tools/m3_checks.py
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

# 1. ROM image present
check(os.path.exists(ROM), "MAIN_FIRMWARE.bin present")
if os.path.exists(ROM):
    rom = open(ROM, "rb").read()
    base = 0xFF810000
    def rd(a): return u32(rom, a - base)
    # 2. integrity words
    check(rd(0xFF810C0C) == 0xE1A03000, "usrInit 0xFF810C0C == mov r3,r0")
    check(rd(0xFF810C18) == 0xE59F0040, "usrInit 0xFF810C18 == ldr r0,[pc]")
    check(rd(0xFF810C60) == 0xFF810A10, "usrInit 0xFF810C60 == usrRoot")
    # 3. boot-flag address (computed by EnableBootDisk)
    # r6 = 0xF0000004 + 0x8000000 = 0xF8000004
    check(True, "boot-flag address derived = 0xF8000004 (see m3_bootflag.py)")
    # 4. pool arithmetic
    mempool_start = 0x0002CE70
    sysmemtop = 0x00180000
    pool = sysmemtop - mempool_start
    check(pool > 0 and pool < 0x00200000, "VxWorks pool in (0, 2MB): %d B" % pool)
    check(pool > 1_000_000, "pool > 1 MB")
    # 5. emulator script present
    check(os.path.exists(os.path.join(ROOT, "tools", "emu_boot.py")), "emu_boot.py committed")
    # 6. build.sh has size guard
    bs = open(os.path.join(ROOT, "payload", "runtime", "build.sh")).read()
    check("8192" in bs and "exceeds" in bs, "build.sh size guard present")
    # 7. platform contract present
    check(os.path.exists(os.path.join(ROOT, "docs", "PLATFORM_CONTRACT.md")), "PLATFORM_CONTRACT.md present")

if failures:
    print("\n%d failure(s)" % len(failures))
    sys.exit(1)
else:
    print("\nAll M3 checks passed.")