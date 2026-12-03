#!/usr/bin/env python3
"""M1 readiness checks for Q1, the zero-write D-FLAGS-0 diagnostic on the EOS 30D (QR1-QR5).

Q1 powers the camera on with a marked FAT16 card that holds no AUTOEXEC.BIN
(docs/DFLAGS_REVIEW_30D.md §4, docs/NATIVE_STARTUP_REVIEW_30D.md §8). Nothing from Silver
Lantern runs. These checks cover what the Q1 hand-off needs beyond RP2 and DF5:

  QR1 card image      tools/autoload_card.py build-dflags0, run as two separate processes into two
                      directories, gives byte-identical images whose SHA-256 is the pinned
                      reference; verify-dflags0, self-test-dflags0 and self-test-readback pass
  QR2 inference       over all 8 classes of the three flag words, Canon's stage 1 (this body's
                      image): a card-less stock boot holds exactly when the RAM-exec word is -1
                      and the update marker is not; under that precondition the D-FLAGS-0 card
                      gives the card path (blank screen) iff the bootflag is -1. Without the
                      precondition the blank screen is ambiguous (control)
  QR3 one-line guard  [RE] the FROMUTILITY menu rejects any line longer than one character
                      before it dispatches (0x100570-0x10057C)
  QR4 stray input     Canon's stage 1 + stage 2 run from power-on with the D-FLAGS-0 card and the
                      bootflag set, into the UART menu where Q1's flag-set branch parks, with a
                      modelled UART and the 1.0.6 main firmware in the program area. Every
                      single input line (each byte, CR- and LF-terminated, and the empty line)
                      must make 0 flash bus writes, 0 card writes and reach no write sink. Every
                      two-line input after every first line that opens a sub-prompt or changes
                      the prompt state is then run; the write-capable set must equal the [RE]
                      reading (EXPECTED_WRITERS): B/C/D/b/c/d then ANY line, 3/4/5/9 then Y/y.
                      A 127-byte unterminated line also counts as a line. This is an
                      enumeration of the hazard, not a claim that the menu is safe (R-79)
  QR5 detector        the scan's write detection sees a flag-sector program, a chip erase, a
                      program-area erase and a card marker write when they are typed in full;
                      controls: a dispatch patched so that 'B' writes at once is caught by the
                      one-line scan, and an erased program area hides '5' (the model needs the
                      main firmware)

Nothing here touches a camera, card, flash or NVRAM. Modelled: the UART (status bit 0 = byte
ready, bit 1 = transmitter ready), CF sector I/O (the reference image), the file reader (no
file exists), TCM, flash outside sector 0-7 (plain memory, writes counted). Canon's code is
otherwise executed unmodified.

Usage (WSL):
    python3 -I tools/q1_readiness_check.py <30D_F87F0000_64K.bin> --main <item1_MAIN_FIRMWARE.bin>
        [--quick]
"""
import argparse
import hashlib
import os
import struct
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS)

import autoload_card as card_tool  # noqa: E402
import bootloader_check as blc     # noqa: E402
import dflags_check as dfc         # noqa: E402
from unicorn import UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE  # noqa: E402
from unicorn.arm_const import (UC_ARM_REG_CPSR, UC_ARM_REG_LR, UC_ARM_REG_PC,  # noqa: E402
                               UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_SP)

DFLAGS0_SHA256 = "22d5f55cb38660617fcb0775996af18018f9356dd16ab82dbd5740514f431669"
MAIN_SHA256 = "0eb3bf7f0138d5f3398e1e4436b284537685efff2ac7549960da9402d88488e3"
ON = dfc.ON
UART = 0xC0800000
CR, LF, BS = 0x0D, 0x0A, 0x08
MAIN_PROMPT_GETS = 0x100570          # return address of the FROMUTILITY menu's line read
LINE_GUARD = 0x100570                # ldrb r0,[sp,#0xC1]; cmp r0,#0; addne ...; bne 0x10108C
DISPATCH_BCD = 0x10084C              # beq 0x10096C ('B'/'C'/'D' -> flag prompt)
FLAG_YES = 0x1009B8                  # the 'Y' branch of the flag prompt (writes the flag)
TOP_FLASH = 0xF8800000
GETC = 0x107508                      # stage 2 byte read (RX-ready poll)
INPUT_FNS = (GETC, 0xFFFF1F70)       # stage 2 byte read; stage 1 command-word read


