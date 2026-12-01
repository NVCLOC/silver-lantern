#!/usr/bin/env python3
"""transition_audit.py -- check 30D FIRs against the volatile-coexistence rules.

Method and evidence: docs/VOLATILE_COEXISTENCE.md. Two parts:

1. Facts. The firmware-update session protocol the rules rest on is re-derived from
   Canon's 1.0.6 main firmware and flasher on every run (P1..P8, [RE]). Each fact also
   runs against a mutated copy that must fail (negative controls).

2. Audit. Each FIR is decrypted and classified:
   * hosted: Canon's flasher, same size, with a few changed words (CFW, SL text, SL input);
   * replacement: our code in place of Canon's flasher (diagnostic, runtime, resident,
     isolation builds).
   Rules:
   S  session owner: Canon's flasher code that runs the MPU session (intercom driver,
      error-path handshake {0x61,1}, MPU command handler, TERMINATE -> COM_CMD_SHUT_DOWN)
      must be present and unmodified. A replacement payload fails S by construction.
   H  no handover: nothing may enter Canon's main-firmware boot. Canon's ICU code has no
      return from an update session except an MPU shutdown (P5, P7), and every transfer into
      the boot path so far failed on hardware. Replacement payloads are emulated from
      0x800030 until they reach the boot path; guest bytes of hosted builds are scanned for
      literals in it.
   F  no flash-space stores: no write to 0xF0000000+ (flash, ROM mirror). Emulated for
      replacement payloads; for hosted builds, no guest literal in that space.
   M  no MPU messages from SL: guest code neither branches to nor holds the address of
      Canon's intercom send or callback setters (0x8B9B84..0x8B9F44). The same channel
      programs the MPU ROM and EEPROM during an update (P10).
   C  caches off at boot entry: Canon's cold path from 0xFF810000 has no cache disable
      (P6), so a payload must not enter it with I/D cache or the protection unit enabled.

Usage:
  transition_audit.py <30d00106.fir> <30d00106 decrypted> <MAIN_FIRMWARE.bin> [FIR ...]
With no FIR arguments it runs the facts, the controls and the synthetic payload controls
only. Exit status is non-zero if any fact or control misbehaves; audit verdicts are
reported, not asserted, unless the FIR's sha256 is in EXPECTED. GPLv2. Part of Silver Lantern.
"""
import hashlib, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cfw_fir import LOAD, KS_PERIOD, u32, fsum, load

ROM_BASE = 0xFF810000
FL_BASE = 0x800030                       # flasher = FIR offset 0x30, run address [RE] CFW PoC §6
BOOT = (0xFF810000, 0xFF810C64)          # reset entry .. end of usrInit (cold + warm paths)
BOOT_ENTRIES = {0xFF810000, 0xFF810054, 0xFF81008C, 0xFF8100BC, 0xFF81017C, 0xFF810B6C}
USRINIT = 0xFF810B6C
CACHE_BITS = (1 << 12) | (1 << 2) | 1    # c1: I-cache, D-cache, protection unit
INTERCOM = (0x8B9B84, 0x8B9F44)          # flasher intercom send wrappers, setters, send 0x8B9EB8

# Flasher code that runs the MPU firmware-update session (flasher RAM addresses, [RE]).
SESSION = [
    (0x801314, 0x8013D4, "error path: intercom callbacks, message task, {0x61,1} handshake"),
    (0x801570, 0x801574, "literal: MPU command handler 0x805EBC"),
    (0x805C14, 0x805D7C, "TERMINATE/SHUT_DOWN posts (msg 5, msg 6)"),
    (0x805EBC, 0x805FBC, "MPU command handler (0x52, 0x5B, 0x5C, 0x61 ack)"),
    (0x806264, 0x80627C, "message-task jump table, types 0-5"),
    (0x8063CC, 0x8063F0, "case 5: COM_CMD_SHUT_DOWN ICU -> MPU"),
    (0x8B99B8, 0x8B9F44, "intercom dispatcher, init and send"),
]

