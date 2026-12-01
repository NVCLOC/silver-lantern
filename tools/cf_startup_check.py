"""Re-check the [RE] facts behind docs/CF_STARTUP_LOADING.md on the 30D 1.0.6 images.

Usage: python3 tools/cf_startup_check.py [dir with item1_MAIN_FIRMWARE.bin + flasher.bin]
Exit 0 only if every fact holds on the real images AND every negative control (a mutated
image) is rejected. Read-only; Canon images are never committed (see .gitignore).
"""
import os, struct, sys
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM

ROM_BASE, FL_BASE = 0xFF810000, 0x800030  # flasher.bin starts at FIR offset 0x30
MD = Cs(CS_ARCH_ARM, CS_MODE_ARM)


def asm(d, base, addr, n):
    o = addr - base
    return [f"{i.mnemonic} {i.op_str}" for i in MD.disasm(d[o:o + 4 * n], addr)]


def in_order(lines, wanted):
    """True if each wanted string occurs in lines, in this order."""
    i = 0
    for ln in lines:
        if i < len(wanted) and ln == wanted[i]:
            i += 1
    return i == len(wanted)


def bl_callers(d, base, target):
    out = []
    for o in range(0, len(d) - 3, 4):
        w = struct.unpack_from("<I", d, o)[0]
        if (w & 0x0F000000) == 0x0B000000:
            off = w & 0xFFFFFF
            off -= (off & 0x800000) << 1
            if base + o + 8 + off * 4 == target:
                out.append(base + o)
    return out


def check(rom, fl):
    fails = []
    def need(ok, what):
        if not ok:
            fails.append(what)

    # F1: neither the main firmware nor the flasher names the card-autoload markers.
    for name, d in (("MAIN_FIRMWARE", rom), ("flasher", fl)):
        for s in (b"AUTOEXEC", b"BOOTDISK", b"EOS_DEVELOP"):
            need(s not in d, f"F1 {s.decode()} in {name}")

    # F2: EnableBootDisk = copy flash block to RAM, set word 0xF8000004 to ~0, erase, program.
    need(in_order(asm(rom, ROM_BASE, 0xFF9373C8, 52), [
        "mov r6, #0xf0000004", "add r6, r6, #0x8000000",
        "bl #0xffb22478", "bl #0xffb22348",          # find the block holding r6
        "bl #0xffb28be8",                             # allocate block-sized buffer
        "bl #0xffb4ca08",                             # copy block into it
        "mvn r3, #0", "str r3, [r7, r2]",             # flag word := 0xFFFFFFFF
        "bl #0xffb221d8",                             # erase whole block
        "bl #0xffb220d4",                             # program whole block back
    ]), "F2 EnableBootDisk shape")
    need(in_order(asm(rom, ROM_BASE, 0xFF9374AC, 8),
                  ["mov r6, #0xf0000004", "add r6, r6, #0x8000000"]), "F2 DisableBootDisk addr")

    # F3: Canon's flasher rewrites the bootloader at 0xF87F0000 (8 x 8 KB) and erases the main
    # firmware from 0xF8010000 in 64 KB steps; neither range covers 0xF8000000-0xF800FFFF.
    need(in_order(asm(fl, FL_BASE, 0x8029D8, 48), [
        "mov r1, #0xf8000000", "add r1, r1, #0x7f0000", "mov r2, #0x10000",
        "cmp r3, #7", "add r2, r3, #0x2000"]), "F3 bootloader range")
    need(in_order(asm(fl, FL_BASE, 0x802C0C, 30), [
        "mov r3, #0xf8000000", "add r3, r3, #0x10000", "cmp r3, #0x5d",
        "add r2, r3, #0x10000"]), "F3 main firmware range")

    # F4: other data in the first 64 KB of flash: board adjustment and ROM-manager regions.
    need(in_order(asm(rom, ROM_BASE, 0xFFB0CBDC, 6),
                  ["mov r4, #0xf8000000", "add r4, r4, #0x2000"]), "F4 board adj 0xF8002000")
    need(in_order(asm(rom, ROM_BASE, 0xFFB26634, 2),
                  ["mov r0, #0xf8000000", "add r0, r0, #0x4000"]), "F4 region 0xF8004000")
    need(in_order(asm(rom, ROM_BASE, 0xFFB26674, 2),
                  ["mov r0, #0xf8000000", "add r0, r0, #0x8000"]), "F4 region 0xF8008000")

    # F5: the FIO open wrapper has exactly the 12 call sites classified in the doc.
    need(len(bl_callers(rom, ROM_BASE, 0xFFAAEBA4)) == 12, "F5 FIO open call sites != 12")
    return fails


def patch(d, base, addr, word):
    b = bytearray(d)
    struct.pack_into("<I", b, addr - base, word)
    return bytes(b)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        here, "..", "artifacts", "recovered_scratchpad", "fw_dl", "30d106")
    rom = open(os.path.join(src, "item1_MAIN_FIRMWARE.bin"), "rb").read()
    fl = open(os.path.join(src, "flasher.bin"), "rb").read()

    fails = check(rom, fl)
    print("positive:", "PASS" if not fails else f"FAIL {fails}")

    mutants = {  # each must make check() fail
        "AUTOEXEC string injected": (rom + b"AUTOEXEC", fl),
        "flag address add removed": (patch(rom, ROM_BASE, 0xFF9373D0, 0xE1A00000), fl),
        "main erase starts at 0xF8000000": (rom, patch(fl, FL_BASE, 0x802C2C, 0xE1A00000)),
        "extra FIO open call site": (patch(rom, ROM_BASE, 0xFF810000, 0xEB000000 | (
            ((0xFFAAEBA4 - 0xFF810008) >> 2) & 0xFFFFFF)), fl),
    }
    bad = 0
    for name, (r, f) in mutants.items():
        caught = bool(check(r, f))
        bad += not caught
        print(f"negative [{name}]:", "rejected" if caught else "NOT REJECTED")
    sys.exit(1 if fails or bad else 0)


if __name__ == "__main__":
    main()