def enc_b(cond, at, target):
    return (cond << 28) | 0x0A000000 | (((target - at - 8) >> 2) & 0xFFFFFF)


# ---------------------------------------------------------------------------------------
# QR1
def qr1_card(d, ctx):
    bad = []
    imgs = []
    with tempfile.TemporaryDirectory() as t:
        for sub in ("a", "b"):
            out = os.path.join(t, sub, "dflags0.img")
            r = subprocess.run([sys.executable, "-I", os.path.join(TOOLS, "autoload_card.py"),
                                "build-dflags0", "--out", out], capture_output=True, text=True)
            if r.returncode:
                bad.append(("build", sub, r.stdout[-200:]))
                continue
            imgs.append(open(out, "rb").read())
        for cmd in ("self-test-dflags0", "self-test-readback"):
            r = subprocess.run([sys.executable, "-I", os.path.join(TOOLS, "autoload_card.py"), cmd],
                               capture_output=True, text=True)
            if r.returncode or "PASS" not in r.stdout.splitlines()[-1]:
                bad.append((cmd, r.stdout.splitlines()[-1] if r.stdout else r.stderr[-200:]))
    if len(imgs) == 2:
        h = [hashlib.sha256(i).hexdigest() for i in imgs]
        if h[0] != h[1]:
            bad.append(("not reproducible", h))
        if h[0] != ctx["pin"]:
            bad.append(("hash", h[0], "pinned", ctx["pin"]))
        if card_tool._fail(card_tool.verify_dflags0_image(imgs[0])):
            bad.append("verify-dflags0")
        ctx["image"] = imgs[0]
    return not bad, ("2 processes, 2 directories: %d B, SHA-256 %s (pinned); verify-dflags0 24 "
                     "checks; self-test-dflags0 9/9; self-test-readback 7 positives, 10/10 controls"
                     % (len(imgs[0]), ctx["pin"]) if not bad else "%r" % (bad[0],))


# ---------------------------------------------------------------------------------------
# QR2
def qr2_inference(d, ctx):
    rows, bad = [], []
    for i in range(8):
        upd, boot, ram = (ON if (i >> s) & 1 else 0 for s in (2, 1, 0))
        w = (upd, boot, ram, ON)
        cardless = dfc.outcome(d, w, dfc.PLAIN)
        marked = dfc.outcome(d, w, dfc.MARKED)
        rows.append((w, cardless, marked))
    stock = ("STOCK", "FLAGGED_STOCK")          # both are Canon's normal boot without a card
    pre = [r for r in rows if r[1] in stock]
    if {(r[0][0], r[0][2]) for r in pre} != {(0, ON)}:
        bad.append(("precondition set", [(hex(r[0][0]), hex(r[0][2])) for r in pre]))
    for w, cl, mk in pre:
        want = "CARD_BOOT" if w[1] == ON else "STOCK"
        if mk != want:
            bad.append(("decision", [hex(x) for x in w], mk))
    if len(pre) != 2:
        bad.append(("precondition rows", len(pre)))
    # control: drop the precondition; a blank screen (card path) then also comes from a body
    # whose bootflag is clear (RAM-exec torn), so the observation would not decide the flag
    blank_clear = [r for r in rows if r[2] == "CARD_BOOT" and r[0][1] != ON]
    ctl = bool(blank_clear)
    ctx["controls"].append(("QR2 no-precondition ambiguity", ctl))
    ctx["qr2_rows"] = rows
    return not bad and ctl, (
        "8 flag classes: card-less STOCK only for {marker != -1, RAM-exec = -1} (2 classes); there "
        "the card gives CARD_BOOT (blank screen) iff bootflag = -1, else STOCK; control: without "
        "the precondition %d flag-clear class(es) also give the blank screen" % len(blank_clear)
        if not bad else "%r" % (bad[0],))


