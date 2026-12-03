#!/usr/bin/env python3
"""Build, gate and record the Silver Lantern freestanding ARM runtime.

This is the driver for `arm_alpha/freestanding/`: one armv5te soft-float ELF linked
`-nostdlib` with the target support in that directory (mem/str/format, pow, verification
console, startup) and nothing else.  The image contains the portable product, the emulated
30D platform and the canonical Silver Lantern GUI; storage is not simulated in this image,
so the concurrent policy withholds every file capability and Live View/Fusion stay disabled.

What it proves (offline only):
  * ELF and initialisation: static ET_EXEC, EABI5 soft-float, `_start` entry, no dynamic
    section, no interpreter, no relocations.
  * Complete dependency closure: no undefined symbols; only `libgcc.a` archive members; no
    libc, libm, crt0, rdimon or semihosting; every target-support definition comes from
    `ft_libc.o`/`ft_math.o`/`ft_console.o`; the product closure (PORTABLE objects alone, no
    library) needs only the classified target helpers and never the verification console.
  * Memory: text/data/bss ceilings; no allocator in the image; the declared 64 KiB reserve
    and the session fit; the emulated device state is reported separately.
  * Stack: the declared 8 KiB static stack, the worst linked frame and a static call-chain
    lower bound from `_start` and the product entry points (indirect service calls and
    interrupt nesting are not counted).
  * Behaviour: the image runs under qemu-arm user mode and the host reference run over the
    same sources produces byte-identical transcript and canonical LCD frame; 49 checks.
  * Reproducibility: two builds in separate directories are byte-identical.
  * Unsupported features disabled: no CF emulator, no card, no file service, no heap, no
    standalone/updater GUI; Live View and Fusion are disabled with a reason.
  * Negative controls: each gate has a mutant it must reject.

Run from the repository root through WSL/Linux:

    python3 tools/freestanding_check.py --gate-only
    python3 tools/freestanding_check.py --controls
    python3 tools/freestanding_check.py --record --require-clean

Nothing here is a firmware image, a payload or a camera claim: the platform below the
contract is SIMULATED (docs/FREESTANDING_RUNTIME.md).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
FT = REPO / "arm_alpha" / "freestanding"
BUDGET_FILE = FT / "budgets.json"
RECORD_DIR = REPO / "release" / "arm-freestanding" / "v0.1.0-alpha"
VERSION_FILE = REPO / "VERSION"

sys.path.insert(0, str(REPO / "tools"))
import arm_alpha_build as ab  # noqa: E402  (reuse the ELF parser and product-closure gate)

CROSS = os.environ.get("CROSS", "arm-none-eabi-")
CC = os.environ.get("CC", "cc")
QEMU = os.environ.get("QEMU_ARM", "qemu-arm")
QEMU_CPU = "arm926"
READELF = CROSS + "readelf"
NM = CROSS + "nm"
SIZE = CROSS + "size"
OBJDUMP = CROSS + "objdump"
OBJCOPY = CROSS + "objcopy"
HOSTBIN = "sl_rt_ft_host"
ARMBIN = "sl_rt_ft.elf"
FRAME_MARKER = b"---FRAME---\n"

ARM_CFLAGS = [
    "-march=armv5te", "-marm", "-mfloat-abi=soft", "-ffreestanding", "-fno-builtin",
    "-fno-pie", "-ffunction-sections", "-fdata-sections", "-fstack-usage",
    "-O2", "-std=c99", "-Wall", "-Wextra", "-Wno-unused-parameter",
]
ARM_LDFLAGS = [
    "-nostdlib", "-nostartfiles", "-no-pie", "-Wl,-T,link.ld", "-Wl,--gc-sections",
    "-Wl,--build-id=none",
]
CPPFLAGS = [
    "-DSL_ENGINE_NO_HOST_IO", "-I" + str(FT), "-I" + str(REPO / "runtime"),
    "-I" + str(REPO / "gui"), "-I" + str(REPO / "engine" / "src"),
    "-I" + str(REPO / "engine"), "-I" + str(REPO / "payload" / "text"),
]

FORBIDDEN_SYMBOLS = re.compile(
    r"^(fopen|fclose|fflush|fread|fwrite|fseek|ftell|ferror|malloc|calloc|realloc|free|"
    r"_sbrk|_impure_ptr|__errno|errno|environ|system|popen|execv|execve|execl|execlp|"
    r"mount|chmod|truncate|symlink|_write|_read|_open|_close|_lseek|_unlink|_rename|"
    r"__libc_\w+)$"
)
FORBIDDEN_ARCHIVE = re.compile(r"(libc\.a|libm\.a|rdimon|crt0|crti|crtn|nosys)")
ALLOWED_ARCHIVE = re.compile(r"libgcc\.a")
SUPPORT_OBJECTS = ("ft_libc.o", "ft_math.o", "ft_console.o")
PRODUCT_SUPPORT = {
    "ft_libc.o": {"memcpy", "memmove", "memset", "memcmp", "strchr", "strcmp", "strncmp",
                  "strlen", "strncpy", "strpbrk", "abs", "snprintf", "vsnprintf",
                  "sl_ft_printf", "printf"},
    "ft_math.o": {"pow"},
    "ft_console.o": {"sl_ft_console_write", "sl_ft_console_str", "sl_ft_exit"},
}
STACK_ROOTS = ["_start", "sl_cx_iterate", "sl_cx_notify", "sl_cx_filter_key", "sl_cx_jump",
               "sl_cx_power_off", "sl_30d_capture_signal", "sl_30d_init", "sl_30d_shutdown",
               "sl_rt_step", "sl_rt_submit_develop", "sl_rt_shutdown", "sl_gui_render"]
PRODUCT_CONSOLE = {"sl_ft_console_write", "sl_ft_console_str", "sl_ft_exit"}


# --------------------------------------------------------------------------------------
# helpers
# --------------------------------------------------------------------------------------

def read(cmd: list, cwd: Path | None = None) -> str:
    return ab.read(cmd)


def run(cmd: list, cwd: Path | None = None, env: dict | None = None, check: bool = True):
    return ab.run(cmd, cwd=cwd, env=env, check=check)


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def iso_utc(epoch: str) -> str:
    return ab.iso_utc(epoch)


def source_epoch() -> str:
    return ab.source_date_epoch()


def git_state() -> dict:
    git = ab.GIT
    def g(*args):
        return ab.run([git, *args], check=False).stdout.strip()
    return {
        "commit": g("rev-parse", "HEAD"),
        "branch": g("rev-parse", "--abbrev-ref", "HEAD"),
        "clean": g("status", "--porcelain") == "",
        "describe": g("describe", "--always", "--dirty"),
    }


def make_list(text: str, name: str) -> list[str]:
    lines = text.splitlines()
    for i, line in enumerate(lines):
        m = re.match(rf"^{re.escape(name)}\s*:=(.*)$", line)
        if not m:
            continue
        out: list[str] = []
        chunk = m.group(1)
        while True:
            cont = chunk.rstrip().endswith("\\")
            out.append(chunk.rstrip().rstrip("\\").strip())
            if not cont:
                break
            i += 1
            chunk = lines[i]
        return " ".join(out).split()
    raise SystemExit(f"{name} not found")


def link_lists() -> dict:
    alpha = (REPO / "arm_alpha" / "Makefile").read_text()
    ft = (FT / "Makefile").read_text()
    alpha_portable = make_list(alpha, "PORTABLE")
    ft_portable = make_list(ft, "PORTABLE")
    if alpha_portable != ft_portable:
        missing = sorted(set(alpha_portable) ^ set(ft_portable))
        raise SystemExit("freestanding PORTABLE list drifted from arm_alpha/Makefile: "
                         + ", ".join(missing))
    emulated = make_list(ft, "EMULATED")
    support = make_list(ft, "SUPPORT")
    math = make_list(ft, "MATH")
    if "sl_cf_emu.c" in emulated:
        raise SystemExit("storage backend must not be part of the freestanding image")
    return {"PORTABLE": ft_portable, "EMULATED": emulated, "SUPPORT": support, "MATH": math,
            "ALL": ["start.S"] + ft_portable + emulated + support + math}


def object_list(build_dir: Path) -> list[Path]:
    lists = link_lists()
    names = ["start.o"] + [s[:-2] + ".o" for s in lists["PORTABLE"] + lists["EMULATED"]
                           + lists["SUPPORT"] + lists["MATH"]]
    return [build_dir / n for n in names]


def build(build_dir: Path, target: str = "arm", env_extra: dict | None = None) -> None:
    env = dict(os.environ)
    env["SOURCE_DATE_EPOCH"] = source_epoch()
    if env_extra:
        env.update(env_extra)
    run(["make", "-C", str(FT), target, "BUILD=" + str(build_dir),
         "HOSTBUILD=" + str(build_dir.with_name(build_dir.name + "-host"))], env=env)


def compile_mutant(src: Path, out: Path, defines: list[str] | None = None) -> None:
    cmd = [CROSS + "gcc", *ARM_CFLAGS, *CPPFLAGS, *(defines or []), "-c", str(src), "-o", str(out)]
    run(cmd, cwd=FT)


def relink(objects: list[Path], out: Path, extra: list[str] | None = None,
           extra_objects: list[Path] | None = None, map_path: Path | None = None) -> None:
    cmd = [CROSS + "gcc", *ARM_CFLAGS, *ARM_LDFLAGS]
    if map_path:
        cmd.append("-Wl,-Map=" + str(map_path))
    cmd += ["-o", str(out), *[str(o) for o in objects],
            *[str(o) for o in (extra_objects or [])], "-lgcc", *(extra or [])]
    run(cmd, cwd=FT)


# --------------------------------------------------------------------------------------
# gates
# --------------------------------------------------------------------------------------

def elf_gates(elf: "ab.Elf", gate: "ab.Gate") -> None:
    print("ELF and initialisation")
    gate.check(re.search(r"^\s*Class:\s+ELF32$", elf.header, re.M) is not None and
               re.search(r"^\s*Machine:\s+ARM$", elf.header, re.M) is not None,
               "ELF32 ARM")
    gate.check(re.search(r"^\s*Type:\s+EXEC\b", elf.header, re.M) is not None,
               "ET_EXEC image linked at its load address")
    gate.check("Version5 EABI" in elf.header and "soft-float ABI" in elf.header,
               "EABI5, soft-float ABI")
    gate.check("There is no dynamic section" in elf.dynamic and "NEEDED" not in elf.dynamic,
               "no dynamic section and no DT_NEEDED")
    gate.check(not re.search(r"^\s*INTERP\b", elf.segments, re.M), "no program interpreter")
    gate.check("There are no relocations in this file." in elf.relocs,
               "no REL/RELA relocations (no runtime relocation needed)")
    gate.check(not elf.undefined, "no undefined symbols")
    start = elf.symbols.get("_start")
    gate.check(start is not None and start[1] == elf.entry, "entry point is _start")
    gate.check("Tag_CPU_arch: v5TE" in elf.attributes, "ARMv5TE code generation")
    gate.check("Tag_ABI_VFP_args" not in elf.attributes, "no VFP argument ABI (soft-float)")
    gate.check("__libc_init_array" not in elf.symbols,
               "no hosted C runtime initialiser (freestanding _start does .bss)")
    gate.check("sl_gui_render" in elf.symbols and "sl_gui_init" in elf.symbols,
               "the canonical GUI model and renderer are linked")
    gate.check(elf.section(".stack") is not None and elf.section(".stack")["size"] == 8192,
               "the declared 8 KiB static stack section exists")
    gate.check(elf.section(".stack_guard") is not None and
               elf.section(".stack_guard")["size"] == 64,
               "the stack guard section exists")


def image_closure_gates(elf: "ab.Elf", map_path: Path | None, gate: "ab.Gate") -> dict:
    print("dependency closure (image)")
    gate.check(not elf.undefined, "the image has no undefined symbols")
    map_text = map_path.read_text(errors="replace") if map_path and map_path.is_file() else ""
    archives = sorted(set(re.findall(r"([A-Za-z0-9_.+-]+\.a)\(", map_text)))
    gate.check(all(ALLOWED_ARCHIVE.search(a) for a in archives) and bool(archives),
               "archive members are the compiler runtime only", ", ".join(archives) or "none")
    bad_archives = sorted(a for a in archives if FORBIDDEN_ARCHIVE.search(a))
    gate.check(not bad_archives, "no libc, libm, rdimon or crt archive", ", ".join(bad_archives))
    gate.check("semihosting" not in map_text.lower() and "rdimon" not in map_text.lower(),
               "no semihosting/rdimon member in the link map")
    names = set(elf.symbols)
    forbidden = sorted(n for n in names if FORBIDDEN_SYMBOLS.match(n))
    gate.check(not forbidden, "no hosted stdio, allocator, error or syscall symbol",
               ", ".join(forbidden))
    return {"archives": archives}


def support_gates(build_dir: Path, gate: "ab.Gate") -> None:
    defined = {}
    for obj in SUPPORT_OBJECTS:
        p = build_dir / obj
        if p.is_file():
            for line in read([NM, "--defined-only", str(p)]).splitlines():
                parts = line.split()
                if len(parts) == 3 and parts[1] in "TtWwDdBbRr":
                    defined.setdefault(parts[2], set()).add(obj)
    for obj, wanted in PRODUCT_SUPPORT.items():
        missing = sorted(s for s in wanted if s not in defined or obj not in defined[s])
        gate.check(not missing, f"{obj} defines its target-support set", ", ".join(missing))
    gate.check(not (PRODUCT_CONSOLE - set(defined)),
               "the verification console is defined at all")
    gate.check(all(defined.get(s) == {"ft_console.o"} for s in PRODUCT_CONSOLE),
               "the console is in ft_console.o only")


def closure_gates(elf: "ab.Elf", build_dir: Path, gate: "ab.Gate") -> dict:
    map_files = sorted(build_dir.glob("*.map"))
    info_image = image_closure_gates(elf, map_files[0] if map_files else None, gate)
    print("dependency closure (target support and product)")
    support_gates(build_dir, gate)

    # Reuse the accepted product-closure gate over PORTABLE objects alone from the product
    # entry points.  abs is an additional classified target helper for this build.
    if "target-support" not in ab.PRODUCT_EXTERNAL:
        ab.PRODUCT_EXTERNAL["target-support"] = re.compile(r"^abs$")
    info = ab.product_closure_gate(build_dir, gate)
    undefined = set()
    pc = build_dir / "product_closure.elf"
    if pc.is_file():
        undefined = {ln.split()[-1] for ln in read([NM, "-u", str(pc)]).splitlines() if ln.split()}
    gate.check(not (PRODUCT_CONSOLE & undefined),
               "the product closure never reaches the verification console",
               ", ".join(sorted(PRODUCT_CONSOLE & undefined)))
    gate.check("pow" in set(info.get("external", {}).get("libm", [])) or
               "pow" in set(info.get("external", {}).get("target-support", [])),
               "pow is the classified math dependency supplied by target support")
    return {**info, "archives": info_image["archives"]}


def memory_gates(elf: "ab.Elf", build_dir: Path, limits: dict, gate: "ab.Gate") -> dict:
    print("memory")
    text = sum(s["size"] for s in elf.sections
               if "A" in s["flags"] and "W" not in s["flags"] and s["type"] != "NOBITS")
    data = sum(s["size"] for s in elf.sections
               if "A" in s["flags"] and "W" in s["flags"] and s["type"] != "NOBITS")
    bss = sum(s["size"] for s in elf.sections
              if "A" in s["flags"] and "W" in s["flags"] and s["type"] == "NOBITS"
              and s["name"] not in (".stack", ".stack_guard"))
    totals = {"text_bytes": text, "data_bytes": data, "bss_bytes": bss,
              "static_total_bytes": text + data + bss}
    for key, label in (("text_bytes", "text"), ("data_bytes", "data"),
                       ("bss_bytes", "BSS"), ("static_total_bytes", "static total")):
        gate.check(totals[key] <= limits[key], f"{label} {totals[key]:,} B <= {limits[key]:,} B")
    stack_section = elf.section(".stack")
    guard_section = elf.section(".stack_guard")
    size = stack_section["size"] if stack_section else 0
    guard = guard_section["size"] if guard_section else 0
    gate.check(size + guard == limits["stack_bytes"] + 64,
               f"declared stack {size:,} B + guard {guard} B")
    heap = sorted(n for n in elf.symbols if re.match(r"^(malloc|calloc|realloc|free|_sbrk)$", n))
    gate.check(not heap, "no allocator in the image", ", ".join(heap))
    device = {}
    for sym in ("g_emu", "g_stock", "g_co", "g_ad", "g_pf", "g_cx", "g_expect"):
        for line in read([NM, "-S", "--defined-only", str(elf.path)]).splitlines():
            parts = line.split()
            if len(parts) >= 4 and parts[3] == sym:
                try:
                    device[sym] = int(parts[1], 16)
                except ValueError:
                    pass
    gate.check(device.get("g_emu", 0) > 100_000,
               "the emulated 30D device state is present and attributed",
               f"g_emu={device.get('g_emu', 0):,} B")
    gate.check(device.get("g_emu", 0) <= 200_000, "emulated device state stays bounded")
    print(f"  product instances and harness state: "
          + ", ".join(f"{k}={v:,} B" for k, v in sorted(device.items())))
    return {**totals, "stack_bytes": size, "guard_bytes": guard, "sections": device}


def stack_gates(build_dir: Path, elf: "ab.Elf", limits: dict, gate: "ab.Gate",
                frame_limit: int | None = None, chain_limit: int | None = None) -> dict:
    print("stack")
    frames: dict[str, int] = {}
    for su in sorted(build_dir.glob("*.su")):
        for line in su.read_text(errors="replace").splitlines():
            p = line.split("\t")
            if len(p) < 2:
                continue
            try:
                n = int(p[1])
            except ValueError:
                continue
            fn = p[0].split(":")[-1]
            frames[fn] = max(frames.get(fn, 0), n)
    linked = {name: n for name, n in frames.items() if name in elf.symbols}
    if not linked:
        gate.fail("stack usage read from .su files", "no linked function matched")
        return {}
    worst_name, worst = max(linked.items(), key=lambda kv: kv[1])
    limit = frame_limit or limits["stack_frame_bytes"]
    gate.check(worst <= limit, f"max linked frame {worst} B ({worst_name}) <= {limit} B")

    edges: dict[str, set[str]] = {}
    cur = None
    for line in read([OBJDUMP, "-d", str(elf.path)]).splitlines():
        m = re.match(r"^[0-9a-f]+ <(.+)>:$", line)
        if m:
            cur = m.group(1)
            edges.setdefault(cur, set())
            continue
        if cur:
            m = re.search(r"\bbl?\s+[0-9a-f]+ <([^>]+)>", line)
            if m and m.group(1) in elf.symbols:
                edges[cur].add(m.group(1))
    memo: dict[str, tuple[int, list[tuple[str, int]]]] = {}

    def chain(fn: str, stack: tuple[str, ...] = ()) -> tuple[int, list[tuple[str, int]]]:
        if fn in memo:
            return memo[fn]
        if fn in stack:
            return (0, [])
        frame = linked.get(fn, 0)
        best = (frame, [(fn, frame)])
        for callee in sorted(edges.get(fn, ())):
            sub, path = chain(callee, stack + (fn,))
            if frame + sub > best[0]:
                best = (frame + sub, [(fn, frame)] + path)
        memo[fn] = best
        return best

    rows = {}
    max_chain = (0, "", [])
    for root in STACK_ROOTS:
        if root not in elf.symbols:
            continue
        n, path = chain(root)
        rows[root] = n
        if n > max_chain[0]:
            max_chain = (n, root, path)
    print("  worst linked static chains (direct calls only; indirect not counted):")
    for root, n in sorted(rows.items(), key=lambda kv: -kv[1])[:6]:
        print(f"    {n:5d} B from {root}")
    lim = chain_limit or limits["stack_chain_bytes"]
    gate.check(max_chain[0] + 256 <= lim,
               f"worst chain {max_chain[0]:,} B ({max_chain[1]}) + 256 B margin <= {lim:,} B")
    gate.check(max_chain[0] + 256 <= limits["stack_bytes"],
               f"worst chain fits the declared {limits['stack_bytes']:,} B stack")
    return {"worst_frame": worst, "worst_frame_function": worst_name,
            "chains": rows, "worst_chain": max_chain[0], "worst_chain_root": max_chain[1],
            "chain_path": max_chain[2], "indirect_calls_not_counted": True}


def run_image(elf: Path, out_path: Path) -> tuple[int, bytes]:
    proc = subprocess.run([QEMU, "-cpu", QEMU_CPU, str(elf)],
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    out_path.write_bytes(proc.stdout)
    return proc.returncode, proc.stdout


def run_host(binary: Path, out_path: Path) -> tuple[int, bytes]:
    proc = subprocess.run([str(binary)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    out_path.write_bytes(proc.stdout)
    return proc.returncode, proc.stdout


PPM_HEADER = b"P6\n320 240\n255\n"


def frame_of(stdout: bytes) -> bytes:
    idx = stdout.find(FRAME_MARKER)
    if idx < 0:
        return b""
    start = idx + len(FRAME_MARKER)
    return stdout[start:start + len(PPM_HEADER) + 320 * 240 * 3]


def behaviour_gates(elf: Path, host: Path, work: Path, gate: "ab.Gate") -> dict:
    print("behaviour (qemu-arm user mode and the host reference)")
    arm_rc, arm_out = run_image(elf, work / "arm.txt")
    host_rc, host_out = run_host(host, work / "host.txt")
    gate.check(arm_rc == 0, "the freestanding ARM image exits 0")
    gate.check(host_rc == 0, "the host reference exits 0")
    arm_text = arm_out.decode(errors="replace")
    m = re.search(r"FT_RESULT checks=(\d+) failures=(\d+) status=(\w+)", arm_text)
    gate.check(m is not None and m.group(3) == "OK" and m.group(2) == "0",
               "the image reports FT_RESULT OK", m.group(0) if m else "missing")
    checks = int(m.group(1)) if m else 0
    gate.check(checks >= 45, f"the image ran {checks} checks (>= 45)")
    gate.check(arm_out == host_out, "ARM image and host reference are byte-identical")
    frame = frame_of(arm_out)
    gate.check(frame.startswith(PPM_HEADER), "the frame is a 320x240 P6 image")
    gate.check(len(frame) == len(PPM_HEADER) + 320 * 240 * 3,
               "the frame has exactly 320x240 RGB pixels")
    gate.check(len(set(frame[len(PPM_HEADER):])) >= 4,
               "the frame is the rendered GUI, not a blank fill",
               f"{len(set(frame[len(PPM_HEADER):]))} distinct byte values")
    accepted_sums = REPO / "release" / "arm" / "v0.1.0-alpha" / "SHA256SUMS"
    accepted = None
    if accepted_sums.is_file():
        m2 = re.search(r"([0-9a-f]{64})\s+\S*ALPHA_30D_LCD\.PPM",
                       accepted_sums.read_text(errors="replace"))
        accepted = m2.group(1) if m2 else None
    gate.check(accepted is not None and accepted == sha256_bytes(frame),
               "the frame equals the accepted alpha's canonical LCD frame",
               (accepted or "not recorded"))
    gate.check("no card: one presence probe" in arm_text,
               "storage is disabled: no card and no filesystem")
    gate.check("policy withholds every file capability" in arm_text,
               "the policy withholds every file capability")
    gate.check("Live View is disabled with a reason" in arm_text,
               "Live View is disabled with a reason")
    gate.check("Fusion is disabled with a reason" in arm_text,
               "Fusion is disabled with a reason")
    # Two runs must be identical (deterministic, no time/address input).
    _, arm_out2 = run_image(elf, work / "arm2.txt")
    gate.check(arm_out2 == arm_out, "two emulated runs are byte-identical")
    return {"checks": checks, "arm_rc": arm_rc, "host_rc": host_rc,
            "output_sha256": sha256_bytes(arm_out),
            "frame_sha256": sha256_bytes(frame), "bytes": len(arm_out)}


def unsupported_gates(elf: "ab.Elf", gate: "ab.Gate") -> None:
    print("unsupported features disabled / one canonical GUI")
    names = set(elf.symbols)
    gate.check(not any(n.startswith("sl_cf_emu_") for n in names),
               "no simulated CF backend is linked")
    gate.check("sl_alpha" not in names and "accept_minimal" not in names,
               "the gate harness executables are not part of the runtime")
    gate.check("sl_gui_render_ppm" not in names, "the host PPM helper is not linked")
    gate.check("sl_gui_render" in names and "sl_gui_init" in names,
               "the canonical GUI model and renderer are linked")
    entry = (FT / "ft_entry.c").read_text()
    gate.check("g_emu.card = 0;" in entry, "the entry declares no card")
    gate.check("sl_cf_emu" not in entry, "the entry does not include a storage backend")
    mk = (FT / "Makefile").read_text()
    gate.check("sl_cf_emu.c" not in make_list(mk, "EMULATED"),
               "the freestanding link set excludes the CF emulator")


def reproducibility_gates(a: Path, b: Path, gate: "ab.Gate") -> dict:
    print("reproducibility")
    ha, hb = sha256_file(a), sha256_file(b)
    gate.check(ha == hb, "two builds in separate directories are byte-identical", ha[:16])
    return {"sha256": ha, "second_build_sha256": hb}


# --------------------------------------------------------------------------------------
# record
# --------------------------------------------------------------------------------------

def write_record(facts: dict) -> None:
    RECORD_DIR.mkdir(parents=True, exist_ok=True)
    epoch = facts["source_date_epoch"]
    build_info = {
        "schema": "silver-lantern.arm-freestanding-build-info.v1",
        "product": "silver-lantern",
        "version": VERSION_FILE.read_text().strip() if VERSION_FILE.is_file() else "unknown",
        "git_commit": facts["git"]["commit"],
        "git_branch": facts["git"]["branch"],
        "git_tree_clean": facts["git"]["clean"],
        "source_date_epoch": int(epoch),
        "build_time_utc": iso_utc(epoch),
        "target": "armv5te-soft-float",
        "link": "freestanding: -nostdlib -nostartfiles, no crt0/libc/libm/rdimon/semihosting",
        "toolchain": {
            "cross": read([CROSS + "gcc", "--version"]).splitlines()[0],
            "host": read([CC, "--version"]).splitlines()[0],
            "qemu": read([QEMU, "--version"]).splitlines()[0],
        },
        "flags": {"cflags": ARM_CFLAGS, "ldflags": ARM_LDFLAGS, "cppflags": CPPFLAGS},
        "deployable_firmware": False,
        "camera_claim": False,
        "note": "Offline verification image over SIMULATED services; not a payload, "
                "not deployable, no camera service body.",
    }
    budgets = json.loads(BUDGET_FILE.read_text())
    manifest = {
        "schema": "silver-lantern.arm-freestanding-manifest.v1",
        "image": ARMBIN,
        "elf_sha256": facts["reproducibility"]["sha256"],
        "elf_bytes": facts["elf_bytes"],
        "text_bytes": facts["memory"]["text_bytes"],
        "data_bytes": facts["memory"]["data_bytes"],
        "bss_bytes": facts["memory"]["bss_bytes"],
        "stack_bytes": facts["memory"]["stack_bytes"],
        "stack_guard_bytes": facts["memory"]["guard_bytes"],
        "worst_linked_frame_bytes": facts["stack"]["worst_frame"],
        "worst_linked_frame_function": facts["stack"]["worst_frame_function"],
        "worst_static_chain_bytes": facts["stack"]["worst_chain"],
        "worst_static_chain_root": facts["stack"]["worst_chain_root"],
        "undefined_symbols": 0,
        "archive_members": facts["archives"],
        "checks": facts["behaviour"]["checks"],
        "output_sha256": facts["behaviour"]["output_sha256"],
        "frame_sha256": facts["behaviour"]["frame_sha256"],
        "unsupported_features": ["storage (no card, no file service)", "Live View", "Fusion"],
        "limits": budgets["limits"],
        "deployable_firmware": False,
    }
    (RECORD_DIR / "BUILD_INFO.json").write_text(json.dumps(build_info, indent=2) + "\n")
    (RECORD_DIR / "MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n")
    (RECORD_DIR / "BUDGETS.json").write_text(json.dumps(budgets, indent=2) + "\n")
    sums = []
    for name in ("BUILD_INFO.json", "MANIFEST.json", "BUDGETS.json"):
        sums.append(f"{sha256_file(RECORD_DIR / name)}  {name}")
    for name in ("LICENSE", "THIRD_PARTY_LICENSES.md", "VERSION"):
        p = REPO / name
        if p.is_file():
            shutil.copyfile(p, RECORD_DIR / name)
            sums.append(f"{sha256_file(p)}  {name}")
    (RECORD_DIR / "SHA256SUMS").write_text("\n".join(sums) + "\n")


# --------------------------------------------------------------------------------------
# flows
# --------------------------------------------------------------------------------------

def build_both(work: Path) -> tuple[Path, Path, Path, Path]:
    a = work / "a"
    ahost = work / "a-host"
    b = work / "b"
    build(a, "arm")
    build(a, "host")
    build(b, "arm")
    return a / ARMBIN, ahost / HOSTBIN, b / ARMBIN, a


def gate_all(work: Path, require_clean: bool) -> dict:
    lists = link_lists()
    if require_clean and not git_state()["clean"]:
        raise SystemExit("working tree is not clean; commit before recording")
    gate = ab.Gate()
    print("build")
    elf_a, host_a, elf_b, build_dir = build_both(work)
    print(f"  built {elf_a.relative_to(work)} and {host_a.relative_to(work)}")
    print(f"  second build {elf_b.relative_to(work)}")

    elf = ab.Elf(elf_a)
    elf_gates(elf, gate)
    closure = closure_gates(elf, build_dir, gate)
    limits = json.loads(BUDGET_FILE.read_text())["limits"]
    memory = memory_gates(elf, build_dir, limits, gate)
    stack = stack_gates(build_dir, elf, limits, gate)
    behaviour = behaviour_gates(elf_a, host_a, work, gate)
    unsupported_gates(elf, gate)
    repro = reproducibility_gates(elf_a, elf_b, gate)

    map_text = sorted(build_dir.glob("*.map"))[0].read_text(errors="replace")
    archives = sorted(set(re.findall(r"([A-Za-z0-9_.+-]+\.a)\(", map_text)))
    facts = {
        "git": git_state(),
        "source_date_epoch": source_epoch(),
        "lists": lists,
        "elf_bytes": elf_a.stat().st_size,
        "memory": memory,
        "stack": stack,
        "closure": {"product_text_bytes": closure.get("text_bytes"),
                    "product_bss_bytes": closure.get("bss_bytes"),
                    "external": closure.get("external")},
        "archives": archives,
        "behaviour": behaviour,
        "reproducibility": repro,
        "checks_failures": gate.failures,
    }
    return facts


def controls(work: Path) -> int:
    """Each positive gate has a mutant it must reject."""
    print("negative controls (each mutant must be rejected)")
    lists = link_lists()
    normal_build = work / "normal"
    build(normal_build, "arm")
    build(normal_build, "host")
    objects = object_list(normal_build)
    limits = json.loads(BUDGET_FILE.read_text())["limits"]
    results = []

    def expect(label: str, rejected: bool, detail: str = "") -> None:
        results.append(rejected)
        print(f"  [{'ok' if rejected else 'FAIL'}] {label}{(': ' + detail) if detail else ''}")

    # 1. A hosted allocator dependency.
    src = work / "mutant_malloc.c"
    src.write_text("extern void *malloc(unsigned long);\n"
                   "void *mutant_dep(unsigned long n) { return malloc(n); }\n")
    obj = work / "mutant_malloc.o"
    compile_mutant(src, obj)
    mut = work / "mutant_malloc.elf"
    relink(objects, mut, extra=["-Wl,--unresolved-symbols=ignore-all",
                                "-Wl,-u,mutant_dep"],
           extra_objects=[obj], map_path=work / "mutant_malloc.map")
    g = ab.Gate()
    elf_gates(ab.Elf(mut), g)
    image_closure_gates(ab.Elf(mut), work / "mutant_malloc.map", g)
    expect("hosted allocator dependency is rejected", g.failures > 0)

    # 2. Hosted libc/semihosting link.
    mut = work / "mutant_rdimon.elf"
    try:
        relink(objects, mut, extra=["-lc", "--specs=rdimon.specs"],
               map_path=work / "mutant_rdimon.map")
        g = ab.Gate()
        image_closure_gates(ab.Elf(mut), work / "mutant_rdimon.map", g)
        expect("libc/rdimon link is rejected", g.failures > 0)
    except ab.Failure:
        expect("libc/rdimon link is rejected", True, "link refused")

    # 3. A product closure that reaches the verification console.
    src = work / "mutant_console.c"
    src.write_text("extern void sl_ft_console_write(const char *, unsigned long);\n"
                   "void mutant_dep(void) { sl_ft_console_write(\"x\", 1); }\n")
    obj = work / "mutant_console.o"
    compile_mutant(src, obj)
    product_objects = [normal_build / o for o in
                       [s[:-2] + ".o" for s in lists["PORTABLE"]]]
    mut = work / "mutant_console.elf"
    cmd = [CROSS + "gcc", "-march=armv5te", "-marm", "-mfloat-abi=soft", "-nostdlib",
           "-nostartfiles", "-Wl,--gc-sections", "-Wl,-e,sl_cx_iterate",
           "-Wl,--unresolved-symbols=ignore-all", "-Wl,--no-warn-rwx-segments",
           "-Wl,--build-id=none", "-o", str(mut)]
    cmd += [f"-Wl,-u,{r}" for r in ab.PRODUCT_ROOTS] + [str(p) for p in product_objects] + [str(obj)]
    ab.run(cmd)
    undefined = [ln.split()[-1] for ln in read([NM, "-u", str(mut)]).splitlines() if ln.split()]
    ok, _detail, _classes = ab.check_product_closure(undefined)
    expect("product closure reaching the verification console is rejected", not ok)

    # 4. Budget and stack ceilings.
    elf = ab.Elf(normal_build / ARMBIN)
    g = ab.Gate()
    memory_gates(elf, normal_build, {**limits, "text_bytes": 1}, g)
    expect("text budget below the measured image is rejected", g.failures > 0)

    g = ab.Gate()
    stack_gates(normal_build, elf, limits, g, frame_limit=64)
    expect("a 64 B frame ceiling is rejected", g.failures > 0)
    g = ab.Gate()
    stack_gates(normal_build, elf, limits, g, chain_limit=512)
    expect("a 512 B chain ceiling is rejected", g.failures > 0)

    # 5. Non-reproducible images.
    mut = work / "mutant_repro.elf"
    shutil.copyfile(normal_build / ARMBIN, mut)
    with mut.open("ab") as f:
        f.write(b"control")
    g = ab.Gate()
    reproducibility_gates(normal_build / ARMBIN, mut, g)
    expect("a changed image fails reproducibility", g.failures > 0)

    # 6. Behavioural mutants: the entry must fail its own checks.
    entry_src = (FT / "ft_entry.c").read_text()

    def behavioural(label: str, text: str, needle: str, replacement: str) -> None:
        mutdir = work / ("mut_" + re.sub(r"\W+", "_", label))
        mutdir.mkdir(parents=True, exist_ok=True)
        src = mutdir / "ft_entry.c"
        if needle not in text:
            raise SystemExit(f"control seam missing: {needle!r}")
        src.write_text(text.replace(needle, replacement, 1))
        obj = mutdir / "ft_entry.o"
        compile_mutant(src, obj)
        objs = [o for o in object_list(normal_build) if o.name != "ft_entry.o"] + [obj]
        elf_m = mutdir / "sl_rt_ft.elf"
        relink(objs, elf_m, map_path=mutdir / "sl_rt_ft.map")
        rc, out = run_image(elf_m, mutdir / "run.txt")
        expect(label, rc != 0 and b"FAIL" in out and b"FT_RESULT" in out)

    behavioural("mutant: a card present is rejected",
                entry_src, "g_emu.card = 0;", "g_emu.card = 1;")
    behavioural("mutant: a corrupted LCD frame is rejected",
                entry_src, "    check(g_ad.present_calls > 0",
                "    g_emu.fb[0] ^= 0x0Fu;\n    check(g_ad.present_calls > 0")

    # 7. Live View / Fusion capability mutants in the canonical GUI model.
    model = (REPO / "gui" / "sl_gui_model.c").read_text()

    def gui_mutant(label: str, needle: str, replacement: str) -> None:
        mutdir = work / ("mut_" + re.sub(r"\W+", "_", label))
        mutdir.mkdir(parents=True, exist_ok=True)
        src = mutdir / "sl_gui_model.c"
        if needle not in model:
            raise SystemExit(f"control seam missing: {needle!r}")
        src.write_text(model.replace(needle, replacement, 1))
        obj = mutdir / "sl_gui_model.o"
        compile_mutant(src, obj)
        objs = [o for o in object_list(normal_build) if o.name != "sl_gui_model.o"] + [obj]
        elf_m = mutdir / "sl_rt_ft.elf"
        relink(objs, elf_m, map_path=mutdir / "sl_rt_ft.map")
        rc, out = run_image(elf_m, mutdir / "run.txt")
        expect(label, rc != 0 and b"FAIL" in out)

    gui_mutant("mutant: Live View advertised as supported is rejected",
               "app->live_view.supported = 0;", "app->live_view.supported = 1;")
    gui_mutant("mutant: Fusion advertised as available is rejected",
               "app->capabilities[SL_GUI_CAP_FUSION] = 0;",
               "app->capabilities[SL_GUI_CAP_FUSION] = 1;")

    passed = sum(1 for r in results if r)
    print(f"controls: {passed}/{len(results)} mutants rejected")
    return 0 if passed == len(results) else 1


def main() -> int:
    ap = argparse.ArgumentParser(description="build, gate and record the freestanding runtime")
    ap.add_argument("--gate-only", action="store_true", help="gates, no record")
    ap.add_argument("--controls", action="store_true", help="run the negative controls")
    ap.add_argument("--record", action="store_true", help="write the release records on success")
    ap.add_argument("--require-clean", action="store_true",
                    help="refuse to run unless the git tree is clean")
    args = ap.parse_args()

    work = Path(tempfile.mkdtemp(prefix="sl-ft-"))
    try:
        if args.controls:
            return controls(work)
        facts = gate_all(work, args.require_clean)
        print()
        print(f"checks: {facts['behaviour']['checks']}, failures: {facts['checks_failures']}")
        if facts["checks_failures"]:
            print("FREESTANDING GATE FAILED")
            return 1
        print("FREESTANDING GATE OK")
        print(f"  ELF sha256 {facts['reproducibility']['sha256']}")
        print(f"  text {facts['memory']['text_bytes']:,} B, data {facts['memory']['data_bytes']:,} B, "
              f"bss {facts['memory']['bss_bytes']:,} B, stack {facts['memory']['stack_bytes']:,} B")
        print(f"  worst linked frame {facts['stack']['worst_frame']} B "
              f"({facts['stack']['worst_frame_function']})")
        print(f"  worst static chain {facts['stack']['worst_chain']:,} B "
              f"({facts['stack']['worst_chain_root']})")
        print(f"  archives: {', '.join(facts['archives'])}")
        print(f"  checks: {facts['behaviour']['checks']}, transcript+frame identical on host and ARM")
        if args.record:
            if not facts["git"]["clean"]:
                print("refusing to record from a dirty tree", file=sys.stderr)
                return 1
            write_record(facts)
            print(f"  record written to {RECORD_DIR.relative_to(REPO)}")
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