# sha256 prefix -> (name, hardware outcome, expected failing rules); see the doc, §4.
EXPECTED = {
    "dfb5dc6f": ("diagnostic", "ran (lamp); battery pull to exit", "S"),
    "361de548": ("runtime DRAW=0", "menu after ~2 min, frozen; battery pull", "SH"),
    "e78b5619": ("runtime (card before DRAW=0)", "not recorded", "SH"),
    "c84367a3": ("runtime DRAW=1 (alt)", "not run", "SH"),
    "e6a382d8": ("resident cache-hook", "no lamp, no boot; battery pull", "SHFC"),
    "349bb475": ("isolation", "not run", "SH"),
    "92fdf14b": ("CFW PoC", "text shown", ""),
    "f8f7a27b": ("SL text", "text shown", ""),
    "3206788a": ("SL input key log", "keys read; ISR freezes (R-16)", ""),
    "84d85890": ("SL input task", "not run", ""),
    "d4c272eb": ("SL input task + stack", "dial and SET work, no freeze reported", ""),
}


# ---------------------------------------------------------------- decoding helpers
def word(img, base, a):
    return struct.unpack_from("<I", img, a - base)[0]


def branch_target(w, a):
    """Target of an ARM B/BL at a, else None."""
    if (w >> 28) == 0xF or ((w >> 25) & 7) != 5:
        return None
    off = w & 0xFFFFFF
    if off & 0x800000:
        off -= 1 << 24
    return a + 8 + off * 4


def ldr_literal(img, base, a):
    """(literal address, value) for `ldr rX, [pc, #+-imm]` at a, else None."""
    w = word(img, base, a)
    if (w >> 28) == 0xF or (w & 0x0F7F0000) != 0x051F0000:
        return None
    imm = w & 0xFFF
    la = a + 8 + (imm if w & (1 << 23) else -imm)
    if not base <= la <= base + len(img) - 4:
        return None
    return la, word(img, base, la)


def words(img, base):
    for o in range(0, len(img) - 3, 4):
        yield base + o, struct.unpack_from("<I", img, o)[0]


