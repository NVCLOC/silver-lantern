"""Re-check the [RE] facts behind docs/FIRMWARE_RECOVERY_ASSESSMENT.md (R1-R8) and
docs/RECOVERY_ARCHITECTURE.md (R9-R14) on Canon's decrypted 30D FIRs.

Usage: python3 tools/recovery_check.py [30d00106 decrypted [30d00105 decrypted ...]]
       (default: artifacts/recovery/30d106.dec)
Flasher facts are checked on every input; main-firmware facts (R10 main, R13) only on 1.0.6,
whose build addresses they use. Exit 0 only if every fact holds on every input AND every
negative control (a mutant of the first input) is rejected. Read-only; Canon images are never
committed (see .gitignore).
"""
import os, struct, sys
from cf_startup_check import ROM_BASE, asm, bl_callers, in_order

FL_BASE = 0x800000  # flasher address = decrypted-FIR file offset (code starts at 0x30)
BLOCK_RMW = 0x8022A8  # flasher: write one word by copy block -> erase block -> program block


def items(fir):
    doff = struct.unpack_from("<I", fir, 0x28)[0]
    n = struct.unpack_from("<I", fir, doff + 4)[0]
    out = []
    for i in range(n):
        b = doff + 0x18 + i * 0x28
        out.append((struct.unpack_from("<I", fir, b)[0],
                    fir[b + 12:b + 0x28].split(b"\0")[0].decode()))
    return out


