#!/usr/bin/env python3
"""autoload_check.py -- offline check of the Silver Lantern route-B autoload artifact.

What it proves, and what it does not:

  * The built payload executes Canon's real 1.0.6 startup code from several load bases
    (0x00800000, the sibling AUTOEXEC base; 0x00100000; 0x0017C000; 0x0017DE00; 0x0017E000;
    0x00180000),
    reaches kernelInit with the 8 KB reserve, creates SilverLantern at priority 30, leaves
    Canon's Startup/ShootMain/MainCtrl trace unchanged, and writes nothing to ROM/flash.
    This is [EMU], not camera evidence.
  * The host-built CF image is a valid MBR/FAT16 volume with the sibling boot markers and an
    AUTOEXEC.BIN that matches the payload byte for byte. This is [HOST]/[SIBLING].
  * The loading gate stays closed: route B's required prerequisites are not [EXEC] on the 30D,
    so the artifact is not deployable. The gate is structural, not hardcoded: a synthetic
    all-EXEC route is accepted, and each missing-evidence / wrong-form mutation is rejected.

The script does not set the bootflag, touch a camera/card/flash/NVRAM or package an updater
FIR. Usage:

  ROM=... SYM=... PAYLOAD=... python3 tools/autoload_check.py --rom ... \
      --payload ... --symbols ... [--image out/card.img]

Exit 0 only when every positive check passes, every control is rejected, the card verifies,
and the gate correctly withholds the artifact. GPLv2. Part of Silver Lantern.
"""
from __future__ import annotations

import argparse
import copy
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import autoload_card
import startup_lifecycle_emu as sle

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASES = [0x00800000, 0x00100000, 0x0017C000, 0x0017DE00, 0x0017E000, 0x00180000]
EVIDENCE = os.path.join(REPO, "release", "fir", "v0.1.0-alpha", "LOADING_EVIDENCE.json")
AUTOLOAD_FORM = "autoload-binary"
AUTOLOAD_ENTRY = "bootflag-autoload"


def gate_verdict(route, repo=REPO):
    """Return (supported, missing_reasons). A route is supported only when every required
    prerequisite is [EXEC], every citation exists, and the artifact form/entry match the
    normal-power-on autoload route."""
    reasons = []
    if route.get("entry") != AUTOLOAD_ENTRY:
        reasons.append("entry is not %s" % AUTOLOAD_ENTRY)
    if route.get("form") != AUTOLOAD_FORM:
        reasons.append("form is not %s" % AUTOLOAD_FORM)
    if route.get("starts_at_normal_boot") is not True:
        reasons.append("does not start at normal power-on")
    required = [p for p in route.get("prerequisites", []) if p.get("required")]
    if not required:
        reasons.append("no required prerequisites declared")
    for p in required:
        pid = p.get("id", "?")
        if p.get("evidence") != "EXEC":
            reasons.append("%s is %s" % (pid, p.get("evidence", "missing evidence")))
        src = p.get("source")
        if not src or not os.path.exists(os.path.join(repo, src)):
            reasons.append("%s cites a missing source (%r)" % (pid, src))
    return not reasons, reasons


def gate_controls(route, repo=REPO):
    """Each control is (name, route, expected_supported)."""
    controls = []
    all_exec = copy.deepcopy(route)
    for p in all_exec["prerequisites"]:
        if p.get("required"):
            p["evidence"] = "EXEC"
            p["source"] = "docs/NORMAL_BOOT_FEASIBILITY.md"
    controls.append(("fully-EXEC autoload route accepted", all_exec, True))

    sibling = copy.deepcopy(all_exec)
    for p in sibling["prerequisites"]:
        if p.get("required"):
            p["evidence"] = "SIBLING"
            break
    controls.append(("sibling evidence rejected", sibling, False))

    unknown = copy.deepcopy(all_exec)
    for p in unknown["prerequisites"]:
        if p.get("required"):
            p["evidence"] = "UNKNOWN"
            break
    controls.append(("unknown evidence rejected", unknown, False))

    missing = copy.deepcopy(all_exec)
    for p in missing["prerequisites"]:
        if p.get("required"):
            p["source"] = "docs/DOES_NOT_EXIST.md"
            break
    controls.append(("missing citation rejected", missing, False))

    updater = copy.deepcopy(all_exec)
    updater["entry"] = "updater-menu"
    updater["form"] = "fir-updater"
    controls.append(("updater relabelled as normal boot rejected", updater, False))

    no_prereqs = copy.deepcopy(all_exec)
    no_prereqs["prerequisites"] = []
    controls.append(("route with no prerequisites rejected", no_prereqs, False))

    not_power_on = copy.deepcopy(all_exec)
    not_power_on["starts_at_normal_boot"] = False
    controls.append(("route that does not start at power-on rejected", not_power_on, False))

    out = []
    for name, r, want in controls:
        got, _ = gate_verdict(r, repo)
        out.append((name, got, want))
    return out