# ---------------------------------------------------------------------------------------
# QR3
def qr3_line_guard(d, ctx):
    words = [blc.word(d, LINE_GUARD + 4 * i) for i in range(4)]
    want = [0xE5DD00C1, 0xE3500000, None, enc_b(1, LINE_GUARD + 12, 0x10108C)]
    ok = words[0] == want[0] and words[1] == want[1] and (words[2] & 0xFFFFF000) == 0x128F0000 \
        and words[3] == want[3]
    gets = blc.word(d, 0x10056C) == blc.enc_bl(0x10056C, 0x107558)
    return ok and gets, ("0x10056C reads a line (0x107558, 128 B); 0x100570 ldrb [sp,#0xC1]; "
                         "cmp #0; bne 0x10108C: a second character means no dispatch"
                         if ok and gets else "words %s" % [hex(x) for x in words])


# ---------------------------------------------------------------------------------------
# QR4/QR5: Canon's menu with a modelled UART
class MenuRun:
    def __init__(self, d, img, k, sinks, main_fw):
        self.d, self.img, self.k, self.sinks, self.main = d, img, k, sinks, main_fw

    def run(self, script, patch=None, count=40_000_000):
        d = self.d
        fl = dfc.Flash(dfc.flash_image((0, ON, ON, ON)))
        u = dfc.machine(d, fl, stage2=False)
        # The rest of the 8 MB flash, through both windows: the 1.0.6 main firmware at
        # 0xF8010000 / 0xFF810000 (non-erased, as on the body: '5' erases only sectors that
        # are not blank), erased elsewhere. Reads succeed; every write counts as a flash write.
        for base, end in ((dfc.FLASH + dfc.FLASH_LEN, 0xF85F0000),
                          (0xF8600000, TOP_FLASH - 0x10000),
                          (0xFF800000, 0xFF810000), (0xFF811000, blc.BASE)):
            u.mem_map(base, end - base)
            u.mem_write(base, b"\xff" * (end - base))
        u.mem_map(TOP_FLASH - 0x10000, 0x10000)                 # the bootloader, mirrored
        u.mem_write(TOP_FLASH - 0x10000, bytes(d))
        u.mem_write(dfc.FLASH + dfc.FLASH_LEN, self.main)
        u.mem_write(blc.MAIN_FW, self.main)
        for o in range(0, blc.S2_ROM, 4):
            if (blc.u32(d, o) & 0x0FFF0F10) == 0x0E090F10:
                u.mem_write(blc.BASE + o, struct.pack("<I", dfc.NOP))
        if patch:
            for a, w in patch.items():
                u.mem_write(blc.BASE + blc.a2o(a), struct.pack("<I", w))   # stage 2's source
        st = {"i": 0, "idle": 0, "wait": None, "fw": 0, "sink": [], "cfw": [], "gets": []}
        log = []

        def puts(uc):
            log.append(blc.cstr(uc, uc.reg_read(UC_ARM_REG_R0)))
            return 0

        def cf_read(uc):
            lba, n, buf = (uc.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
            uc.mem_write(buf, b"".join(self.img[(lba + j) * 512:(lba + j + 1) * 512]
                                       for j in range(n)))
            return 0

        def cf_write(uc):
            st["cfw"].append(uc.reg_read(UC_ARM_REG_R0))
            return 0

        stubs = {blc.S2_PUTS: puts, blc.S2_PRINTF: puts, blc.S1_PUTS: puts, blc.S1_IO_INIT: None,
                 blc.FAT_INIT: 0, blc.CF_POWER: 0, blc.CF_INIT: 0, blc.CF_READ: cf_read,
                 blc.CF_WRITE: cf_write, blc.CF_CLOSE: 0, blc.READ_FULL: 1, blc.READ_HDR: 1,
                 blc.SCREEN: 0}

        def on_uart(uc, access, addr, size, value, _):
            if addr == UART + 0x14:
                if st["i"] < len(script):
                    uc.mem_write(addr, struct.pack("<I", 3))
                    st["idle"] = 0
                else:
                    uc.mem_write(addr, struct.pack("<I", 2))
                    st["idle"] += 1
                    if st["idle"] > 2000:
                        st["wait"] = uc.reg_read(UC_ARM_REG_PC)
                        uc.emu_stop()
            elif addr == UART + 4:
                uc.mem_write(addr, struct.pack("<I", script[st["i"]] if st["i"] < len(script) else 0))
                st["i"] += 1

        def on_flash_write(uc, access, addr, size, value, _):
            st["fw"] += 1

        u.hook_add(UC_HOOK_MEM_READ, on_uart, begin=UART, end=UART + 0xFF)
        u.hook_add(UC_HOOK_MEM_WRITE, on_flash_write, begin=dfc.FLASH + dfc.FLASH_LEN,
                   end=TOP_FLASH - 1)
        u.hook_add(UC_HOOK_MEM_WRITE, on_flash_write, begin=0xFF800000, end=blc.BASE - 1)
        observe = {a: (lambda a: lambda uc: st["sink"].append(a))(a) for a in self.sinks}
        if (set(blc.GETS) | set(INPUT_FNS)) & set(observe):
            raise RuntimeError("a line reader is also a write sink")
        for g in tuple(blc.GETS) + INPUT_FNS:
            observe[g] = (lambda g: lambda uc: st["gets"].append((
                g, uc.reg_read(UC_ARM_REG_LR), uc.reg_read(UC_ARM_REG_R0),
                uc.reg_read(UC_ARM_REG_R1))))(g)
        stops = {blc.MAIN_FW: "MAIN", blc.RAM_EXEC: "RAM", 0xFFFF15C8: "FACTORY",
                 0xFF800000: "TORNADO"}
        u.reg_write(UC_ARM_REG_CPSR, 0xD3)
        stop = dfc.emulate(u, blc.BASE, stubs, stops, observe, count=count)
        if st["wait"] is not None:
            stop = "WAIT"
        writes = fl.writes + st["fw"]
        where = None
        state = None
        if stop == "WAIT":
            # The pending read: getc's caller, or the line reader getc was called from.
            calls = st["gets"]
            last = calls[-1] if calls else (None, st["wait"], 0, 0)
            if last[0] == GETC and len(calls) > 1 and calls[-2][0] in blc.GETS and \
                    calls[-2][0] <= last[1] < calls[-2][0] + 0x9C:
                last = calls[-2]
            where = last[1]
            regs = [u.reg_read(r) for r in range(UC_ARM_REG_R0, UC_ARM_REG_R0 + 13)]
            h = hashlib.sha256(struct.pack("<13I", *regs))
            h.update(struct.pack("<2I", u.reg_read(UC_ARM_REG_SP), u.reg_read(UC_ARM_REG_CPSR)))
            for a, n in ((0, 0x200000), (0x40000000, 0x10000)):
                m = bytearray(u.mem_read(a, n))
                if last[0] in blc.GETS and a <= last[2] < a + n:     # the line being read
                    lo = last[2] - a
                    m[lo:lo + last[3]] = bytes(len(m[lo:lo + last[3]]))
                h.update(bytes(m))
            state = h.hexdigest()
        return {"stop": stop, "consumed": st["i"], "writes": writes, "ops": list(fl.ops),
                "cf": list(st["cfw"]), "sinks": sorted(set(st["sink"])), "where": where,
                "state": state, "prompt": log[-1] if log else None}


def wrote(r):
    return bool(r["writes"] or r["cf"] or r["sinks"])


def line(b, term=CR):
    return bytes([b, term]) if b is not None else bytes([term])


def single_lines():
    for term in (CR, LF):
        yield None, term
        for b in range(256):
            if b not in (CR, LF):
                yield b, term


ANSWERS = [None] + [x for x in range(256) if x not in (CR, LF)]     # 255 possible second lines
# [RE] (RESEARCH.md §4x): the commands that write once a second line arrives. The flag
# commands B/C/D call FLAG_WRITE(0) whatever the answer (Y/N set the word, anything else
# rewrites it as read); 3, 4, 5 and 9 write only on Y or y.
EXPECTED_WRITERS = dict([(ord(x), frozenset(ANSWERS)) for x in "BCDbcd"] +
                        [(ord(x), frozenset((ord("Y"), ord("y")))) for x in "3459"])
# '0' leaves FROMUTILITY for stage 1's COMMAND MENU (0xFFFF1140). It upper-cases the line
# (table 0xFFFF135D) and takes the first name the line is a prefix of (0xFFFF1270): WRITE
# (0xFFFF1518) and READ (0xFFFF1478) prompt again; F -> FACTADJ (factory program
# 0xFFFF15C8); T -> TORNADO (jump to 0xFF800000, sector 0 as code); anything else is matched
# against the name at the start of each 64 KiB block from 0xFFFE0000 down to 0xFF810000 and,
# on a match, calls block + 0x10: C and X match blocks of the 1.0.6 main firmware. Each of
# these leaves the menu for code that is not a menu. Bytes >= 0x80 index past the 128-entry
# case table into code and literals; most then match some block, so where they go depends on
# flash content the model does not have (it is erased beyond the 1.0.6 main firmware). Pinned:
# only '0' leads to an exit, and after it the named exits below happen.
EXIT_FIRSTS = frozenset((ord("0"),))
NAMED_EXITS = {ord("F"): "FACTORY", ord("f"): "FACTORY", ord("T"): "TORNADO",
               ord("t"): "TORNADO", ord("C"): "", ord("c"): "", ord("X"): "", ord("x"): ""}
EXEC_STOPS = ("FACTORY", "TORNADO", "MAIN", "RAM", "COUNT")
TORNADO_JUMP = 0xFFFF124C


def leaves_menu(r):
    return r["stop"] in EXEC_STOPS or r["stop"].startswith("UCERR")


def fmt(x):
    return "''" if x is None else (chr(x) if 32 < x < 127 else "0x%02X" % x)


def qr4_stray_input(d, ctx):
    """Enumerate what input makes the menu write. Pass = the enumeration matches the [RE]
    reading exactly (no single line writes; the two-line writers are EXPECTED_WRITERS)."""
    k = blc.constants(d)
    mr = MenuRun(d, ctx["image"], k, blc.sinks(d, k), ctx["main"])
    ctx["menu"] = mr
    base = mr.run(b"")
    bad = []
    if base["stop"] != "WAIT" or base["where"] != MAIN_PROMPT_GETS or wrote(base):
        return False, "no menu prompt: %r" % ({k2: base[k2] for k2 in ("stop", "where")},)
    subs, changers, boundaries, n1 = {}, set(), [], 0
    for b, term in single_lines():
        r = mr.run(line(b, term))
        n1 += 1
        if wrote(r):
            bad.append(("one line writes", fmt(b), term, r["ops"][:2], r["cf"][:2], r["sinks"][:2]))
        if r["stop"] != "WAIT":
            boundaries.append((fmt(b), term, r["stop"]))
        elif r["where"] == MAIN_PROMPT_GETS:
            if r["state"] != base["state"] and term == CR:
                changers.add(b)                     # back at the prompt, state changed
        elif term == CR:
            subs[b] = r["where"]
    # Every two-line input after every first line that opens a sub-prompt or changes the
    # prompt state (second line CR-terminated; the one-line scan ends lines with CR and LF).
    writers, execs, n2, further = {}, {}, 0, set()
    firsts = sorted(set(subs) | changers, key=lambda x: -1 if x is None else x)
    if ctx.get("quick"):
        firsts = [x for x in firsts if x in (ord("B"), ord("3"), ord("5"), ord("9"), ord("0"))]
    for b in firsts:
        for c in ANSWERS:
            r = mr.run(line(b) + line(c))
            n2 += 1
            if wrote(r):
                writers.setdefault(b, set()).add(c)
            elif r["stop"] == "WAIT":
                if r["where"] != MAIN_PROMPT_GETS:
                    further.add(b)
            elif leaves_menu(r):
                execs.setdefault(b, {})[c] = r["stop"][:24]
            else:
                boundaries.append(((fmt(b), fmt(c)), CR, r["stop"]))

    def differ(got, want):
        return [(fmt(b), sorted(fmt(c) for c in set(got.get(b, ())) ^ set(want.get(b, ()))))
                for b in sorted(set(got) | set(want), key=str)
                if set(got.get(b, ())) != set(want.get(b, ()))]
    want_w = {b: set(v) for b, v in EXPECTED_WRITERS.items() if b in firsts}
    if differ(writers, want_w):
        bad.append(("two-line writers differ from the [RE] reading", differ(writers, want_w)[:4]))
    if set(execs) - EXIT_FIRSTS:
        bad.append(("a first line other than '0' leaves the menu",
                    [fmt(b) for b in sorted(set(execs) - EXIT_FIRSTS)]))
    for b in EXIT_FIRSTS & set(firsts):
        got = execs.get(b, {})
        miss = [fmt(c) for c, s in NAMED_EXITS.items() if not got.get(c, "\0").startswith(s)]
        if miss:
            bad.append(("named stage-1 exits missing after %s" % fmt(b), miss))
    # A line also ends after 127 bytes with no terminator: any 127 bytes answer a prompt.
    full = mr.run(b"B\r" + b"x" * 127)
    short = mr.run(b"B\r" + b"x" * 126)
    if not wrote(full) or wrote(short):
        bad.append(("127-byte line limit", wrote(full), wrote(short)))
    if boundaries:
        bad.append(("emulation boundary", boundaries[:4]))
    ctx["qr4"] = {"subs": subs, "changers": changers, "writers": writers, "execs": execs,
                  "n1": n1, "n2": n2, "further": further, "boundaries": boundaries}
    wtxt = "; ".join("%s then %s" % (fmt(b), "any line (%d/%d)" % (len(cs), len(ANSWERS))
                                      if len(cs) == len(ANSWERS) else
                                      "{%s}" % ",".join(fmt(c) for c in sorted(cs, key=str)))
                     for b, cs in sorted(writers.items()))
    xtxt = "; ".join("%s then %d/%d lines (F,f->FACTORY; T,t->TORNADO; C,c,X,x->main-firmware "
                     "blocks; %d of the %d bytes >= 0x80; %d other)" % (
                         fmt(b), len(cs), len(ANSWERS),
                         sum(1 for c in cs if c is not None and c >= 0x80), 128,
                         sum(1 for c in cs if c not in NAMED_EXITS and (c is None or c < 0x80)))
                     for b, cs in sorted(execs.items()))
    return not bad, ("%d one-line inputs: 0 flash bus writes, 0 card writes, 0 write sinks, 0 "
                     "exits; %d state-changing line(s) (%s); %d two-line inputs after %d first "
                     "lines, matching the [RE] reading: writes: %s; leaves the menu: %s; a "
                     "127-byte unterminated line also answers; shortest write-capable input: 3 "
                     "bytes ('B', CR, CR)"
                     % (n1, len(changers), ",".join(fmt(b) for b in sorted(changers)), n2,
                        len(firsts), wtxt, xtxt) if not bad else "%r" % (bad[0],))


def qr5_detector(d, ctx):
    mr = ctx["menu"]
    seen = {}
    for s, want in ((b"B\rY\r", "flash"), (b"3\ry\r", "flash"), (b"5\rY\r", "flash"),
                    (b"9\rY\r", "card")):
        r = mr.run(s)
        got = "flash" if r["writes"] else ("card" if r["cf"] else None)
        seen[s] = (got, r["ops"][:1], r["cf"][:1])
        ctx["controls"].append(("QR5 %r detected" % s, got == want))
    # Control for the model: with the program area erased (0xFF), '5' finds nothing to erase.
    # The main firmware must be present for the scan to see the program-area erase.
    blank = MenuRun(mr.d, mr.img, mr.k, mr.sinks, b"\xff" * len(mr.main))
    ctx["controls"].append(("QR5 erased program area hides '5' (model control)",
                            not wrote(blank.run(b"5\rY\r"))))
    # Control for QR4: the dispatch patched so that 'B' writes the flag at once must be caught
    # by the one-line requirement.
    patch = {DISPATCH_BCD: enc_b(0, DISPATCH_BCD, FLAG_YES)}
    caught = None
    for b, term in single_lines():
        r = mr.run(line(b, term), patch=patch)
        if wrote(r):
            caught = (b, term)
            break
    ctx["controls"].append(("QR4 one-line write (patched dispatch) caught", caught is not None))
    # Control for QR4's exit pin: TORNADO's jump (0xFFFF124C mov pc, r0) made a return to the
    # menu must take 'T' off the named exits.
    tj = {TORNADO_JUMP: enc_b(0xE, TORNADO_JUMP, 0xFFFF120C)}
    ctx["controls"].append(("QR4 named exit removed (patched TORNADO) caught",
                            blc.u32(mr.d, blc.a2o(TORNADO_JUMP)) == 0xE1A0F000 and
                            mr.run(b"0\rT\r")["stop"] == "TORNADO" and
                            mr.run(b"0\rT\r", patch=tj)["stop"] != "TORNADO"))
    ok = seen[b"B\rY\r"][0] == "flash" and seen[b"3\ry\r"][0] == "flash" and \
        seen[b"5\rY\r"][0] == "flash" and seen[b"9\rY\r"][0] == "card" and caught is not None
    return ok, ("'B','Y' -> %s; '3','y' -> %s; '5','Y' -> program-area erase; '9','Y' -> card "
                "write at LBA %s; patched dispatch caught at one line %r" % (
                    seen[b"B\rY\r"][1], seen[b"3\ry\r"][1], seen[b"9\rY\r"][2],
                    (chr(caught[0]), "CR" if caught[1] == CR else "LF") if caught else None))


CHECKS = [("QR1 card image", qr1_card), ("QR2 inference", qr2_inference),
          ("QR3 one-line guard", qr3_line_guard), ("QR4 stray input", qr4_stray_input),
          ("QR5 detector", qr5_detector)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image", nargs="?", default=blc.DEFAULTS["image"])
    ap.add_argument("--main", default=blc.DEFAULTS["main"], help="1.0.6 item1_MAIN_FIRMWARE.bin")
    ap.add_argument("--quick", action="store_true", help="two-line scan for B, 3, 5, 9, 0 only")
    a = ap.parse_args()
    d = open(a.image, "rb").read()
    main_fw = open(a.main, "rb").read()
    if hashlib.sha256(d).hexdigest() != blc.IMAGE_SHA256:
        print("bootloader image is not this body's (%s)" % blc.IMAGE_SHA256)
        return 2
    if hashlib.sha256(main_fw).hexdigest() != MAIN_SHA256:
        print("main firmware is not 1.0.6 item 1 (%s)" % MAIN_SHA256)
        return 2
    ctx = {"pin": DFLAGS0_SHA256, "controls": [], "quick": a.quick, "main": main_fw}
    ok = True
    for name, fn in CHECKS:
        try:
            good, msg = fn(d, ctx)
        except Exception as e:  # noqa: BLE001
            good, msg = False, "exception %r" % (e,)
        ok = ok and good
        print("%-22s %s  %s" % (name, "PASS" if good else "FAIL", msg), flush=True)
    q = ctx.get("qr4")
    if q:
        key = lambda t: -1 if t[0] is None else t[0]  # noqa: E731
        print("QR4 sub-prompts: %s" % ", ".join("%s@0x%X" % (fmt(b), w)
                                                for b, w in sorted(q["subs"].items(), key=key)))
        print("QR4 state-changing lines: %s" % ",".join(fmt(b) for b in sorted(q["changers"])))
        print("QR4 first lines that need a third line: %s" %
              ",".join(fmt(b) for b in sorted(q["further"])))
        print("QR4 boundaries: %s" % (q["boundaries"][:8] or "none"))
    rej = sum(1 for _, g in ctx["controls"] if g)
    for name, g in ctx["controls"]:
        print("control %-48s %s" % (name, "ok" if g else "MISSED"))
    ok = ok and rej == len(ctx["controls"])
    print("RESULT: %s (%d checks, %d/%d controls)" % ("PASS" if ok else "FAIL", len(CHECKS), rej,
                                                      len(ctx["controls"])))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