def check(fir):
    fails = []
    def need(ok, what):
        if not ok:
            fails.append(what)
    fl = fir[:struct.unpack_from("<I", fir, 0x28)[0]]
    w = lambda a: struct.unpack_from("<I", fl, a - FL_BASE)[0]

    # R1: update marker. {0x61,2} to the MPU and an untimed wait, then word 0xF8000000 := ~0,
    # then the item driver 0x8042C8; only on success is the marker cleared to 0.
    need(in_order(asm(fl, FL_BASE, 0x806330, 36), [
        "mov r0, #0x61", "mov r1, #1", "mov r2, #2", "bl #0x8b9b84",
        "mov r1, #0", "bl #0x8c16ac",
        "mov r0, #0xf8000000", "mvn r1, #0", f"bl #{BLOCK_RMW:#x}",
        "bl #0x8042c8", "and r3, r2, #1", "cmp r3, #0", "beq #0x806388",
        "bl #0x805408", "b #0x806398",                       # error: dialog, marker left armed
        "mov r0, #0xf8000000", "mov r1, #0", f"bl #{BLOCK_RMW:#x}",
        "mov r2, #3", "bl #0x8b9b84"]), "R1 marker armed before writes, cleared after success")

    # R2: the marker write is a whole-block read-modify-erase-program (same shape as EnableBootDisk).
    need(in_order(asm(fl, FL_BASE, BLOCK_RMW, 76), [
        "bl #0x8cd080", "bl #0x8ccf50",                      # find the block holding the address
        "bl #0x8d2ab4",                                      # allocate block-sized buffer
        "bl #0x8f4778",                                      # copy block into it
        "str r2, [r3]",                                      # set the word in the copy
        "bl #0x8ccde0",                                      # erase whole block
        "bl #0x8cccdc"]), "R2 marker write is block RMW")
    need("bl #0x8ccde0" in asm(fl, FL_BASE, 0x802A70, 1), "R2 0x8CCDE0 is the bootloader-sector erase")

    # R3: item-type dispatch (jump table after 'cmp r2, #0xc' at 0x804454).
    need(asm(fl, FL_BASE, 0x804454, 1) == ["cmp r2, #0xc"], "R3 dispatch bound")
    table = [w(0x804460 + 4 * k) for k in range(13)]
    handler = {3: 0x802C08, 4: 0x802DBC, 5: 0x8029D4, 8: 0x802E74}  # main fw, resource, boot, bind
    for t, fn in handler.items():
        need(f"bl #{fn:#x}" in asm(fl, FL_BASE, table[t], 40), f"R3 type {t} -> {fn:#x}")
    for t in (9, 10, 11, 12):                                # MPU ROM / LPU ROM / EEPROM / patch
        imm = f"#{t}" if t < 10 else f"#{t:#x}"              # capstone prints < 10 in decimal
        need(in_order(asm(fl, FL_BASE, table[t], 22), [f"mov r0, {imm}", "bl #0x8030e4"]),
             f"R3 type {t} -> intercom writer")
    need(all(table[t] == 0x8047D0 for t in (0, 1, 2, 6, 7)), "R3 types 0-2,6,7 are no-ops")
    need(in_order(asm(fl, FL_BASE, 0x8030E4, 80), ["mov r3, #0xc6", "mov r3, #0xc6",
                                                   "mov r3, #0xc8", "mov r3, #0xcb"]),
         "R3 0x8030E4 sends MPU/LPU ROM (0xC6) and EEPROM (0xCB) classes")

    # R4: bootloader is rewritten only by type 5, and only if its digest differs (8 x 8 KB).
    need(in_order(asm(fl, FL_BASE, 0x8029D4, 40), [
        "mov r1, #0xf8000000", "add r1, r1, #0x7f0000", "mov r2, #0x10000", "bl #0x801d28",
        "bl #0x801d28", "bl #0x8f464c", "beq #0x802a40", "mov r0, #1"]), "R4 bootloader skip-if-same")

    # R5: bind resource is 3 x 64 KB from 0xF85F0000.
    need(in_order(asm(fl, FL_BASE, 0x802E94, 8),
                  ["mov r3, #0xf8000000", "add r3, r3, #0x5f0000", "cmp r3, #2"]), "R5 bind range")

    # R6: TakeSemaphore(sem, 0) arms no timer: the MPU-ack waits in R1 and 0x8013C8 never time out.
    need(in_order(asm(fl, FL_BASE, 0x8C1794, 2), ["cmp r8, #0", "beq #0x8c17b8"]), "R6 no timeout")
    need(in_order(asm(fl, FL_BASE, 0x8013AC, 8), ["mov r0, #0x61", "mov r2, #1", "bl #0x8b9b84",
                                                  "mov r1, #0", "bl #0x8c16ac"]), "R6 error-path wait")

    # R7: ROM-manager regions (per-body data, not carried by the FIR).
    regions = {0x8D11B4: "#0x4000", 0x8D11CC: "#0x630000", 0x8D11F4: "#0x8000",
               0x8D120C: "#0x650000"}
    for a, imm in regions.items():
        need(asm(fl, FL_BASE, a, 2) == ["mov r0, #0xf8000000", f"add r0, r0, {imm}"], f"R7 {a:#x}")

    # R8: the 1.0.6 FIR carries only types 8 (bind), 3 (main fw) and 4 (resources):
    # no bootloader (5) and no MPU/LPU/EEPROM/patch (9-12) item.
    types = [t for t, _ in items(fir)]
    need(sorted(set(types)) == [3, 4, 8], f"R8 item types {sorted(set(types))}")
    need(types.count(3) == 1 and types.count(8) == 1, "R8 one main fw, one bind item")

    # R9: erase-block geometry. Flasher and main firmware each install one flash device at
    # 0xF8000000 with a static sector table (loop bounds 7, 0x85, 0x8d: 8 x 8 KB, 126 x 64 KB,
    # 8 x 8 KB), and the block lookups used by the marker RMW walk the list it is registered on.
    rom = item_data(fir, "MAIN_FIRMWARE")
    for name, img, base, call, inst in (("flasher", fl, FL_BASE, 0x801178, 0x8D2928),
                                        ("main", rom, ROM_BASE, 0xFF810FB4, 0xFFB28A5C)):
        need(asm(img, base, call, 2) == ["mov r0, #0xf8000000", f"bl #{inst:#x}"],
             f"R9 {name} installs the flash at 0xF8000000")
        need(in_order(asm(img, base, inst, 0x40), SECTOR_LOOP), f"R9 {name} sector table")
    root = pool(fl, 0x8CCB14, 4)                             # register device
    need(root == {0x4838} and 0x4838 in pool(fl, 0x8CCF50, 0x22) and 0x4838 in pool(fl, 0x8CD080, 0x14),
         "R9 block lookups walk the registered device list")
    s0 = sector(0xF8000004)
    need(s0 == (0xF8000000, 0x2000) and sector(0xF8002000) != s0, "R9 marker/flag sector is 8 KB, "
         "without the board adjustment data")
    need(sector(0xF87F0000) == (0xF87F0000, 0x2000), "R9 bootloader in 8 KB top sectors (R4)")

    # R10: the ROM manager has two stores, each a pair of banks (getters evaluated from code):
    # UserSetting (*0x111AC) at the bottom, ProductParameter (*0x111B0) at the top.
    seq = ["bl #0x8d11b4", "bl #0x8d11c0", "bl #0x8d11f4", "bl #0x8d1200", "bl #0x8cf6f8",
           "bl #0x8d11cc", "bl #0x8d11d8", "bl #0x8d120c", "bl #0x8d1218", "bl #0x8cf6f8"]
    need(in_order(asm(fl, FL_BASE, 0x8D00D4, 0x40), seq), "R10 store setup order")
    lits = pool(fl, 0x8D00D4, 0x40)
    name = lambda a: fl[a - FL_BASE:a - FL_BASE + 80].split(b"\0")[0]
    need({0x111AC, 0x111B0, 0x8D0058, 0x8D0094} <= lits and b"UserSetting" in name(0x8D0058)
         and b"ProductParameter" in name(0x8D0094), "R10 store names")
    g = lambda a: getter(fl, a)
    user = [(g(0x8D11B4), g(0x8D11C0) + 1), (g(0x8D11F4), g(0x8D1200) + 1)]
    prod = [(g(0x8D11CC), g(0x8D11D8) + 1), (g(0x8D120C), g(0x8D1218) + 1)]
    need(user == [(0xF8004000, 0xF8008000), (0xF8008000, 0xF8010000)], f"R10 UserSetting {user}")
    need(prod == [(0xF8630000, 0xF8650000), (0xF8650000, 0xF87F0000)], f"R10 ProductParameter {prod}")
    need(all(sector(lo) != s0 and sector(lo) != sector(0xF8002000) for lo, _ in user),
         "R10 UserSetting outside the marker and board-adjustment sectors")

    # R11: a type-4 item (WriteResource) is written into the ProductParameter store, not UserSetting.
    need("bl #0x8cd0f8" in asm(fl, FL_BASE, 0x802DBC, 0x1c) and
         asm(fl, FL_BASE, 0x8CD0F8, 3)[2] == "b #0x8d0968", "R11 type 4 -> 0x8D0968")
    body = pool(fl, 0x8D0968, 0x34)
    need(0x111B0 in body and 0x111AC not in body and
         "bl #0x8cf7e8" in asm(fl, FL_BASE, 0x8D0968, 0x34), "R11 0x8D0968 writes ProductParameter")

    # R12-R15 come from integration/lj92-reconcile (there R9, R12-R14).
    v106 = fir[0x10:0x20].split(bytes(1))[0] == b"1.0.6"  # main-fw addresses: 1.0.6 build

    # R12: the flasher gates on the FIR data checksum (~byte sum) before anything else; a bad sum
    # sends {0x61,1}, waits, and returns before the marker or any item is touched.
    need(in_order(asm(fl, FL_BASE, 0x801624, 90), [
        "bl #0x801c68", "cmp r2, r3", "beq #0x801734", "mov r0, #1", "mov r0, #0"]),
        "R12 data checksum compared")
    need(in_order(asm(fl, FL_BASE, 0x801C68, 40), [
        "ldrb r2, [r3]", "add r2, r3, r2", "rsb r3, r2, #0xff000000"]), "R12 checksum is ~bytesum")
    need(in_order(asm(fl, FL_BASE, 0x8012B4, 20), [
        "bl #0x801624", "and r3, r2, #1", "cmp r3, #0", "beq #0x8013d4"]), "R12 gate at start")
    need(in_order(asm(fl, FL_BASE, 0x8013AC, 10), [
        "mov r0, #0x61", "mov r1, #1", "mov r2, #1", "bl #0x8b9b84", "bl #0x8c16ac",
        "mov r0, #1"]), "R12 bad file -> {0x61,1}, return")

    # R13: the main-firmware handler ignores erase and program status and always returns 0, so
    # a failed or partial write still reaches the marker clear in R1. There is no read-back.
    need(asm(fl, FL_BASE, 0x802C50, 2) == ["bl #0x8ccde0", "ldr r3, [fp, #-0x1c]"], "R13 erase")
    need(asm(fl, FL_BASE, 0x802D24, 2) == ["bl #0x8cccdc", "ldr r3, [fp, #-0x1c]"], "R13 prog")
    need(asm(fl, FL_BASE, 0x802D84, 3) == ["ldr r0, [fp, #-0x24]", "bl #0x8c2ca0", "mov r0, #0"],
         "R13 returns 0")

    # R14: in the main firmware, only these call sites erase flash: EnableBootDisk/DisableBootDisk
    # (word 0xF8000004), board adjustment (0xF8002000) and the ROM manager. None writes the marker.
    # Direct BLs only; an indirect call through a pointer would not be seen.
    need(not v106 or bl_callers(rom, ROM_BASE, 0xFFB221D8) == [
        0xFF937470, 0xFF937554, 0xFFB0CE70, 0xFFB0CFA0, 0xFFB230C8, 0xFFB23130, 0xFFB2433C,
        0xFFB24F10, 0xFFB24F68], "R14 main fw erase call sites")

    # R15: the session-start case sends {0x61,1} and waits untimed, then shows the dialog and
    # compares the FIR ModelID with the body's before the R1 write path.
    need(in_order(asm(fl, FL_BASE, 0x806290, 40), [
        "mov r0, #0x61", "mov r1, #1", "mov r2, #1", "bl #0x8b9b84", "bl #0x8c16ac",
        "bl #0x804f4c", "bl #0x802060", "bl #0x8020b8", "cmp r3, r2", "bl #0x805408"]),
        "R15 {0x61,1} then ModelID check")
    return fails


