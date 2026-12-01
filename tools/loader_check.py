#!/usr/bin/env python3
"""Offline checks for EOS 30D 1.0.6 normal-startup loader evidence (L1-L12).

Re-derives the `[RE]` facts in docs/LOADER_MECHANISMS_30D.md from Canon's
decrypted MAIN_FIRMWARE item. Positive run plus one negative control per check;
every control must trip exactly the check it targets.

Requires the git-ignored firmware artifact (from the operator's legally owned
1.0.6 FIR). Without it only the SKIP line is printed.

Usage:
    python3 tools/loader_check.py [path/to/item1_MAIN_FIRMWARE.bin]
"""
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_ROM = os.path.join(
    ROOT, "artifacts", "recovered_scratchpad", "fw_dl", "30d106",
    "item1_MAIN_FIRMWARE.bin")
BASE = 0xFF810000

# ARM946E-S register/cache constants used by the checks.
BL_RANGE_WORDS = 0x800000          # signed 24-bit word offset
RAM_CANDIDATES = (0x00800000, 0x0017E000, 0x00200000, 0x00180000)


def u32(rom, addr):
    return struct.unpack_from("<I", rom, addr - BASE)[0]


def bl_target(word, site):
    off = word & 0xFFFFFF
    if off & 0x800000:
        off -= 0x1000000
    return site + 8 + off * 4


def b_target(word, site):
    return bl_target(word, site)


def find_str(rom, text):
    out = []
    i = rom.find(text.encode())
    while i >= 0:
        out.append(BASE + i)
        i = rom.find(text.encode(), i + 1)
    return out


def cstr(rom, addr, limit=64):
    off = addr - BASE
    end = rom.find(b"\0", off, off + limit)
    if end <= off:
        return None
    return rom[off:end].decode("latin-1")


def bl_sites(rom, target):
    out = []
    for off in range(0, len(rom) - 3, 4):
        w = struct.unpack_from("<I", rom, off)[0]
        if (w & 0x0E000000) == 0x0A000000:
            site = BASE + off
            if bl_target(w, site) == target:
                out.append(site)
    return out


def mov_imm_sites(rom, value):
    """Aligned `mov rX,#value` instructions (ARM data processing, opcode 13)."""
    out = []
    for off in range(0, len(rom) - 3, 4):
        w = struct.unpack_from("<I", rom, off)[0]
        if (w & 0x0FE00000) != 0x03A00000:
            continue
        imm = w & 0xFF
        rot = ((w >> 8) & 0xF) * 2
        if rot:
            imm = ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF
        if imm == value:
            out.append(BASE + off)
    return out


def reaches_bl(site, target):
    """ARM BL reaches +/-32 MB modulo 2^32: the window wraps past 0xFFFFFFFF."""
    delta = (target - (site + 8)) & 0xFFFFFFFF
    return delta % 4 == 0 and (delta <= (BL_RANGE_WORDS << 2) - 4 or
                               delta >= 0x100000000 - (BL_RANGE_WORDS << 2))


# --- checks ---------------------------------------------------------------

def l1_cold_entry(rom):
    ok = (u32(rom, 0xFF810000) == 0xE3A00002 and
          u32(rom, 0xFF810074) == 0xE51FF004 and
          u32(rom, 0xFF810078) == 0xFF81008C)
    return ok, "cold entry 0xFF810000: mov r0,#2; ldr pc,=0xFF81008C"


def l2_kernel_init(rom):
    ok = (u32(rom, 0xFF810B6C) == 0xE92D4030 and
          u32(rom, 0xFF810C18) == 0xE59F0040 and
          u32(rom, 0xFF810C60) == 0xFF810A10 and
          u32(rom, 0xFF810C1C) == 0xE3A01901 and
          bl_target(u32(rom, 0xFF810C28), 0xFF810C28) == 0xFFB3B104)
    return ok, "usrInit 0xFF810B6C starts usrRoot 0xFF810A10 (0x4000 stack) via kernelInit"


def l3_usrroot_tail(rom):
    ok = (u32(rom, 0xFF810A10) == 0xE92D4030 and
          b_target(u32(rom, 0xFF810B40), 0xFF810B40) == 0xFF8104B0 and
          u32(rom, 0xFF8104B0) == 0xE52DE004 and
          b_target(u32(rom, 0xFF8104B8), 0xFF8104B8) == 0xFF8112E4)
    return ok, "usrRoot 0xFF810A10 -> 0xFF8104B0 -> tail branch 0xFF8112E4"