# ---------------------------------------------------------------- facts P1..P8
def facts(rom, fl):
    """[(id, ok, text)] for the session protocol, re-derived from the two images."""
    R = lambda a: word(rom, ROM_BASE, a)
    F = lambda a: word(fl, FL_BASE, a)
    out = []

    def fact(i, ok, text):
        out.append((i, bool(ok), text))

    # P1: StartFirmup (event proc handler 0xFF81E144) sends intercom {0x61, 0}.
    fact("P1", R(0xFF81E144) == 0xE3A00061 and R(0xFF81E148) == 0xE3A01001
         and R(0xFF81E14C) == 0xE3A02000 and branch_target(R(0xFF81E158), 0xFF81E158) == 0xFFA66A18
         and branch_target(R(0xFFA66A30), 0xFFA66A30) == 0xFFB08EF8,
         "main StartFirmup 0xFF81E144 -> send(0x61, 1 byte, 0) via 0xFFA66A18 -> 0xFFB08EF8")

    # P2: the MPU's 0x61 reply: MPU command table entry 0x61 -> 0xFF8244D0, which saves user
    # settings (0xFF820AE0, ends with send 0x75) and tail-calls SelfReset 0xFFB289A0.
    t61 = R(0xFF823E98 + 4 * (0x61 - 0x50))
    fact("P2", t61 == 0xFF8244D0
         and branch_target(R(0xFF8244E4), 0xFF8244E4) == 0xFF820AE0
         and branch_target(R(0xFF8244EC), 0xFF8244EC) == 0xFF94514C
         and branch_target(R(0xFF945154), 0xFF945154) == 0xFFB289A0
         and R(0xFF820E18) == 0xE3A00075 and branch_target(R(0xFF820E28), 0xFF820E28) == 0xFFA66A18,
         "MPU reply 0x61 -> 0xFF8244D0: save settings 0xFF820AE0 (sends 0x75), then SelfReset")

    # P3: SelfReset drives the watchdog block at 0xC0410000 (mov #0xC0000000; add #0x410000).
    fact("P3", R(0xFFB289C0) == 0xE3A05103 and R(0xFFB289C8) == 0xE2855841
         and R(0xFFB289CC) == 0xE3A03070 and R(0xFFB289D0) == 0xE5853000,
         "SelfReset 0xFFB289A0 writes 0x70 to the watchdog at 0xC0410000 (ICU reset)")

    # P4: the main firmware loads no literal in the bootloader region 0xFFFF0000+, so it does
    # not call the bootloader's FIR loader; the FIR is loaded after the reset. (Literal scan
    # only: a data-word scan for B/BL gives thousands of false hits.)
    boot_refs = [a for a, _ in words(rom, ROM_BASE)
                 if (lambda l: l and l[1] >= 0xFFFF0000)(ldr_literal(rom, ROM_BASE, a))]
    fact("P4", not boot_refs, "main firmware loads no literal in 0xFFFF0000+ (%d found)"
         % len(boot_refs))

    # P5: Canon's flasher error path sends {0x61, 1} and waits for the MPU's ack (*0x1C2C).
    lit = ldr_literal(fl, FL_BASE, 0x8013BC)
    fact("P5", F(0x8013AC) == 0xE3A00061 and F(0x8013B0) == 0xE3A01001 and F(0x8013B4) == 0xE3A02001
         and branch_target(F(0x8013B8), 0x8013B8) == 0x8B9B84
         and branch_target(F(0x8B9B9C), 0x8B9B9C) == 0x8B9EB8
         and lit and lit[1] == 0x1C2C and branch_target(F(0x8013C8), 0x8013C8) == 0x8C16AC
         and ldr_literal(fl, FL_BASE, 0x801324) == (0x801570, 0x805EBC)
         and branch_target(F(0x80132C), 0x80132C) == 0x8B9CB0,
         "flasher error path: registers MPU handler 0x805EBC, sends {0x61,1}, waits for the ack")

    # P6: MPU TERMINATE (0x5C) -> post msg 5 -> case 5 sends COM_CMD_SHUT_DOWN (0x52) to the MPU.
    tbl = lambda code: F(0x805EF0 + 4 * (code - 0x52))
    fact("P6", F(0x805EE0) == 0xE2432052 and F(0x805EE4) == 0xE352000F
         and tbl(0x5C) == 0x805F50 and branch_target(F(0x805F60), 0x805F60) == 0x805C14
         and F(0x805C58) == 0xE3A02005 and F(0x806278) == 0x8063CC
         and F(0x8063CC) == 0xE3A00052 and branch_target(F(0x8063D8), 0x8063D8) == 0x8B9B84,
         "flasher: MPU TERMINATE 0x5C -> msg 5 -> COM_CMD_SHUT_DOWN 0x52 (the session exit)")

    # P7: the flasher never refers to the main firmware's boot path: no return to Canon's app.
    back = [a for a, _ in words(fl, FL_BASE)
            if (lambda l: l and BOOT[0] <= l[1] < BOOT[1])(ldr_literal(fl, FL_BASE, a))]
    fact("P7", not back, "flasher loads no literal in 0xFF810000..0xFF810C64 (%d found)" % len(back))

    # P8: Canon's cold path 0xFF810000 -> 0xFF810054 -> 0xFF81008C -> .data copy -> usrInit,
    # with no cache/MPU disable; nothing branches to the warm-reset block 0xFF81017C.
    warm = [a for a, w in words(rom, ROM_BASE) if branch_target(w, a) == 0xFF81017C]
    warm += [a for a, w in words(rom, ROM_BASE) if w == 0xFF81017C]
    fact("P8", R(0xFF810000) == 0xE3A00002 and branch_target(R(0xFF810004), 0xFF810004) == 0xFF810054
         and R(0xFF810078) == 0xFF81008C and branch_target(R(0xFF8100B0), 0xFF8100B0) == USRINIT
         and not any((R(a) & 0x0F000F10) == 0x0E000F10 for a in range(0xFF810054, 0xFF8100B4, 4))
         and not warm,
         "cold path reaches usrInit with no CP15 op; 0xFF81017C has no caller (%d refs)" % len(warm))

    # P9 (emulated): Canon's own code, run: MPU TERMINATE reaches COM_CMD_SHUT_DOWN.
    posted, sent = exit_path(fl)
    fact("P9", posted == 5 and sent == (0x52, 0),
         "emulated: TERMINATE 0x5C -> handler posts msg %s -> message task sends %s"
         % (posted, "(0x%X, len %d)" % sent if sent else None))

    # P10: the same intercom programs the MPU/LPU ROM (class 0xC6) and EEPROM (0xCB) during an
    # update: a message SL might send is a potential persistent write, so SL sends none.
    fact("P10", F(0x80316C) == 0xE3A030C6 and F(0x8031C0) == 0xE3A030C6 and F(0x803214) == 0xE3A030CB
         and ldr_literal(fl, FL_BASE, 0x80318C)[1] == 0x803014
         and ldr_literal(fl, FL_BASE, 0x80322C)[1] == 0x80304C,
         "flasher WriteMpuRom/WriteLpuRom use intercom class 0xC6, WriteEepRom 0xCB")
    return out