ROM_BASE = 0xFF810000
SECTOR_LOOP = ["mov r0, #0x2000", "cmp r1, #7", "add r3, r3, #0x2000", "cmp r1, #0x85",
               "mov ip, #0x10000", "add r3, r3, #0x10000", "cmp r1, #0x8d", "mov ip, #0x2000",
               "add r3, r3, #0x2000", "mov r3, #0xff00"]
# The table SECTOR_LOOP builds (R9): 8 x 8 KB, 126 x 64 KB, 8 x 8 KB from 0xF8000000.
SECTORS = ([(0xF8000000 + k * 0x2000, 0x2000) for k in range(8)] +
           [(0xF8010000 + k * 0x10000, 0x10000) for k in range(126)] +
           [(0xF87F0000 + k * 0x2000, 0x2000) for k in range(8)])


def sector(addr):
    return next((s for s in SECTORS if s[0] <= addr < s[0] + s[1]), None)


def item_span(fir, want):
    """(file offset, size) of a named item; directory offsets are relative to the directory."""
    doff = struct.unpack_from("<I", fir, 0x28)[0]
    for i in range(struct.unpack_from("<I", fir, doff + 4)[0]):
        b = doff + 0x18 + i * 0x28
        _, off, size = struct.unpack_from("<III", fir, b)
        if fir[b + 12:b + 0x28].split(b"\0")[0].decode() == want:
            return doff + off, size
    raise KeyError(want)