def l4_heap_before_task(rom):
    ok = (u32(rom, 0xFF8112E8) == 0xE3A01502 and
          u32(rom, 0xFF8112EC) == 0xE3A00602 and
          bl_target(u32(rom, 0xFF8112F4), 0xFF8112F4) == 0xFFB17E84)
    return ok, "0xFF8112E4 initialises the heap [0x200000,0x800000) before CreateTask"


def l5_first_task_create(rom):
    want = {
        0xFF811310: 0xE3A0C000,  # mov ip,#0
        0xFF811314: 0xE3A01019,  # mov r1,#25
        0xFF811318: 0xE3A02A02,  # mov r2,#0x2000
        0xFF81131C: 0xE59F3014,  # ldr r3,[pc,#0x14]
        0xFF811320: 0xE59F0014,  # ldr r0,[pc,#0x14]
        0xFF811324: 0xE58DC000,  # str ip,[sp]
    }
    ok = all(u32(rom, a) == w for a, w in want.items())
    ok = ok and bl_target(u32(rom, 0xFF811328), 0xFF811328) == 0xFFB171C0
    ok = ok and u32(rom, 0xFF811338) == 0xFF810F9C
    ok = ok and u32(rom, 0xFF81133C) == 0xFF810F50
    return ok, "0xFF811328 CreateTask(\"Startup\", prio 25, stack 0x2000, entry 0xFF810F9C)"


def l6_startup_entry(rom):
    ok = (cstr(rom, 0xFF810F50) == "Startup" and
          u32(rom, 0xFF810F9C) == 0xE52DE004 and
          u32(rom, 0xFF810FA0) == 0xE24DD004 and
          bl_sites(rom, 0xFF810F9C) == [])
    return ok, "Startup name literal and entry 0xFF810F9C (entry never called directly)"


def l7_startup_body(rom):
    ok = (u32(rom, 0xFF810FB4) == 0xE3A0033E and
          bl_target(u32(rom, 0xFF810FB8), 0xFF810FB8) == 0xFFB28A5C and
          bl_target(u32(rom, 0xFF81109C), 0xFF81109C) == 0xFF811460 and
          bl_target(u32(rom, 0xFF8110A8), 0xFF8110A8) == 0xFF81B308)
    return ok, "Startup installs flash at 0xF8000000, then creates ShootMain and MainCtrl"


def l8_no_shell(rom):
    names = ("tShell", "usrShell", "cmdExec", "Shell", "shell", "spawn")
    hits = {n: find_str(rom, n) for n in names}
    ok = all(not v for v in hits.values())
    return ok, "no VxWorks shell/task-spawn names in the 30D main firmware"


def l9_cp15(rom):
    c9 = []
    for off in range(0, len(rom) - 3, 4):
        w = struct.unpack_from("<I", rom, off)[0]
        # MCR/MRC p15, *, *, c9, *, * (any Rd/op2/CRm)
        if (w & 0x0FFF0F00) == 0x0E090F00:
            c9.append(BASE + off)
    ok = (c9 == [0xFF8101A0, 0xFF8101AC] and
          u32(rom, 0xFF81017C) == 0xE3A01078 and
          u32(rom, 0xFF81018C) == 0xEE071F15 and
          u32(rom, 0xFF810190) == 0xEE071F16 and
          u32(rom, 0xFF810194) == 0xEE191F11 and
          u32(rom, 0xFF810198) == 0xE3A02101 and
          u32(rom, 0xFF81019C) == 0xE3821006 and
          u32(rom, 0xFF8101A4) == 0xEE191F31 and
          u32(rom, 0xFF8101A8) == 0xE3811006 and
          u32(rom, 0xFFB2FEE0) == 0xEE070F15 and
          u32(rom, 0xFFB2FE60) == 0xEE070F5E and
          u32(rom, 0xFFB2FE78) == 0xEE070F9A and
          bl_sites(rom, 0xFF81017C) == [] and
          not _pool_refs(rom, 0xFF81017C))
    return ok, "CP15 c9 lockdown exists only in the uncalled warm-reset block 0xFF81017C"


def _pool_refs(rom, value):
    pat = struct.pack("<I", value)
    out = []
    i = rom.find(pat)
    while i >= 0:
        if i % 4 == 0:
            out.append(BASE + i)
        i = rom.find(pat, i + 1)
    return out


def l10_branch_range(rom):
    del rom  # pure address arithmetic
    delta = (0x00800000 - (0xFF811328 + 8)) & 0xFFFFFFFF
    ok = (delta == 0x00FEECD0 and
          reaches_bl(0xFF811328, 0x00800000) and
          reaches_bl(0xFF811328, 0x0017E000) and
          reaches_bl(0xFF811328, 0x00180000) and
          reaches_bl(0xFF811328, 0x00200000) and
          not reaches_bl(0xFF811328, 0x02000000))
    return ok, "a BL at 0xFF811328 reaches 0x800000 by 32-bit wrap (delta 0x00FEECD0)"