def exit_path(fl):
    """Run Canon's MPU command handler 0x805EBC on TERMINATE (0x5C) and then the message
    task's dispatch (0x806250) of the message it posts. Kernel calls are stubbed; the intercom
    send is captured at 0x8B9EB8. -> (posted message type, (class, data length))."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn import arm_const as A
    mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    mu.ctl_set_cpu_model(A.UC_CPU_ARM_946)
    mu.mem_map(0, 0x100000)
    mu.mem_map(LOAD, (FL_BASE - LOAD + len(fl) + 0xFFFF) & ~0xFFFF)
    mu.mem_write(FL_BASE, bytes(fl))
    QUEUE, MSG, RET = 0x51000, 0x60000, 0x9F000
    mu.mem_write(0x1BDC, struct.pack("<I", QUEUE))          # message queue handle [RE] 0x80135C
    rec = {"post": None, "send": None}
    reg = lambda r: mu.reg_read(r)

    def stub(uc, addr, size, _):
        if addr == RET or addr == 0x806544:                  # handler return / end of case
            uc.emu_stop(); return
        if addr == 0x8C2C84:                                 # allocate message
            uc.reg_write(A.UC_ARM_REG_R0, MSG)
        elif addr == 0x8C0C4C:                               # post to queue
            if reg(A.UC_ARM_REG_R0) == QUEUE:
                rec["post"] = struct.unpack("<I", uc.mem_read(reg(A.UC_ARM_REG_R1), 4))[0]
            uc.reg_write(A.UC_ARM_REG_R0, 0)
        elif addr == 0x8B9EB8:                               # intercom send(class, len, data)
            rec["send"] = (reg(A.UC_ARM_REG_R0) & 0xFF, reg(A.UC_ARM_REG_R1) & 0xFF)
        elif addr not in (0x8CA228, 0x8B9BC8):               # log, ack: return; else run on
            return
        uc.reg_write(A.UC_ARM_REG_PC, reg(A.UC_ARM_REG_LR))

    mu.hook_add(UC_HOOK_CODE, stub)
    for r, v in ((A.UC_ARM_REG_R0, 0x5C), (A.UC_ARM_REG_R1, 0x70000), (A.UC_ARM_REG_R2, 0),
                 (A.UC_ARM_REG_R3, 0), (A.UC_ARM_REG_SP, 0xE0000), (A.UC_ARM_REG_LR, RET)):
        mu.reg_write(r, v)
    mu.emu_start(0x805EBC, 0xFFFFFFFC, count=2000)
    if rec["post"] is None:
        return None, None
    mu.mem_write(0xD0000 - 0x10, struct.pack("<I", MSG))     # message task frame: [fp-0x10]
    mu.reg_write(A.UC_ARM_REG_FP, 0xD0000)
    mu.reg_write(A.UC_ARM_REG_SP, 0xCFF00)
    mu.emu_start(0x806250, 0xFFFFFFFC, count=2000)
    return rec["post"], rec["send"]


def fact_controls(rom, fl):
    """Each mutation must make exactly the named fact fail (P6's case-5 mutation is also seen
    by P9, which runs the same code)."""
    overlap = {"P6": {"P6", "P9"}}
    def mut(img, base, a, w):
        m = bytearray(img)
        struct.pack_into("<I", m, a - base, w)
        return bytes(m)
    b_to = lambda a, t: 0xEA000000 | (((t - a - 8) >> 2) & 0xFFFFFF)
    cases = [
        ("P1", mut(rom, ROM_BASE, 0xFF81E144, 0xE3A00062), fl),
        ("P2", mut(rom, ROM_BASE, 0xFF945154, b_to(0xFF945154, 0xFFB28000)), fl),
        ("P3", mut(rom, ROM_BASE, 0xFFB289CC, 0xE3A03071), fl),
        ("P4", mut(rom, ROM_BASE, 0xFF81E15C, 0xE59F0000), fl),   # pool word below gets loaded
        ("P5", rom, mut(fl, FL_BASE, 0x8013AC, 0xE3A00062)),
        ("P6", rom, mut(fl, FL_BASE, 0x8063CC, 0xE3A00053)),
        ("P7", rom, mut(fl, FL_BASE, 0x900DA8, 0xE59F0000)),
        ("P8", mut(rom, ROM_BASE, 0xFF8100B0, b_to(0xFF8100B0, 0xFF81017C)), fl),
        ("P9", rom, mut(fl, FL_BASE, 0x8063D0, 0xE3A01001)),   # case 5 sends 1 data byte
        ("P10", rom, mut(fl, FL_BASE, 0x803214, 0xE3A030CC)),
    ]
    # P4 and P7 need a literal under the inserted ldr: put one there.
    p4 = bytearray(cases[3][1]); struct.pack_into("<I", p4, 0xFF81E164 - ROM_BASE, 0xFFFF8AE0)
    cases[3] = ("P4", bytes(p4), fl)
    p7 = bytearray(cases[6][2]); struct.pack_into("<I", p7, 0x900DB0 - FL_BASE, 0xFF810000)
    cases[6] = ("P7", rom, bytes(p7))
    res = []
    for fid, r, f in cases:
        failed = {i for i, ok, _ in facts(r, f) if not ok}
        res.append((fid, failed == overlap.get(fid, {fid}), failed))
    return res


# ---------------------------------------------------------------- FIR handling
def decrypt(enc, ks):
    dec = bytearray(enc)
    for n in range(0x20, len(dec)):
        dec[n] ^= ks[(n - 0x20) % KS_PERIOD]
    return bytes(dec)


def classify(img, canon):
    """('hosted', changed word addresses) or ('replacement', None)."""
    off = u32(img, 0x28)
    if off != u32(canon, 0x28) or len(img) < off:
        return "replacement", None
    a, b = img[0x30:off], canon[0x30:off]
    changed = [FL_BASE + o for o in range(0, len(a), 4) if a[o:o + 4] != b[o:o + 4]]
    if len(changed) > 64:
        return "replacement", None
    return "hosted", changed


def audit_hosted(img, changed):
    off = u32(img, 0x28)
    fails = {}
    hit = [a for a in changed if any(lo <= a < hi for lo, hi, _ in SESSION)]
    if hit:
        fails["S"] = "session code modified at " + ", ".join("0x%X" % a for a in hit)
    # guest words with their run addresses: changed flasher words + the blob after the index
    at = [(a, u32(img, a - LOAD)) for a in changed]
    at += [(LOAD + o, u32(img, o)) for o in range(off + 0x18, len(img) - 3, 4)]
    guest = [w for _, w in at]
    m = sorted({a for a, w in at if INTERCOM[0] <= w < INTERCOM[1]
                or INTERCOM[0] <= (branch_target(w, a) or 0) < INTERCOM[1]})
    if m:
        fails["M"] = "guest reaches Canon's intercom send/registration from " + \
            ", ".join("0x%X" % a for a in m[:6])
    h = [w for w in guest if BOOT[0] <= w < BOOT[1]]
    if h:
        fails["H"] = "guest literal into Canon's boot path: " + ", ".join("0x%X" % w for w in h)
    fl = [w for w in guest if w >= 0xF0000000 and not BOOT[0] <= w < BOOT[1]
          and w not in (0xFFFFFFFF, 0xFFFFFFFE)]
    if fl:
        fails["F"] = "guest literal in flash space: " + ", ".join("0x%X" % w for w in sorted(set(fl))[:6])
    return fails


def emulate(payload, rom, limit=400000):
    """Run a replacement payload from 0x800030. -> dict of findings."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE, UcError
    from unicorn import arm_const as A
    mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    mu.ctl_set_cpu_model(A.UC_CPU_ARM_946)
    mu.mem_map(0, 0x01000000)                     # RAM incl. the FIR at 0x800000
    mu.mem_map(0xC0000000, 0x01000000)            # MMIO, as plain memory
    mu.mem_map(0xFF800000, 0x00800000)            # ROM (the flash itself is not mapped)
    mu.mem_write(ROM_BASE, rom)
    mu.mem_write(FL_BASE, payload)
    st = {"c1": 0, "flash_writes": [], "entry": None, "c1_at_entry": None, "steps": 0, "error": None}
    usr4 = rom[USRINIT - ROM_BASE:USRINIT - ROM_BASE + 16]

    def on_code(uc, addr, size, _):
        st["steps"] += 1
        if addr in BOOT_ENTRIES or (addr < 0x01000000 and bytes(uc.mem_read(addr, 16)) == usr4):
            st["entry"], st["c1_at_entry"] = addr, st["c1"]
            uc.emu_stop()
            return
        w = struct.unpack("<I", uc.mem_read(addr, 4))[0]
        if (w & 0x0F000F10) == 0x0E000F10:        # mcr/mrc p15: track c1, skip the rest
            crn, rd, crm, op2 = (w >> 16) & 15, (w >> 12) & 15, w & 15, (w >> 5) & 7
            reg = A.UC_ARM_REG_R0 + rd if rd < 13 else None
            if w & (1 << 20):                     # mrc
                if reg is not None:
                    uc.reg_write(reg, st["c1"] if (crn, crm, op2) == (1, 0, 0) else 0)
            elif (crn, crm, op2) == (1, 0, 0) and reg is not None:
                st["c1"] = uc.reg_read(reg)
            uc.reg_write(A.UC_ARM_REG_PC, addr + 4)
        if st["steps"] >= limit:
            uc.emu_stop()

    def on_write(uc, access, addr, size, value, _):
        if addr >= 0xF0000000:
            st["flash_writes"].append((addr, value))

    mu.hook_add(UC_HOOK_CODE, on_code)
    mu.hook_add(UC_HOOK_MEM_WRITE, on_write)
    mu.reg_write(A.UC_ARM_REG_SP, 0x1900)
    mu.reg_write(A.UC_ARM_REG_CPSR, 0xD3)
    try:
        mu.emu_start(FL_BASE, 0xFFFFFFFC)
    except UcError as e:
        st["error"] = "%s at 0x%X" % (e, mu.reg_read(A.UC_ARM_REG_PC))
    return st