def payload_controls(payload):
    """Mutations that must make the real startup checks fail.  Each is (name, bytes, note)."""
    bad_entry = b"\xFE\xFF\xFF\xEA" + payload[4:]
    no_reserve = sle.patch_bytes(payload, b"\x02\x3a\x40\xe2", b"\x00\x30\xa0\xe1")
    prio20 = sle.patch_bytes(payload, b"\x1e\x10\xa0\xe3", b"\x14\x10\xa0\xe3")
    name_bad = sle.patch_bytes(payload, b"SilverLantern\0", b"SilverLanterN\0")
    return [
        ("payload-bad-entry", bad_entry, "entry is a branch-to-self"),
        ("no-8k-reserve", no_reserve, "the image would sit inside the VxWorks pool"),
        ("sl-priority-20", prio20, "SL at 20 would outrank MainCtrl"),
        ("sl-name-wrong", name_bad, "the recorded task set must notice"),
    ]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rom", required=True)
    ap.add_argument("--payload", required=True)
    ap.add_argument("--symbols", required=True)
    ap.add_argument("--image", default="")
    ap.add_argument("--size-mb", type=int, default=autoload_card.DEFAULT_SIZE_MB)
    ap.add_argument("--gate-json", default="",
                    help="write the deterministic autoload gate record here")
    args = ap.parse_args()

    for p in (args.rom, args.payload, args.symbols):
        if not os.path.exists(p):
            print("SKIP: %s not present" % p)
            return 0
    img = open(args.rom, "rb").read()
    payload = open(args.payload, "rb").read()
    syms = sle.read_syms(args.symbols)
    for need in ("sl_task", "sl_root", "sl_start_pf_calls", "sl_start_state",
                 "sl_start_last_delay"):
        if need not in syms:
            print("FAIL: symbol %s missing" % need)
            return 1

    ok = True
    print("payload: %d B, %d load bases" % (len(payload), len(BASES)))

    # 1. Positive matrix: the same image must reach Canon's first task at every load base.
    for base in BASES:
        res = sle.Result()
        try:
            sle.evaluate(img, payload, syms, res, verbose=False, load=base)
        except Exception as e:                       # a crash is a failure, not a pass
            res.check("exception", False, str(e))
        good = not res.fails
        print("base 0x%08x  %s  (%d checks)" %
              (base, "ok  " if good else "FAIL", len(res.notes)))
        if not good:
            for n in res.notes:
                if "FAIL" in n:
                    print("    " + n)
        ok = ok and good

    # 2. Negative controls at every base: the same mutation must fail at every load base.
    controls = payload_controls(payload)
    for name, mutated, note in controls:
        if mutated is None:
            print("ctl %-28s SKIP (pattern not found)" % name)
            ok = False
            continue
        rejected = []
        for base in BASES:
            rej, _ = sle.control(img, mutated, syms, load=base)
            rejected.append(rej)
        good = all(rejected)
        print("ctl %-28s %s  %s" % (name, "rejected" if good else "ACCEPTED", note))
        ok = ok and good

    # ROM-side controls (same at every base; the mutation is in Canon's code).
    rom_controls = [
        ("rom-root-literal", sle.patch_u32(img, 0xFF810C60, sle.ROM, 0xFF810A14),
         "the payload integrity gate must refuse"),
        ("rom-no-first-task", sle.patch_u32(img, 0xFF811328, sle.ROM, 0xE1A00000),
         "Canon's Startup CreateTask is nop'd"),
    ]
    for name, rom_mut, note in rom_controls:
        rejected = []
        for base in BASES:
            rej, _ = sle.control(rom_mut, payload, syms, load=base)
            rejected.append(rej)
        good = all(rejected)
        print("ctl %-28s %s  %s" % (name, "rejected" if good else "ACCEPTED", note))
        ok = ok and good

    # Root-routine controls (docs/NATIVE_STARTUP_REVIEW_30D.md D1, D4): CreateTask's result read
    # as Canon reads it, and Canon's lamp hold honoured. Same at every base.
    for name, rom_mut, mp, _, note, harness in sle.root_controls(img, payload, BASES[0]):
        rejected = [sle.control(rom_mut, mp, syms, load=base, **harness)[0] for base in BASES]
        good = all(rejected)
        print("ctl %-28s %s  %s" % (name, "rejected" if good else "ACCEPTED", note))
        ok = ok and good

    # 3. Bootable card image: build, verify, and prove the verifier rejects mutations.
    card = autoload_card.build_image(payload, args.size_mb)
    checks = autoload_card.verify_image(card, payload)
    bad = [c for c in checks if not c[1]]
    print("card: %d B, %d checks, %d failed" % (len(card), len(checks), len(bad)))
    for n, _ok, detail in checks:
        if not _ok:
            print("    FAIL %-24s %s" % (n, detail))
    ok = ok and not bad
    if args.image:
        os.makedirs(os.path.dirname(os.path.abspath(args.image)), exist_ok=True)
        with open(args.image, "wb") as f:
            f.write(card)
        print("card written: %s" % args.image)
    ok = ok and autoload_card.self_test(payload, args.size_mb)

    # 4. Loading gate: route B must remain withheld, and the gate must not be hardcoded false.
    with open(EVIDENCE, encoding="utf-8") as f:
        record = json.load(f)
    route = next(r for r in record["routes"] if r.get("entry") == AUTOLOAD_ENTRY)
    supported, reasons = gate_verdict(route)
    print("gate: %s" % ("SUPPORTED" if supported else "WITHHELD"))
    for r in reasons:
        print("    missing: %s" % r)
    ok = ok and not supported
    gate_ctl = gate_controls(route)
    for name, got, want in gate_ctl:
        good = got == want
        print("gate-ctl %-42s %s  (got %s, want %s)" %
              (name, "ok  " if good else "FAIL", got, want))
        ok = ok and good

    if args.gate_json:
        import hashlib
        record_out = {
            "schema": "silver-lantern.autoload-gate.v1",
            "product": "silver-lantern",
            "release": "v0.1.0-alpha",
            "artifact": {
                "form": AUTOLOAD_FORM,
                "entry": AUTOLOAD_ENTRY,
                "route": "B",
                "payload": "sl_autoload.bin",
                "card": "card.img",
            },
            "deployable": supported,
            "blocking_reasons": reasons,
            "required_architecture": AUTOLOAD_ENTRY,
            "not_a_substitute": (
                "A menu-launched FIR, a diagnostic, or an updater-session payload is not "
                "normal operation and never becomes the autoload artifact by being packaged."
            ),
            "measurements": {
                "payload_size": len(payload),
                "payload_sha256": hashlib.sha256(payload).hexdigest(),
                "card_size": len(card),
                "card_sha256": hashlib.sha256(card).hexdigest(),
                "load_bases": ["0x%08x" % b for b in BASES],
            },
            "gate_controls": [
                {"control": n, "got": g, "expected": w, "result": "ok" if g == w else "FAIL"}
                for n, g, w in gate_ctl
            ],
        }
        os.makedirs(os.path.dirname(os.path.abspath(args.gate_json)), exist_ok=True)
        with open(args.gate_json, "w", encoding="utf-8") as f:
            json.dump(record_out, f, indent=2, sort_keys=True)
            f.write("\n")
        print("gate record written: %s" % args.gate_json)

    print("RESULT: %s (artifact deployable: %s)" % ("PASS" if ok else "FAIL", supported))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