def item_data(fir, want):
    off, size = item_span(fir, want)
    return fir[off:off + size]


def pool(img, addr, n):
    """Literal-pool words loaded by 'ldr rX, [pc, #k]' in the first n instructions at addr."""
    out = set()
    for k, ln in enumerate(asm(img, FL_BASE, addr, n)):
        if ln.startswith("ldr") and "[pc, #" in ln:
            a = addr + 4 * k + 8 + int(ln.rsplit("#", 1)[1].rstrip("]"), 0)
            out.add(struct.unpack_from("<I", img, a - FL_BASE)[0])
    return out


def getter(img, addr):
    """Return value of a ROM-manager getter: mov/mvn r0, #a; [add/sub r0, r0, #b]; mov pc, lr."""
    v = None
    for ln in asm(img, FL_BASE, addr, 3):
        if ln == "mov pc, lr":
            return v
        op, imm = ln.split()[0], int(ln.rsplit("#", 1)[1], 0)
        v = {"mov": lambda: imm, "mvn": lambda: ~imm & 0xFFFFFFFF,
             "add": lambda: (v + imm) & 0xFFFFFFFF, "sub": lambda: (v - imm) & 0xFFFFFFFF}[op]()
    return None


def main_fw(fir):
    doff = struct.unpack_from("<I", fir, 0x28)[0]
    for i in range(struct.unpack_from("<I", fir, doff + 4)[0]):
        t, o, sz = struct.unpack_from("<3I", fir, doff + 0x18 + i * 0x28)
        if t == 3:
            return fir[doff + o:doff + o + sz]
    return b""


def integrity(fir):
    """The FIR's two checksums: header word 0x20 = ~bytesum of the file without 0x20..0x23;
    data word = ~bytesum of the data block (checked by the flasher, R12)."""
    m = 0xFFFFFFFF
    hdr = struct.unpack_from("<I", fir, 0x20)[0]
    doff = struct.unpack_from("<I", fir, 0x28)[0]
    crc, _, _, _, dsz, datasz = struct.unpack_from("<6I", fir, doff)
    end = doff + 4 + dsz + datasz + 0x14
    return [what for ok, what in (
        (hdr == ~(sum(fir) - sum(fir[0x20:0x24])) & m, "header checksum"),
        (crc == ~sum(fir[doff + 4:end]) & m, "data checksum"),
        (end == len(fir), "data block ends at end of file"))
        if not ok]


def patch(d, addr, word):
    b = bytearray(d)
    struct.pack_into("<I", b, addr - FL_BASE, word)
    return bytes(b)