def audit_replacement(img, rom):
    payload = img[0x30:u32(img, 0x28)]
    st = emulate(payload, rom)
    fails = {"S": "replaces Canon's flasher: no intercom, no {0x61,1} ack, no TERMINATE handler"}
    if st["entry"] is not None:
        fails["H"] = "enters Canon's boot at 0x%X after %d steps" % (st["entry"], st["steps"])
        if st["c1_at_entry"] & CACHE_BITS:
            fails["C"] = "c1=0x%X at boot entry (cache/protection unit on)" % st["c1_at_entry"]
    if st["flash_writes"]:
        fails["F"] = "stores to " + ", ".join("0x%X" % a for a, _ in st["flash_writes"][:6])
    note = "emulated %d steps" % st["steps"] + ("; stopped: " + st["error"] if st["error"] else "")
    return fails, note


def audit(enc, canon, ks, rom):
    img = decrypt(enc, ks)
    if u32(img, 0) != 0x80000234 or u32(img, 0x20) != fsum(img):
        return "invalid", {"?": "not a valid 30D FIR (ModelID/checksum)"}, ""
    kind, changed = classify(img, canon)
    if kind == "hosted":
        return kind, audit_hosted(img, changed), "%d flasher words changed" % len(changed)
    fails, note = audit_replacement(img, rom)
    return kind, fails, note


