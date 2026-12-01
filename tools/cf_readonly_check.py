"""Re-check the [RE] facts behind docs/CF_READONLY_ACCESS.md on the 30D 1.0.6 images.

Usage: python3 tools/cf_readonly_check.py [dir with item1_MAIN_FIRMWARE.bin + flasher.bin]
Exit 0 only if every fact holds on the real images AND every negative control (a mutated
image) is rejected. Read-only; Canon images are never committed (see .gitignore).
"""
import os, struct, sys
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM

ROM_BASE, FL_BASE = 0xFF810000, 0x800030  # flasher.bin starts at FIR offset 0x30
MD = Cs(CS_ARCH_ARM, CS_MODE_ARM)
# CF windows and registers the ROM ATA driver uses: 4 KB windows from its table at 0xFFACEE8C,
# controller registers 0xC0608xxx. (0xC06x300y words seen in both images are GT-conditional
# ARM instructions in GUI code, not addresses, and fall in the gaps.)
CF_RANGES = ((0xC0600000, 0xC0601000), (0xC0602000, 0xC0603000), (0xC0604000, 0xC0605000),
             (0xC0606000, 0xC0607000), (0xC0608000, 0xC0609000))


def in_cf(v):
    return any(lo <= v < hi for lo, hi in CF_RANGES)

# ROM function -> flasher address it must match (masked signature), or None = must be absent.
IOLIB = {0xFFB4715C: 0x8EEECC,  # open
         0xFFB4716C: 0x8EEEDC,  # creat
         0xFFB46CD4: 0x8EEA44,  # read
         0xFFB46DC8: 0x8EEB38,  # close
         0xFFB46C50: 0x8EE9C0,  # ioctl
         0xFFB46B90: 0x8EE900,  # lseek
         0xFFB46334: 0x8EE0A4,  # iosDevAdd
         0xFFB464F0: 0x8EE260}  # iosDrvInstall
ROM_ONLY = (0xFFAD2B84,  # catFsInit -> iosDrvInstall
            0xFFAD2DCC,  # catFsDevCreate -> iosDevAdd
            0xFFAD36F0, 0xFFAD469C, 0xFFAD4DB8,  # catFs open / read / ioctl handlers
            0xFFACDB8C,  # cacheLRU6DevCreate + catFs mount
            0xFFAC9568,  # ataReset
            0xFFACB9C4)  # CF controller timing setup (0xC0608040/44)
ROM_ONLY_STRINGS = (b"catFs", b"cacheLRU6DevCreate", b"ataDevCreate", b"[FSU]", b"tCsMgrd",
                    b"FAT32", b"FIO_OpenFile")


def word(d, base, a):
    return struct.unpack_from("<I", d, a - base)[0]


def asm(d, base, addr, n):
    o = addr - base
    return [f"{i.mnemonic} {i.op_str}" for i in MD.disasm(d[o:o + 4 * n], addr)]


def in_order(lines, wanted):
    i = 0
    for ln in lines:
        if i < len(wanted) and ln == wanted[i]:
            i += 1
    return i == len(wanted)


def branch_callers(d, base, target):
    """B/BL (any condition) whose target is `target`; tail calls count."""
    out = []
    for o in range(0, len(d) - 3, 4):
        w = struct.unpack_from("<I", d, o)[0]
        if (w & 0x0E000000) == 0x0A000000 and w >> 28 != 0xF:
            off = w & 0xFFFFFF
            off -= (off & 0x800000) << 1
            if base + o + 8 + off * 4 == target:
                out.append(base + o)
    return out


def literal_refs(d, base, value):
    return [base + o for o in range(0, len(d) - 3, 4) if struct.unpack_from("<I", d, o)[0] == value]


def masked_sig(d, base, a, n=10):
    """First n words; branch words are wildcards because their targets differ per image."""
    return [None if (w & 0x0E000000) == 0x0A000000 else w
            for w in struct.unpack_from(f"<{n}I", d, a - base)]


def sig_hits(sig, d, base):
    anchor = next(i for i, s in enumerate(sig) if s is not None)
    key, hits, o = struct.pack("<I", sig[anchor]), [], d.find(struct.pack("<I", sig[anchor]))
    while o != -1:
        s0 = o - 4 * anchor
        if s0 >= 0 and s0 % 4 == 0 and s0 + 4 * len(sig) <= len(d) and all(
                s is None or struct.unpack_from("<I", d, s0 + 4 * i)[0] == s for i, s in enumerate(sig)):
            hits.append(base + s0)
        o = d.find(key, o + 1)
    return hits