def l11_flag_writers(rom):
    sites = mov_imm_sites(rom, 0xF0000004)
    ok = (sites == [0xFF810448, 0xFF9373CC, 0xFF9374B0] and
          u32(rom, 0xFF9373D0) == 0xE2866302 and   # add r6,#0x08000000 -> 0xF8000004
          u32(rom, 0xFF81044C) == 0x0284453E and   # addeq r4,#0x0F800000
          u32(rom, 0xFF810450) == 0x02844801)      # addeq r4,#0x00010000 -> 0xFF810004
    return ok, "only EnableBootDisk/DisableBootDisk build 0xF8000004; the third builds 0xFF810004"


def _flag_base_sites(rom):
    """(site, Rd) pairs that put 0xF8000000 in a register: mov immediate or loaded literal."""
    sites = []
    for off in range(0, len(rom) - 3, 4):
        w = struct.unpack_from("<I", rom, off)[0]
        if (w & 0x0FE00000) == 0x03A00000:
            imm = w & 0xFF
            rot = ((w >> 8) & 0xF) * 2
            if rot:
                imm = ((imm >> rot) | (imm << (32 - rot))) & 0xFFFFFFFF
            if imm == 0xF8000000:
                sites.append((BASE + off, (w >> 12) & 0xF))
    for p in _pool_refs(rom, 0xF8000000):
        for a in range(max(BASE, p - 1024), p, 4):
            w = u32(rom, a)
            if (w & 0x0F7F0000) == 0x051F0000:
                imm = w & 0xFFF
                up = (w >> 23) & 1
                if a + 8 + (imm if up else -imm) == p:
                    sites.append((a, (w >> 12) & 0xF))
    return sorted(set(sites))


def _aliases_four(rom, addr, reg):
    """An in-place `add/orr rX,rX,#4` or a `ldr/str rX,[rX,#4]` on the flag base register."""
    w = u32(rom, addr)
    rd = (w >> 12) & 0xF
    rn = (w >> 16) & 0xF
    if (w & 0x0FE000FF) in (0x02800004, 0x03800004) and rd == reg and rn == reg:
        return True
    # Single data transfer, immediate offset, P=1 U=1 W=0, offset 4, same base register.
    if ((w & 0x0E000000) == 0x04000000 and (w & 0x01200000) == 0x01000000 and
            (w & 0x00800000) and rn == reg and (w & 0xFFF) == 4):
        return True
    return False


def l12_flag_not_enumerated(rom):
    hits = [BASE + o for o in range(0, len(rom) - 3, 4)
            if struct.unpack_from("<I", rom, o)[0] == 0xF8000004]
    alias = []
    end = BASE + len(rom)
    for site, reg in _flag_base_sites(rom):
        for a in range(site + 4, min(site + 4 * 12, end - 3), 4):
            if _aliases_four(rom, a, reg):
                alias.append((site, a))
    ok = not hits and not alias
    return ok, "no literal 0xF8000004 and no in-place 0xF8000000+4 alias; the flag is only built by the two routines"


def l13_copy_entry(rom):
    ok = (u32(rom, 0xFF810408) == 0xE92D4070 and
          u32(rom, 0xFF81040C) == 0xE3A05481 and   # mov r5,#0x81000000
          u32(rom, 0xFF810410) == 0xE1A05445 and   # asr r5,r5,#8  -> 0x00810000
          u32(rom, 0xFF810438) == 0x1A000005 and   # bne (header check failed)
          u32(rom, 0xFF810480) == 0x79706F43 and   # "Copy" (Copyright banner)
          u32(rom, 0xFF810470) == 0xE1A0E00F and   # mov lr,pc
          u32(rom, 0xFF810474) == 0xE1A0F004)      # mov pc,r4
    unique = sum(1 for o in range(0, len(rom) - 3, 4)
                 if struct.unpack_from("<I", rom, o)[0] == 0xE3A05481) == 1
    ok = ok and unique
    return ok, "boot dispatcher 0xFF810408 selects 0xFF810004 or 0x00810000 from a header check"


CHECKS = (
    ("L1 cold entry", l1_cold_entry),
    ("L2 kernel init", l2_kernel_init),
    ("L3 usrRoot tail", l3_usrroot_tail),
    ("L4 heap before task", l4_heap_before_task),
    ("L5 first task create", l5_first_task_create),
    ("L6 Startup entry", l6_startup_entry),
    ("L7 Startup body", l7_startup_body),
    ("L8 no shell task", l8_no_shell),
    ("L9 CP15 set", l9_cp15),
    ("L10 branch range", l10_branch_range),
    ("L11 flag writers", l11_flag_writers),
    ("L12 flag not enumerated", l12_flag_not_enumerated),
    ("L13 copy entry", l13_copy_entry),
)