# ---------------------------------------------------------------- synthetic controls
def synthetic(canon, ks):
    """FIRs built here, each with a known verdict (controls for the audit itself)."""
    def seal(img):
        struct.pack_into("<I", img, 0x20, fsum(img))
        out = bytearray(img)
        for n in range(0x20, len(out)):
            out[n] ^= ks[(n - 0x20) % KS_PERIOD]
        return bytes(out)

    def pack(payload_words):
        p = b"".join(struct.pack("<I", w) for w in payload_words)
        img = bytearray(canon[:0x30]) + p
        struct.pack_into("<I", img, 0x28, 0x30 + len(p))
        return seal(img)

    def hosted(patches, tail=b""):
        img = bytearray(canon)
        for a, w in patches:
            struct.pack_into("<I", img, a - LOAD, w)
        return seal(img + bytes(0x18) + tail)

    loop = 0xEAFFFFFE                                  # b .
    tail_at = LOAD + u32(canon, 0x28) + 0x18           # run address of the first guest word
    bl = lambda a, t: 0xEB000000 | (((t - a - 8) >> 2) & 0xFFFFFF)
    return [
        ("canon flasher, failing index", hosted([]), "hosted", ""),
        ("hosted, hook word only", hosted([(0x806280, 0x904A00)]), "hosted", ""),
        ("hosted, session word changed", hosted([(0x8013B4, 0xE3A02002)]), "hosted", "S"),
        ("hosted, guest literal 0xFF810000", hosted([], struct.pack("<I", 0xFF810000)), "hosted", "H"),
        ("hosted, guest literal 0xF8000004", hosted([], struct.pack("<I", 0xF8000004)), "hosted", "F"),
        ("hosted, guest bl to intercom send", hosted([], struct.pack("<I", bl(tail_at, 0x8B9EB8))),
         "hosted", "M"),
        ("replacement, b .", pack([loop]), "replacement", "S"),
        # ldr pc, [pc, #-4] ; .word 0xFF810000
        ("replacement, jump to reset", pack([0xE51FF004, 0xFF810000]), "replacement", "SH"),
        # mov r0,#0x1000 ; orr r0,#4 ; mcr p15,0,r0,c1,c0,0 ; ldr pc,[pc,#-4] ; .word 0xFF810000
        ("replacement, caches on + jump", pack([0xE3A00A01, 0xE3800004, 0xEE010F10,
                                                0xE51FF004, 0xFF810000]), "replacement", "SHC"),
        # ldr r0,[pc,#4] ; str r0,[r0] ; b . ; .word 0xFF811328
        ("replacement, store to ROM", pack([0xE59F0004, 0xE5800000, loop, 0xFF811328]),
         "replacement", "SF"),
    ]


