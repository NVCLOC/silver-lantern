#!/usr/bin/env python3
"""Map the EOS 30D 1.0.6 Live View and image-plane code for reverse engineering (read-only).

Scaffolding for docs/LIVE_VIEW_PLAN_30D.md, stage S0. For the terms below it reports:
  * Canon event procedures from firmware/stubs/eos30d_106.eventprocs.txt and their BL callers;
  * ROM strings, the code that loads each one through a literal pool, and that code's function.
It never writes the ROM. `--self-test` checks known facts on the real ROM and runs a negative
control: a copy with the Live View strings blanked must lose every one of those hits.

  python3 tools/lv_scan.py ROM [--out report.md]
  python3 tools/lv_scan.py ROM --self-test
"""
import argparse
from pathlib import Path
import re
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fw_analyze import FW  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
STUBS = ROOT / "firmware/stubs/eos30d_106.eventprocs.txt"
TERMS = re.compile(rb"Liveview|LiveView|LView|SetLv|LvFrame|TgTable|ImagePass|Mirror|Yuv|YUV|Vram|VRAM")
# Facts already recorded in RESEARCH.md section 3 and the event-procedure stubs.
KNOWN_PROCS = {"SetLvFrameRateTime": 0xFFA06068, "SelectTgTable": 0xFFB0B4D8}
KNOWN_STRINGS = ("LiveviewImagePass", "LView Sw")


def event_procs():
    procs = {}
    for line in STUBS.read_text(encoding="utf-8").splitlines():
        if line.startswith("#") or "\t" not in line:
            continue
        name, addr = line.split("\t")
        if TERMS.search(name.encode()):
            procs[name] = int(addr, 16)
    return procs


def strings(fw):
    """Printable NUL-terminated strings of 4+ bytes that contain a term."""
    for m in re.finditer(rb"[\x20-\x7e]{4,}\x00", fw.d):
        if TERMS.search(m.group()):
            yield fw.base + m.start(), m.group()[:-1].decode("ascii")


def scan(rom):
    fw = FW(str(rom))
    procs = []
    for name, addr in sorted(event_procs().items(), key=lambda kv: kv[1]):
        assert fw.inrange(addr), f"{name} handler {addr:#x} is outside the ROM"
        procs.append((name, addr, fw.bl_refs(addr)))
    found = []
    for addr, text in strings(fw):
        # shortcut: literal-pool loads only; ADR (add rX, pc, #imm) references are not followed.
        refs = fw.xrefs_to(addr)
        found.append((text, addr, [(r, fw.func_start(r)) for r in refs]))
    return procs, found


def report(procs, found):
    out = ["# EOS 30D 1.0.6 Live View and image-plane map (`tools/lv_scan.py`)", "",
           "Generated from the ROM. Addresses are facts; meanings are not traced yet (`[RE]` pending).", "",
           "## Event procedures", "", "| Name | Handler | BL callers |", "|---|---|---|"]
    for name, addr, callers in procs:
        out.append(f"| `{name}` | `0x{addr:08X}` | {', '.join(f'`0x{c:08X}`' for c in callers) or 'none (table only)'} |")
    out += ["", "## Strings loaded by code", "", "| String | Address | Loaded at (function) |", "|---|---|---|"]
    for text, addr, refs in found:
        if not refs:
            continue
        where = ", ".join(f"`0x{r:08X}` (`0x{f:08X}`)" if f else f"`0x{r:08X}`" for r, f in refs)
        out.append(f"| `{text.replace('|', '/')}` | `0x{addr:08X}` | {where} |")
    unref = sum(1 for _, _, refs in found if not refs)
    out += ["", f"{unref} further matching strings have no literal-pool load (ADR or data use).", ""]
    return "\n".join(out)


def self_test(rom):
    procs, found = scan(rom)
    names = {n: a for n, a, _ in procs}
    for name, addr in KNOWN_PROCS.items():
        assert names.get(name) == addr, f"event procedure {name} not at {addr:#x}"
    for want in KNOWN_STRINGS:
        assert any(want in t and refs for t, _, refs in found), f"no code loads a '{want}' string"
    # Negative control: blank the Live View strings in a copy; the scan must lose them.
    data = bytearray(Path(rom).read_bytes())
    for want in KNOWN_STRINGS:
        data = data.replace(want.encode(), b"_" * len(want))
    with tempfile.NamedTemporaryFile(suffix=".bin") as tmp:
        tmp.write(data)
        tmp.flush()
        _, blanked = scan(tmp.name)
    for want in KNOWN_STRINGS:
        assert not any(want in t for t, _, _ in blanked), f"control kept '{want}'"
    hits = sum(1 for _, _, refs in found if refs)
    print(f"self-test: PASS ({len(procs)} event procedures, {hits} code-loaded strings; "
          f"blanked-string control rejected)")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("rom", type=Path, help="item1_MAIN_FIRMWARE.bin (EOS 30D 1.0.6, base 0xFF810000)")
    ap.add_argument("--out", type=Path, help="write the Markdown report here")
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()
    if args.self_test:
        self_test(args.rom)
        return
    text = report(*scan(args.rom))
    if args.out:
        args.out.write_text(text, encoding="utf-8")
    else:
        print(text)


if __name__ == "__main__":
    main()