def cf_constants(d, base):
    """Literal words, plus mov/mvn-immediate (+ up to 3 add/orr/sub-imm on the same reg), in the CF block."""
    def imm(w):
        r = ((w >> 8) & 0xF) * 2
        v = w & 0xFF
        return ((v >> r) | (v << (32 - r))) & 0xFFFFFFFF
    out = []
    n = len(d) // 4
    ws = struct.unpack_from(f"<{n}I", d)
    for k, w in enumerate(ws):
        if in_cf(w):
            out.append(base + 4 * k)
        if (w & 0x0FE00000) not in (0x03A00000, 0x03E00000):   # mov/mvn #imm
            continue
        rd, v = (w >> 12) & 0xF, imm(w)
        if (w & 0x0FE00000) == 0x03E00000:
            v = ~v & 0xFFFFFFFF
        vals = [v]
        for w2 in ws[k + 1:k + 4]:
            op = (w2 >> 21) & 0xF
            if (w2 & 0x0E000000) == 0x02000000 and op in (2, 4, 12) and \
                    (w2 >> 12) & 0xF == rd and (w2 >> 16) & 0xF == rd:
                v = {2: v - imm(w2), 4: v + imm(w2), 12: v | imm(w2)}[op] & 0xFFFFFFFF
                vals.append(v)
        if any(in_cf(x) for x in vals):
            out.append(base + 4 * k)
    return out


def check(rom, fl):
    fails = []
    def need(ok, what):
        if not ok:
            fails.append(what)

    # C1: the flasher links VxWorks ioLib (open/creat/read/close/ioctl/lseek, iosDevAdd/iosDrvInstall).
    for r, f in IOLIB.items():
        need(f in sig_hits(masked_sig(rom, ROM_BASE, r, 6 if r in (0xFFB4715C, 0xFFB4716C) else 10),
                           fl, FL_BASE), f"C1 ioLib {hex(r)} not at flasher {hex(f)}")

    # C2: in the flasher the only driver installed is the tty driver, and the only devices added
    # are "/null" (iosInit) and "/tyCo/0" (ttyDevCreate). No function-pointer use of either.
    need(branch_callers(fl, FL_BASE, 0x8EE260) == [0x8E8118], "C2 iosDrvInstall callers != [ttyDrv]")
    need(sorted(branch_callers(fl, FL_BASE, 0x8EE0A4)) == [0x8E80C0, 0x8EE440], "C2 iosDevAdd callers")
    need(not literal_refs(fl, FL_BASE, 0x8EE260) and not literal_refs(fl, FL_BASE, 0x8EE0A4),
         "C2 iosDrvInstall/iosDevAdd taken by pointer")
    need(fl[0x801020 - FL_BASE:0x801026 - FL_BASE] == b"/null\0", "C2 iosInit device name")
    need(in_order(asm(fl, FL_BASE, 0x80103C, 4), ["mov r0, #0x14", "mov r1, #0x32", "ldr r2, [pc, #0xc]",
                                                   "bl #0x8ee330"]), "C2 iosInit(20, 50, \"/null\")")

    # C3: the main firmware installs catFs and adds the drive device named "%c:" ('A' + n).
    need(0xFFAD2D0C in branch_callers(rom, ROM_BASE, 0xFFB464F0), "C3 catFsInit -> iosDrvInstall")
    need(0xFFAD2F20 in branch_callers(rom, ROM_BASE, 0xFFB46334), "C3 catFsDevCreate -> iosDevAdd")
    need(in_order(asm(rom, ROM_BASE, 0xFFACB440, 9), ["add r2, r2, #0x41", "ldr r1, [pc, #0x1f4]",
                                                       "bl #0xffb493d8", "bl #0xffacdb8c"]), "C3 \"%c:\" mount")
    need(rom[0xFFACA9A4 - ROM_BASE:0xFFACA9A8 - ROM_BASE] == b"%c:\0", "C3 drive-name format string")

    # C4: none of the ROM's FS/CF driver code or markers is in the flasher (ROM = positive control).
    for r in ROM_ONLY:
        need(not sig_hits(masked_sig(rom, ROM_BASE, r), fl, FL_BASE), f"C4 {hex(r)} present in flasher")
        need(sig_hits(masked_sig(rom, ROM_BASE, r), rom, ROM_BASE) == [r], f"C4 {hex(r)} self-match")
    for s in ROM_ONLY_STRINGS:
        need(s in rom and s not in fl, f"C4 marker {s!r}")

    # C5: the flasher never names the CF controller block, as a literal or a mov/add-built constant.
    need(not cf_constants(fl, FL_BASE), "C5 CF controller address in flasher")
    need(len(cf_constants(rom, ROM_BASE)) >= 10, "C5 positive control: ROM CF constants")

    # C6: ROM FIO wrappers are thin VxWorks ioLib calls; the seek wrapper is lseek (FIOSEEK/FIOWHERE).
    need(in_order(asm(rom, ROM_BASE, 0xFFAAEBA4, 4), ["mov r2, #0x1a4", "b #0xffb4715c"]), "C6 FIO open")
    need(in_order(asm(rom, ROM_BASE, 0xFFAAEBDC, 3), ["b #0xffb46cd4"]), "C6 FIO read")
    need(in_order(asm(rom, ROM_BASE, 0xFFAAEBE8, 3), ["b #0xffb46b90"]), "C6 FIO seek")
    need(in_order(asm(rom, ROM_BASE, 0xFFAAEC00, 2), ["bl #0xffb46dc8"]), "C6 FIO close")
    need(in_order(asm(rom, ROM_BASE, 0xFFB46B90, 40), [
        "cmp r2, #1", "mov r1, #8", "bl #0xffb46c50",       # SEEK_CUR: FIOWHERE
        "mov r1, #8", "mov r1, #1", "bl #0xffb46c50",       # SEEK_END: FIOWHERE + FIONREAD
        "mov r1, #7", "bl #0xffb46c50"]), "C6 lseek -> ioctl FIOSEEK")

    # C7: ROM FS globals sit inside the flasher's .bss (0x5570..0x15510), so ROM FS code cannot
    # run under the flasher without overwriting flasher state.
    need(in_order(asm(fl, FL_BASE, 0x800F5C, 2), ["ldr r3, [pc, #0x28]", "ldr r2, [pc, #0x28]"]), "C7 bss asm")
    lo, hi = word(fl, FL_BASE, 0x800F90), word(fl, FL_BASE, 0x800F8C)
    need((lo, hi) == (0x5570, 0x15510), "C7 flasher .bss bounds")
    for at in (0xFFAD2D94, 0xFFAC9738):  # catFsInit driver-number slot, ataReset global
        need(lo <= word(rom, ROM_BASE, at) < hi, f"C7 ROM global via {hex(at)} outside flasher .bss")
    return fails