# ---------------------------------------------------------------- main
def main(argv):
    if len(argv) < 4:
        sys.exit(__doc__)
    enc, dec, rom = (open(p, "rb").read() for p in argv[1:4])
    canon, ks = load(enc, dec)
    fl = canon[0x30:]
    bad = 0

    print("Facts (Canon 1.0.6 main firmware + flasher):")
    for fid, ok, text in facts(rom, fl):
        print("  %-3s %-4s %s" % (fid, "ok" if ok else "FAIL", text))
        bad += not ok
    print("Fact controls (a mutated image must fail exactly that fact):")
    for fid, ok, failed in fact_controls(rom, fl):
        print("  %-3s %-8s failed=%s" % (fid, "rejected" if ok else "MISSED", sorted(failed)))
        bad += not ok
    print("Audit controls (synthetic FIRs):")
    for name, f, kind, want in synthetic(canon, ks):
        k, fails, note = audit(f, canon, ks, rom)
        ok = k == kind and "".join(sorted(fails)) == "".join(sorted(want))
        print("  %-34s %-11s fails=%-5s %s" % (name, k, "".join(sorted(fails)) or "-", "ok" if ok else "WRONG"))
        bad += not ok

    if argv[4:]:
        print("Audit:")
    for p in argv[4:]:
        data = open(p, "rb").read()
        sha = hashlib.sha256(data).hexdigest()
        k, fails, note = audit(data, canon, ks, rom)
        got = "".join(sorted(fails))
        exp = EXPECTED.get(sha[:8])
        mark = ""
        if exp:
            mark = "as expected" if got == "".join(sorted(exp[2])) else "UNEXPECTED (want %s)" % (exp[2] or "-")
            bad += not mark.startswith("as")
        print("  %s %-30s %-11s fails=%-5s %s  [%s]" % (sha[:8], exp[0] if exp else os.path.basename(p),
                                                      k, got or "-", mark, note))
        for r in sorted(fails):
            print("      %s: %s" % (r, fails[r]))
    print("RESULT:", "PASS" if not bad else "FAIL (%d)" % bad)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