def add_item(fir, t):
    b = bytearray(fir)
    doff = struct.unpack_from("<I", b, 0x28)[0]
    struct.pack_into("<I", b, doff + 0x18 + 11 * 0x28, t)  # retag the last item
    return bytes(b)


def bl_to(d, src, dst):
    return patch(d, src, 0xEB000000 | (((dst - src - 8) >> 2) & 0xFFFFFF))


def patch_rom(fir, addr, word):
    b = bytearray(fir)
    doff = struct.unpack_from("<I", b, 0x28)[0]
    struct.pack_into("<I", b, doff + struct.unpack_from("<I", b, doff + 0x18 + 0x28 + 4)[0]
                     + addr - ROM_BASE, word)  # item 1 is MAIN_FIRMWARE in 1.0.5/1.0.6 (R8)
    return bytes(b)


def main():
    """Args: one or more decrypted FIRs (default: 1.0.6). Facts must hold on each; the
    negative controls are mutants of the first. Prints whether the flashers are identical."""
    here = os.path.dirname(os.path.abspath(__file__))
    srcs = sys.argv[1:] or [os.path.join(here, "..", "artifacts", "recovery", "30d106.dec")]
    firs = [open(s, "rb").read() for s in srcs]
    fails = []
    for s, f in zip(srcs, firs):
        r = check(f) + integrity(f)
        fails += r
        print(f"positive [{os.path.basename(s)} {f[0x10:0x20].split(bytes(1))[0].decode()}]:",
              "PASS" if not r else f"FAIL {r}")
    for s, f in zip(srcs[1:], firs[1:]):
        same = f[:struct.unpack_from("<I", f, 0x28)[0]][0x30:] == \
            firs[0][:struct.unpack_from("<I", firs[0], 0x28)[0]][0x30:]
        print(f"flasher of {os.path.basename(s)} identical to {os.path.basename(srcs[0])}:", same)
    fir = firs[0]

    NOP = 0xE1A00000
    MAIN_OFF = item_span(fir, "MAIN_FIRMWARE")[0]
    flip = bytearray(fir)
    flip[-1] ^= 1
    bad = int(not integrity(bytes(flip)))
    print("negative [one data byte flipped -> checksums]:", "NOT REJECTED" if bad else "rejected")
    mutants = {  # each must make check() fail
        "marker clear removed": patch(fir, 0x806390, NOP),
        "marker armed after driver": patch(fir, 0x806360, NOP),
        "RMW erase skipped": patch(fir, 0x802398, NOP),
        "type 5 routed to no-op": patch(fir, 0x804474, 0x8047D0),
        "bootloader written even if same": patch(fir, 0x802A34, NOP),
        "MPU-ack wait gets a timeout": patch(fir, 0x8C1794, 0xE3580001),
        "FIR carries a bootloader item": add_item(fir, 5),
        "FIR carries an MPU ROM item": add_item(fir, 10),
        "bottom sectors 64 KB": patch(fir, 0x8D294C, 0xE3A00801),
        "main fw installs flash elsewhere": patch(fir, MAIN_OFF + 0xFF810FB4 - ROM_BASE + FL_BASE,
                                                  0xE3A0020F),
        "block lookup on another list": patch(fir, 0x8CCFD0, 0x4840),
        "UserSetting starts in sector 0": patch(fir, 0x8D11B8, 0xE2800000),
        "type 4 writes UserSetting": patch(fir, 0x8D0A3C, 0x111AC),
        "data checksum not compared": patch(fir, 0x801718, NOP),
        "bad file falls through to the update": patch(fir, 0x8013CC, NOP),
        "first sector table run is 16 x 8 KB": patch(fir, 0x8D295C, 0xE351000F),
        "main fw sector table differs": patch_rom(fir, 0xFFB28A90, 0xE351000F),
        "resources go to UserSetting": patch(fir, 0x8D0A3C, 0x111AC),
        "stores built from swapped regions": bl_to(fir, 0x8D0140, 0x8D11B4),
        "main fw write checks program status": patch(fir, 0x802D28, 0xE3500000),
        "main fw erases flash from a new site":  # retarget an unrelated BL at 0xFF810FBC
            patch_rom(fir, 0xFF810FBC, 0xEB000000 | ((0xFFB221D8 - 0xFF810FC4) >> 2 & 0xFFFFFF)),
        "session starts with {0x61,2}": patch(fir, 0x806298, 0xE3A02002),
    }
    for name, img in mutants.items():
        caught = bool(check(img))
        bad += not caught
        print(f"negative [{name}]:", "rejected" if caught else "NOT REJECTED")
    sys.exit(1 if fails or bad else 0)


if __name__ == "__main__":
    main()