def run_all(rom):
    return {name: fn(rom) for name, fn in CHECKS}


def put32(buf, addr, word):
    struct.pack_into("<I", buf, addr - BASE, word)


# --- negative controls ----------------------------------------------------

def ctrl_create_target(rom):
    # 0xFF811328: bl 0xFFB171C0 -> bl 0xFFB171C4
    put32(rom, 0xFF811328, u32(rom, 0xFF811328) + 1)


def ctrl_task_name(rom):
    rom[0xFF810F50 - BASE] = ord("X")


def ctrl_heap(rom):
    put32(rom, 0xFF8112EC, 0xE3A00601)  # mov r0,#0x100000


def ctrl_shell_string(rom):
    rom.extend(b"tShell\0\0")


def ctrl_c9_word(rom):
    rom.extend(struct.pack("<I", 0xEE090F10))


def ctrl_flash_base(rom):
    put32(rom, 0xFF810FB4, 0xE3A0033D)  # mov r0,#0xF7FFFFFE


def ctrl_extra_flag_writer(rom):
    rom.extend(struct.pack("<I", 0xE3A0624F))  # mov r6,#0xF0000004


def ctrl_kernel_literal(rom):
    put32(rom, 0xFF810C60, 0xFF810A14)


def ctrl_entry_word(rom):
    put32(rom, 0xFF810F9C, 0xE52DE008)


def ctrl_copy_window(rom):
    put32(rom, 0xFF810410, 0xE1A05446)  # asr r5,r5,#9 -> 0x00408000


def ctrl_flag_alias(rom):
    # mov r0,#0xF8000000; add r0,r0,#4  (the flag via the flash base)
    rom.extend(struct.pack("<II", 0xE3A004F8, 0xE2800004))


def ctrl_flag_alias_load(rom):
    # mov r0,#0xF8000000; ldr r0,[r0,#4]
    rom.extend(struct.pack("<II", 0xE3A004F8, 0xE5900004))


CONTROLS = (
    ("create-target", ctrl_create_target, "L5 first task create"),
    ("task-name", ctrl_task_name, "L6 Startup entry"),
    ("heap-base", ctrl_heap, "L4 heap before task"),
    ("shell-string", ctrl_shell_string, "L8 no shell task"),
    ("c9-word", ctrl_c9_word, "L9 CP15 set"),
    ("flash-base", ctrl_flash_base, "L7 Startup body"),
    ("extra-flag-writer", ctrl_extra_flag_writer, "L11 flag writers"),
    ("kernel-literal", ctrl_kernel_literal, "L2 kernel init"),
    ("entry-word", ctrl_entry_word, "L6 Startup entry"),
    ("copy-window", ctrl_copy_window, "L13 copy entry"),
    ("flag-alias", ctrl_flag_alias, "L12 flag not enumerated"),
    ("flag-alias-load", ctrl_flag_alias_load, "L12 flag not enumerated"),
)


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_ROM
    if not os.path.exists(path):
        if len(sys.argv) > 1:
            print("FAIL: %s not found" % path)
            return 2
        print("SKIP: %s not present (git-ignored); loader checks skipped." % path)
        return 0
    rom = open(path, "rb").read()
    failures = []
    results = run_all(rom)
    for name, (ok, detail) in results.items():
        print("%s %-26s %s" % ("PASS" if ok else "FAIL", name, detail))
        if not ok:
            failures.append(name)
    print("positive: %s" % ("PASS" if not failures else "FAIL"))

    for cname, mutate, target in CONTROLS:
        buf = bytearray(rom)
        mutate(buf)
        res = run_all(bytes(buf))
        tripped = [n for n, (ok, _) in res.items() if not ok]
        if tripped == [target]:
            print("control %-18s rejected (trips %s)" % (cname, target))
        else:
            print("control %-18s NOT isolated (trips %s, expected [%s])"
                  % (cname, tripped, target))
            failures.append("control:" + cname)

    # Pure-logic control for the branch-range helper: the wrap is real, and the
    # far side of the 32-bit space must stay unreachable.
    if reaches_bl(0xFF811328, 0x00800000) and not reaches_bl(0xFF811328, 0x02000000):
        print("control branch-range       rejected (wrap reachable; 0x02000000 unreachable)")
    else:
        print("control branch-range       NOT isolated")
        failures.append("control:branch-range")

    print("RESULT: %s" % ("PASS" if not failures else "FAIL"))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
