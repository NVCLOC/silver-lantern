#!/usr/bin/env python3
"""Offline resource report for the portable Silver Lantern application.

Resolves the offline portions of SL-020..SL-023 (docs/ISSUES.md in the audit branch):

  SL-020  bounded work per cooperative step, host-measured only; physical timing unknown.
  SL-021  worst-case call-chain stack accounting over the real call graph, not a per-frame
          maximum; physical stack headroom stays unknown.
  SL-022  allocator churn and the budget boundary are re-run on this tree (make -C runtime
          test/controls); their numbers are quoted from that run, not re-derived here.
  SL-023  code, static memory, dynamic arenas, stack and simulator memory are reported
          separately, so emulator/harness bytes are never read as a camera requirement.

What is measured
  code        `.text` + `.rodata` per object, and per reached function for configurations
  static      `.data` + `.bss` per object (object granularity) plus the product instances
  arenas      session and per-job requirements, measured by tools/resource_probe.c driving
              the real runtime over the SIMULATED platform (host build)
  stack       worst static call chain per configuration, from `-fstack-usage` frames and
              `bl` relocations in the ARM objects; recursion and indirect calls are reported
              as unresolvable, never silently bounded

Configurations
  menu-only       the session and menu path with the develop/job-construction subtree cut;
                  this is an analysis configuration: the sources have no build switch for it
  photographic    the full product closure, including the develop job path

Nothing here assumes heap capacity: every arena is a requirement the platform must grant,
and the report says nothing about whether a camera can grant it.

Usage (through WSL/Linux, from the repository root):
    python3 tools/resource_report.py                # build and measure
    python3 tools/resource_report.py --no-build     # reuse arm_alpha/build and runtime/build
    python3 tools/resource_report.py --json out.json

GPLv2. Part of Silver Lantern.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import arm_alpha_build as alpha  # noqa: E402  (one parser for the build groups)

REPO = alpha.REPO
ARM_DIR = alpha.ARM_DIR
BUILD = ARM_DIR / "build"
ANALYSIS_BUILD = ARM_DIR / "build-analysis"
RUNTIME_DIR = REPO / "runtime"
PROFILES = REPO / "engine" / "profiles"
OBJDUMP = alpha.CROSS + "objdump"
ANALYSIS_FLAGS = "-fno-inline -fno-inline-small-functions -fno-inline-functions-called-once"

# Which section name prefix belongs to which loadable class in an object file.
CODE_SECTIONS = (".text", ".glue_7", ".vfp11_veneer")
RODATA_SECTIONS = (".rodata", ".ARM.extab", ".ARM.exidx")

PRODUCT_INSTANCES = ("g_ad", "g_pf", "g_cx", "g_rt")
DEVICE_INSTANCES = ("g_emu", "g_cf", "g_stock", "g_co")

# Per-function `.su` names carry a `.constprop`/`.isra`/`.part` suffix on the symbol but not
# always in the stack-usage record; match the symbol that starts with the recorded name.
SUFFIXES = (".constprop.", ".isra.", ".part.")

MENU_CUT = frozenset({"job_step", "job_start", "sl_rt_submit_develop"})


class ReportError(RuntimeError):
    pass


# --------------------------------------------------------------------------------------
# build
# --------------------------------------------------------------------------------------

def build_all(no_build: bool) -> None:
    if no_build:
        return
    alpha.run(["make", "-C", "arm_alpha", "arm"], cwd=REPO)
    # Analysis objects: same sources and flags, no inlining, so the call graph and the
    # stack chains follow source function boundaries. Never the production image.
    alpha.run(["make", "-C", "arm_alpha", "arm", "BUILD=build-analysis",
               f"ARM_ANALYSIS={ANALYSIS_FLAGS}"], cwd=REPO)
    alpha.run(["make", "-C", "runtime", "build/host/resource_probe"], cwd=REPO)


# --------------------------------------------------------------------------------------
# per-object section and symbol measurement
# --------------------------------------------------------------------------------------

def section_sizes(obj: Path, build: Path = BUILD) -> dict:
    """Loadable bytes in one object file, by class, from `size -A`."""
    out = alpha.read([alpha.SIZE, "-A", build / obj])
    sizes = {"text": 0, "rodata": 0, "data": 0, "bss": 0}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) < 2:
            continue
        name = parts[0]
        try:
            n = int(parts[1], 0)
        except ValueError:
            continue
        if name.startswith(CODE_SECTIONS):
            sizes["text"] += n
        elif name.startswith(RODATA_SECTIONS):
            sizes["rodata"] += n
        elif name.startswith(".data"):
            sizes["data"] += n
        elif name.startswith(".bss"):
            sizes["bss"] += n
    sizes["code"] = sizes["text"] + sizes["rodata"]
    sizes["static"] = sizes["data"] + sizes["bss"]
    return sizes


def defined_symbols(obj: Path, build: Path = BUILD) -> dict:
    """name -> (type, size) for the symbols one object defines."""
    out = alpha.read([alpha.NM, "--defined-only", "-S", "-P", build / obj])
    syms = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) < 4:
            continue
        name, typ, size = parts[0], parts[1], parts[3]
        try:
            syms[name] = (typ, int(size, 16))
        except ValueError:
            continue
    return syms


def parse_edges(obj: Path, owner: str, build: Path = BUILD) -> tuple[list, list]:
    """Call edges and indirect-call sites from the relocations in one object.

    `bl`/`blx` to a symbol becomes a resolved edge by symbol name; `blx reg` and `bx reg`
    (not `bx lr`) become indirect sites, because their callee is a run-time service pointer.
    objdump prints a relocation on the following line as `<offset>: R_ARM_CALL <symbol>`.
    """
    out = alpha.read([OBJDUMP, "-dr", build / obj])
    edges, indirect = [], []
    current = None
    for line in out.splitlines():
        stripped = line.strip()
        if stripped.startswith("Disassembly of section .text."):
            current = stripped.split(".text.", 1)[1].rstrip(":")
            continue
        tokens = stripped.split()
        if len(tokens) >= 3 and tokens[0].endswith(":") and tokens[1].startswith("R_ARM_"):
            kind, target = tokens[1], tokens[2]
            if kind in ("R_ARM_CALL", "R_ARM_JUMP24", "R_ARM_PC24", "R_ARM_PLT32"):
                target = target.split("+")[0]
                if current and target:
                    edges.append((current, target))
            continue
        m = re.match(r"^[0-9a-f]+:\s+[0-9a-f]+\s+(\w+)\s*(.*)$", stripped)
        if current and m:
            mnemonic, rest = m.group(1), m.group(2).strip()
            if mnemonic in ("blx", "bx"):
                reg = rest.split(",")[0].strip()
                if reg.startswith("r"):
                    indirect.append((current, f"{mnemonic} {reg}", owner))
    return edges, indirect


def stack_frames(build: Path = BUILD) -> dict:
    """frame bytes by function, from the `.su` records beside each ARM object."""
    frames = {}
    for su in sorted(build.glob("*.su")):
        for line in su.read_text(errors="replace").splitlines():
            parts = line.split("\t")
            if len(parts) < 3:
                continue
            name = parts[0].split(":")[-1]
            try:
                frames[name] = int(parts[1])
            except ValueError:
                continue
    return frames


def bind_frame(symbol: str, frames: dict) -> int | None:
    if symbol in frames:
        return frames[symbol]
    for suffix in SUFFIXES:
        base = symbol.split(suffix)[0]
        if base in frames and symbol.startswith(base):
            return frames[base]
    for name, n in frames.items():
        if symbol.startswith(name + "."):
            return n
    return None


# --------------------------------------------------------------------------------------
# call graph, configurations, stack chains
# --------------------------------------------------------------------------------------

def load_graph(module_by_obj: dict, build: Path = BUILD) -> dict:
    frames = stack_frames(build)
    edges, indirect = {}, []
    funcs = {}          # symbol -> {"obj", "size", "group"}
    rodata = {}         # symbol -> per-function rodata bytes
    module_rodata = {}  # obj -> rodata no function name covers
    for obj, group in module_by_obj.items():
        path = build / obj
        if not path.is_file():
            continue
        syms = defined_symbols(path, build)
        for name, (typ, size) in syms.items():
            if typ in ("T", "t", "W", "w"):
                funcs[name] = {"obj": obj, "size": size, "group": group}
        # Per-function rodata sections are named .rodata.<function>... in objects built with
        # -ffunction-sections/-fdata-sections; constant pools keep a non-function name.
        out = alpha.read([alpha.SIZE, "-A", path])
        section_rodata = {}
        for line in out.splitlines():
            parts = line.split()
            if len(parts) < 2 or not parts[0].startswith(".rodata"):
                continue
            try:
                n = int(parts[1], 0)
            except ValueError:
                continue
            section_rodata[parts[0]] = n
        per_func = 0
        for name in funcs:
            if funcs[name]["obj"] != obj:
                continue
            own = sum(n for sec, n in section_rodata.items()
                      if sec.startswith(".rodata." + name + "."))
            if own:
                rodata[name] = own
                per_func += own
        module_rodata[obj] = max(0, sum(section_rodata.values()) - per_func)
        e, ind = parse_edges(path, obj, build)
        for caller, callee in e:
            edges.setdefault(caller, []).append(callee)
        indirect.extend(ind)
    return {"frames": frames, "edges": edges, "indirect": indirect,
            "funcs": funcs, "rodata": rodata, "module_rodata": module_rodata}


def frame_of(symbol, graph) -> int:
    n = bind_frame(symbol, graph["frames"])
    return 0 if n is None else n


def reachable(roots, graph, cut=frozenset()) -> set:
    seen, stack = set(), list(roots)
    funcs = graph["funcs"]
    while stack:
        f = stack.pop()
        if f in seen or f not in funcs:
            continue
        seen.add(f)
        for callee in graph["edges"].get(f, ()):
            if callee in cut or callee in seen:
                continue
            if callee in funcs:
                stack.append(callee)
    return seen


def worst_chain(roots, graph, cut=frozenset()):
    """Longest static call chain (sum of frames) from any root.

    Cycles (recursion) and indirect calls make the numeric value a lower bound; both are
    returned so the caller can state that instead of hiding it.
    """
    memo, onpath, cycles = {}, set(), []

    def depth(f):
        if f in memo:
            return memo[f]
        if f in onpath:
            cycles.append(f)
            return 0
        onpath.add(f)
        best, best_callee = 0, None
        for callee in graph["edges"].get(f, ()):
            if callee in cut or callee not in graph["funcs"]:
                continue
            d = depth(callee)
            if d > best:
                best, best_callee = d, callee
        onpath.discard(f)
        value = frame_of(f, graph) + best
        memo[f] = value
        return value

    best_root, best = None, -1
    per_root = []
    for r in roots:
        if r not in graph["funcs"]:
            continue
        d = depth(r)
        per_root.append((r, d))
        if d > best:
            best_root, best = r, d
    per_root.sort(key=lambda item: (-item[1], item[0]))
    # Recover one chain with the same rule (deterministic: first callee reaching the max).
    chain = []
    f = best_root
    while f is not None:
        chain.append((f, frame_of(f, graph)))
        step = None
        for callee in graph["edges"].get(f, ()):
            if callee in cut or callee not in graph["funcs"]:
                continue
            if memo.get(callee, 0) == memo.get(f, 0) - frame_of(f, graph):
                step = callee
                break
        f = step
    seen = set()
    indirect_on_chain = []
    external_on_chain = set()
    chain_funcs = {fn for fn, _ in chain}
    for fn, _ in chain:
        for caller, insn, owner in graph["indirect"]:
            if caller == fn and fn not in seen:
                indirect_on_chain.append((fn, insn))
        seen.add(fn)
    for fn in chain_funcs:
        for callee in graph["edges"].get(fn, ()):
            if callee not in graph["funcs"]:
                external_on_chain.add(callee)
    return {"bytes": best, "root": best_root, "chain": chain, "per_root": per_root,
            "cycles": sorted(set(cycles)), "indirect_on_chain": indirect_on_chain,
            "external_on_chain": sorted(external_on_chain)}


def config_stats(roots, graph, cut=frozenset()) -> dict:
    reach = reachable(roots, graph, cut)
    code = sum(graph["funcs"][f]["size"] for f in reach)
    code += sum(graph["rodata"].get(f, 0) for f in reach)
    modules = sorted({graph["funcs"][f]["obj"] for f in reach})
    module_rodata = sum(graph["module_rodata"].get(o, 0) for o in modules)
    static = 0
    for obj, group in MODULES.items():
        if obj in modules:
            static += OBJECT_SIZES[obj]["static"]
    return {"functions": len(reach), "modules": modules,
            "code_function_bytes": code, "module_rodata_bytes": module_rodata,
            "code_bytes": code + module_rodata,
            "static_module_bytes": static,
            "indirect_reached": sorted({f"{fn}: {insn}" for fn, insn, owner
                                        in graph["indirect"]
                                        if fn in reach
                                        and graph["funcs"][fn]["group"] == "portable-runtime"}),
            "stack": worst_chain(roots, graph, cut)}


# --------------------------------------------------------------------------------------
# arenas
# --------------------------------------------------------------------------------------

def run_probe() -> dict:
    probe = RUNTIME_DIR / "build" / "host" / "resource_probe"
    if not probe.is_file():
        raise ReportError("resource_probe not built; run without --no-build")
    tmp = Path(tempfile.mkdtemp(prefix="sl_probe_"))
    try:
        for film in sorted(PROFILES.glob("*.film")):
            shutil.copy(film, tmp / film.name)
        fixture = os.environ.get("SL_TEST_CR2", "")
        cmd = [str(probe), str(tmp)] + ([fixture] if fixture else [])
        proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if proc.returncode != 0:
            raise ReportError(f"resource_probe failed:\n{proc.stdout}")
        facts = {}
        for line in proc.stdout.splitlines():
            if "=" not in line:
                continue
            key, value = line.strip().split("=", 1)
            try:
                facts[key] = int(value, 0)
            except ValueError:
                facts[key] = value
        return facts
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def align8(n: int) -> int:
    return (n + 7) & ~7


def verify_job_composition(facts: dict, slack: int = 64) -> list:
    """Recompose each measured job from its parts and compare with the runtime's own peak.

    The formula is the one in runtime/sl_runtime.c job_start; this check fails loudly if
    the probe and that formula drift apart, so the report cannot quietly quote a stale sum.
    `slack` is a parameter so the self-test can demonstrate that a one-byte change is caught.
    """
    problems = []
    film_sz = facts["sizeof.sl_film_t"]
    profile_sz = facts["sizeof.sl_profile_t"]
    for label in ("ppm3504", "ppm3596", "ppm8192", "cr2"):
        if f"job.{label}.peak" not in facts:
            continue
        w = facts[f"job.{label}.w"]
        need = (align8(facts[f"component.{label}.jpeg"])
                + align8(film_sz) + align8(profile_sz)
                + align8(facts[f"component.{label}.row"])
                + align8(facts[f"component.{label}.profile_text"])
                + align8(facts[f"component.{label}.nr"]))
        if facts.get(f"job.{label}.is_cr2"):
            need += facts[f"component.{label}.cr2src"]
        need += slack
        total = need + facts[f"component.{label}.film_stream"]
        if total != facts[f"job.{label}.peak"]:
            problems.append(f"{label}: composed {total} != measured "
                            f"{facts[f'job.{label}.peak']} (w={w})")
    return problems


# --------------------------------------------------------------------------------------
# report
# --------------------------------------------------------------------------------------

MODULES: dict = {}
OBJECT_SIZES: dict = {}


def prepare() -> None:
    """Resolve link groups and object sizes. Runs from main(), never at import."""
    global MODULES, OBJECT_SIZES
    if MODULES:
        return
    MODULES = alpha.link_groups()
    OBJECT_SIZES = {obj: section_sizes(BUILD / obj) for obj in MODULES if (BUILD / obj).is_file()}


def group_totals() -> dict:
    prepare()
    totals = {}
    for obj, group in MODULES.items():
        if obj not in OBJECT_SIZES:
            continue
        g = totals.setdefault(group, {"text": 0, "rodata": 0, "data": 0, "bss": 0,
                                      "code": 0, "static": 0, "objects": []})
        for k in ("text", "rodata", "data", "bss", "code", "static"):
            g[k] += OBJECT_SIZES[obj][k]
        g["objects"].append(obj)
    return totals


def instance_bytes() -> tuple:
    product, device = {}, {}
    syms_by_obj = {}
    for obj in MODULES:
        path = BUILD / obj
        if path.is_file():
            syms_by_obj[obj] = defined_symbols(path)
    for names, target in ((PRODUCT_INSTANCES, product), (DEVICE_INSTANCES, device)):
        for sym in names:
            for syms in syms_by_obj.values():
                if sym in syms:
                    target[sym] = syms[sym][1]
                    break
    return product, device


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--no-build", action="store_true", help="reuse existing build outputs")
    ap.add_argument("--json", type=Path, help="write the machine-readable report here")
    args = ap.parse_args()

    build_all(args.no_build)
    prepare()
    if not (BUILD / "sl_alpha.elf").is_file():
        raise ReportError("arm_alpha/build/sl_alpha.elf missing; run make -C arm_alpha arm")
    if not (ANALYSIS_BUILD / "sl_alpha.elf").is_file():
        raise ReportError("arm_alpha/build-analysis missing; run without --no-build")

    graph = load_graph(MODULES)
    agraph = load_graph(MODULES, ANALYSIS_BUILD)
    roots = [r for r in alpha.PRODUCT_ROOTS if r in agraph["funcs"]]
    photo_roots = roots + [r for r in ("sl_rt_submit_develop", "job_start")
                           if r in agraph["funcs"]]
    configs = {
        "menu-only": config_stats(roots, agraph, MENU_CUT),
        "photographic": config_stats(photo_roots, agraph),
    }
    # Control for the configuration split: without the cut the same roots must keep at
    # least the menu-only set. If they do not, the cut is not what separates the configs.
    uncut = config_stats(roots, agraph)

    facts = run_probe()
    composition_problems = verify_job_composition(facts)
    # Negative controls for the two derived results. Each must fail when its mechanism is
    # removed: a one-byte change to the composition must be rejected, and the configuration
    # cut must be what makes menu-only smaller than the uncut/photo sets.
    control_problems = []
    composition_control_ok = bool(verify_job_composition(facts, slack=63))
    if not composition_control_ok:
        control_problems.append("composition check accepted a 63-byte ARENA_SLACK")
    if configs["menu-only"]["code_bytes"] >= uncut["code_bytes"]:
        control_problems.append("menu-only is not smaller than the uncut root set")
    groups = group_totals()
    product_inst, device_inst = instance_bytes()
    product_static = sum(groups["portable-runtime"][k] for k in ("data", "bss"))
    emulator_static = sum(groups["emulated-platform"][k] for k in ("data", "bss"))
    harness_static = sum(groups["application-harness"][k] for k in ("data", "bss"))
    # The product instances and the emulated devices are declared in the harness object.
    product_static_total = product_static + sum(product_inst.values())
    emulated_static_total = emulator_static + sum(device_inst.values())
    harness_own_static = harness_static - sum(product_inst.values()) - sum(device_inst.values())

    report = {
        "schema": "silver-lantern.offline-resource-report.v1",
        "method": "ARM objects from arm_alpha/build (arm-none-eabi-gcc, -O2, armv5te, "
                  "-ffunction-sections -fdata-sections -fstack-usage); code = .text + "
                  ".rodata; static = .data + .bss; arenas measured by runtime/"
                  "build/host/resource_probe over the SIMULATED platform; stack chains "
                  "from .su frames and R_ARM_CALL/JUMP24 edges",
        "groups": groups,
        "configurations": configs,
        "arenas": facts,
        "composition_problems": composition_problems,
        "control_problems": control_problems,
        "uncut_code_bytes": uncut["code_bytes"],
        "product_state": {"symbols": product_inst, "bytes": sum(product_inst.values())},
        "emulated_device_state": {"symbols": device_inst, "bytes": sum(device_inst.values())},
        "indirect_calls": len([i for i in graph["indirect"]
                               if graph["funcs"].get(i[0], {}).get("group")
                               == "portable-runtime"]),
        "product_static_total_bytes": product_static_total,
        "emulated_static_total_bytes": emulated_static_total,
        "harness_own_static_bytes": harness_own_static,
    }

    line = "=" * 78
    print(line)
    print("OFFLINE RESOURCE REPORT -- portable application, no camera claim")
    print(line)

    print("\nCode and static memory by build group (ARM objects, before link GC)")
    print(f"{'group':22} {'text':>9} {'rodata':>9} {'code':>10} {'data':>7} {'bss':>9} "
          f"{'static':>9}")
    for name in ("portable-runtime", "emulated-platform", "application-harness"):
        g = groups[name]
        print(f"{name:22} {g['text']:9,} {g['rodata']:9,} {g['code']:10,} "
              f"{g['data']:7,} {g['bss']:9,} {g['static']:9,}")
    print("\n  The emulated platform and the harness are simulator/test code. They are never")
    print("  camera requirements; the product columns are the ones a camera build carries.")

    print("\nProduct modules (PORTABLE group)")
    print(f"{'module':22} {'code':>9} {'static':>8}  reached-by")
    for obj in sorted(groups["portable-runtime"]["objects"]):
        s = OBJECT_SIZES[obj]
        used = [n for n, c in configs.items() if obj in c["modules"]]
        print(f"{obj[:-2]:22} {s['code']:9,} {s['static']:8,}  {', '.join(used) or '-'}")

    print("\nConfigurations (source-boundary call graph: analysis build, -fno-inline)")
    print("  Production -O2 code for comparison: archive "
          f"{groups['portable-runtime']['code']:,} B; the linked product closure is measured "
          "by tools/arm_alpha_build.py (docs/EMBEDDED_ARCHITECTURE.md section 4).")
    for name, c in configs.items():
        print(f"  {name}: code {c['code_bytes']:,} B "
              f"({c['functions']} functions, {len(c['modules'])} modules, "
              f"{c['module_rodata_bytes']:,} B unattributed rodata), "
              f"static {c['static_module_bytes']:,} B")
        st = c["stack"]
        print(f"    worst static stack chain {st['bytes']:,} B from {st['root']}")
        if st["indirect_on_chain"]:
            print(f"    chain crosses {len(st['indirect_on_chain'])} indirect call(s): "
                  f"{', '.join(sorted({f for f, _ in st['indirect_on_chain']}))}")
        if st["cycles"]:
            print(f"    RECURSION: {', '.join(st['cycles'])} (chain is not a bound)")
        for fn, n in st["chain"]:
            print(f"      {n:5,}  {fn}")
        print("    roots (chain bytes): "
              + ", ".join(f"{r} {d:,}" for r, d in st["per_root"]))
        if st["external_on_chain"]:
            print("    chain reaches external symbols (frame not counted): "
                  + ", ".join(st["external_on_chain"]))
        print(f"    indirect call sites in reached product code: {len(c['indirect_reached'])}")
    print(f"  unreached product functions: "
          f"{len(set(agraph['funcs']) - reachable(photo_roots, agraph))} "
          f"(dead code the linker may drop, not counted above)")

    print("\nDynamic arenas (measured; the platform must grant them, nothing is assumed)")
    print(f"  session (menu-only, fixed): {facts['session_bytes']:,} B")
    for label, title in (("ppm3504", "PPM job, w=3504 (sensor nominal)"),
                         ("ppm3596", "PPM job, w=3596 (CR2 sample width)"),
                         ("ppm8192", "PPM job, w=8192 (largest accepted width)"),
                         ("cr2", "CR2 job (measured fixture)")):
        if f"job.{label}.peak" not in facts:
            continue
        print(f"  {title}: job arena+stream {facts[f'job.{label}.peak']:,} B; "
              f"with session {facts[f'job.{label}.platform_peak']:,} B")
        parts = {k.split(".")[-1]: v for k, v in facts.items()
                 if k.startswith(f"component.{label}.")}
        print("    parts: " + ", ".join(f"{k} {v:,}" for k, v in sorted(parts.items())))
    if not facts.get("cr2.measured"):
        print("  CR2: not measured (no SL_TEST_CR2 fixture); its share is the cr2src "
              "footprint above, added to the PPM job at the same width")
    if composition_problems:
        print("  COMPOSITION MISMATCH: " + "; ".join(composition_problems))

    print("\nCooperative step bounds (SL-020 offline portion)")
    rows = facts["rt.rows_per_step"]
    print(f"  per step: <= {facts['rt.events_per_step']} input events and <= {rows} image rows; "
          f"queue {facts['rt.queue']}; largest accepted side {facts['rt.max_dim']}")
    print(f"  a 30D-height job (2336 rows) completes in {((2336 + rows - 1) // rows)} steps at "
          "most; one step's worst row batch is 16 rows at the image width")
    print("  step period, blocking time and scheduler cost on a camera: NOT measured")

    print("\nSimulator and harness memory (not a product requirement)")
    print(f"  emulated platform static: {emulated_static_total:,} B "
          f"(device objects {emulator_static:,} + instances {device_inst})")
    print(f"  harness own static:       {harness_own_static:,} B "
          f"(object {harness_static:,} minus the product/device instances it declares)")
    print(f"  product instances:        {sum(product_inst.values()):,} B  {product_inst}")
    print(f"  product static total:     {product_static_total:,} B "
          f"(module data+bss {product_static:,} + instances {sum(product_inst.values()):,})")
    print("  The product closure also needs libc/compiler helpers and libm; those bytes are")
    print("  not the product's and are enumerated by the build gate "
          "(docs/EMBEDDED_ARCHITECTURE.md section 4).")

    print("\nUnresolved by construction")
    print(f"  indirect call sites in reached product code: "
          f"{len(configs['photographic']['indirect_reached'])} (photographic) / "
          f"{len(configs['menu-only']['indirect_reached'])} (menu-only); the callee is a "
          "platform service pointer at run time")
    print("  physical timing, physical stack headroom and heap capacity: NOT measured")

    print("\nControls")
    print(f"  composition with ARENA_SLACK 63 rejected: "
          f"{'yes' if composition_control_ok else 'NO'}")
    print(f"  menu-only smaller than uncut roots: "
          f"{configs['menu-only']['code_bytes']:,} < {uncut['code_bytes']:,} B: "
          f"{'yes' if configs['menu-only']['code_bytes'] < uncut['code_bytes'] else 'NO'}")
    if control_problems:
        print("  FAILED: " + "; ".join(control_problems))

    if args.json:
        args.json.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")
        print(f"\nwrote {args.json}")

    return 1 if (composition_problems or control_problems) else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except ReportError as exc:
        print(f"resource report: {exc}", file=sys.stderr)
        sys.exit(2)
