"""Re-check the [RE] facts behind docs/FIRMWARE_RECOVERY_ASSESSMENT.md on Canon's 30D 1.0.6 FIR.

Usage: python3 tools/recovery_check.py [decrypted 30d00106.fir, e.g. artifacts/recovery/30d106.dec]
Exit 0 only if every fact holds on the real image AND every negative control (a mutated image)
is rejected. Read-only; Canon images are never committed (see .gitignore).
"""
import os, struct, sys
from cf_startup_check import asm, in_order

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
    return fails


def patch(d, addr, word):
    b = bytearray(d)
    struct.pack_into("<I", b, addr - FL_BASE, word)
    return bytes(b)


def add_item(fir, t):
    b = bytearray(fir)
    doff = struct.unpack_from("<I", b, 0x28)[0]
    struct.pack_into("<I", b, doff + 0x18 + 11 * 0x28, t)  # retag the last item
    return bytes(b)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "artifacts", "recovery",
                                                             "30d106.dec")
    fir = open(src, "rb").read()
    fails = check(fir)
    print("positive:", "PASS" if not fails else f"FAIL {fails}")

    NOP = 0xE1A00000
    mutants = {  # each must make check() fail
        "marker clear removed": patch(fir, 0x806390, NOP),
        "marker armed after driver": patch(fir, 0x806360, NOP),
        "RMW erase skipped": patch(fir, 0x802398, NOP),
        "type 5 routed to no-op": patch(fir, 0x804474, 0x8047D0),
        "bootloader written even if same": patch(fir, 0x802A34, NOP),
        "MPU-ack wait gets a timeout": patch(fir, 0x8C1794, 0xE3580001),
        "FIR carries a bootloader item": add_item(fir, 5),
        "FIR carries an MPU ROM item": add_item(fir, 10),
    }
    bad = 0
    for name, img in mutants.items():
        caught = bool(check(img))
        bad += not caught
        print(f"negative [{name}]:", "rejected" if caught else "NOT REJECTED")
    sys.exit(1 if fails or bad else 0)


if __name__ == "__main__":
    main()