def patch(d, base, addr, word_):
    b = bytearray(d)
    struct.pack_into("<I", b, addr - base, word_)
    return bytes(b)


def bl(src, dst):
    return 0xEB000000 | (((dst - src - 8) >> 2) & 0xFFFFFF)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        here, "..", "artifacts", "recovered_scratchpad", "fw_dl", "30d106")
    rom = open(os.path.join(src, "item1_MAIN_FIRMWARE.bin"), "rb").read()
    fl = open(os.path.join(src, "flasher.bin"), "rb").read()

    fails = check(rom, fl)
    print("positive:", "PASS" if not fails else f"FAIL {fails}")

    end = FL_BASE + len(fl)
    mutants = {  # each must make check() fail
        "flasher installs a second driver": (rom, patch(fl, FL_BASE, 0x800030, bl(0x800030, 0x8EE260))),
        "CF register literal in flasher": (rom, fl + struct.pack("<I", 0xC0608040)),
        "CF register built by mov/add in flasher": (rom, fl + struct.pack("<2I", 0xE3A0020C, 0xE2800606)),
        "catFs marker in flasher": (rom, fl + b"catFsInit\0\0\0"),
        "ROM lseek without FIOSEEK": (patch(rom, ROM_BASE, 0xFFB46C24, 0xE1A00000), fl),
        "ROM FS global outside flasher .bss": (patch(rom, ROM_BASE, 0xFFAD2D94, 0x200000), fl),
    }
    assert end % 4 == 0
    bad = 0
    for name, (r, f) in mutants.items():
        caught = bool(check(r, f))
        bad += not caught
        print(f"negative [{name}]:", "rejected" if caught else "NOT REJECTED")
    sys.exit(1 if fails or bad else 0)


if __name__ == "__main__":
    main()
