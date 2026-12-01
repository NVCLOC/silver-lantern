#!/usr/bin/env python3
"""Build, gate and package the Silver Lantern alpha executable for offline emulation.

This is the release driver for `arm_alpha/`.  It builds the armv5te soft-float ELF twice
and requires the two images to be byte-identical, checks the static-link, initialisation,
relocation, ABI, stack and code/data/BSS budgets, runs the image under qemu-arm user mode,
compares every produced artifact with the same sources built for the host, and stages a
release directory with MANIFEST.json, SHA256SUMS, BUILD_INFO.json, BUDGETS.json and
EMU_RUN.json.

Run from the repository root through WSL/Linux:

    python3 tools/arm_alpha_build.py
    python3 tools/arm_alpha_build.py --gate-only --build-dir build
    python3 tools/arm_alpha_build.py --controls

Nothing here is a firmware image: the output is an ordinary ARM ELF executed by qemu-arm
user mode (newlib rdimon semihosting).  No Canon firmware or private RAW fixture is used.
"""
from __future__ import annotations

import argparse
import contextlib
import hashlib
import io
import json
import os
import platform
import re
import shutil
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
ARM_DIR = REPO / "arm_alpha"
VERSION_FILE = REPO / "VERSION"
BUDGET_FILE = ARM_DIR / "budgets.json"
RELEASE_DIR = REPO / "release" / "arm"
DEFAULT_DIST = REPO / "dist"

CROSS = os.environ.get("CROSS", "arm-none-eabi-")
READELF = CROSS + "readelf"
NM = CROSS + "nm"
SIZE = CROSS + "size"
QEMU = os.environ.get("QEMU_ARM", "qemu-arm")
QEMU_CPU = "arm926"

PROFILES_GLOB = "engine/profiles/*.film"
# Project-owned build inputs.  Headers on the include path are included conservatively so a
# header change cannot silently leave the recorded source digest unchanged.
INPUT_GLOBS = [
    "arm_alpha/sl_alpha.c",
    "arm_alpha/Makefile",
    "arm_alpha/budgets.json",
    "runtime/*.h",
    "runtime/sl_runtime.c",
    "runtime/sl_cr2src.c",
    "runtime/sl_simpf.c",
    "runtime/sl_30d.c",
    "runtime/sl_30d_emu.c",
    "gui/*.h",
    "gui/sl_gui_model.c",
    "gui/sl_gui_render.c",
    "payload/text/*.h",
    "payload/text/sl_input.c",
    "engine/src/*.h",
    "engine/src/*.c",
    "engine/profiles/*.film",
    "VERSION",
    "tools/arm_alpha_build.py",
]
ARTIFACTS = ["ALPHA_CHART.JPG", "ALPHA_30D_LCD.PPM", "ALPHA_SIMULATED_LCD.PPM"]
DOCS = ["LICENSE", "THIRD_PARTY_LICENSES.md", "VERSION"]


class Failure(RuntimeError):
    pass


# --------------------------------------------------------------------------------------
# small helpers
# --------------------------------------------------------------------------------------

def run(cmd, cwd=None, env=None, check=True):
    proc = subprocess.run(
        [str(c) for c in cmd],
        cwd=str(cwd or REPO),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    if check and proc.returncode != 0:
        raise Failure(f"command failed ({proc.returncode}): {' '.join(map(str, cmd))}\n{proc.stdout}")
    return proc


def read(cmd):
    return run(cmd, check=False).stdout


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def normalized_sha256(path: Path) -> str:
    """SHA-256 of the file content with CRLF folded to LF.

    The source digest must not change with a checkout's line-ending style; the compiled
    image does not either (project objects carry no line tables).
    """
    return hashlib.sha256(path.read_bytes().replace(b"\r\n", b"\n")).hexdigest()


def git_command():
    """A git that understands this checkout.

    Native Windows worktrees record a Windows gitdir path in .git, which the WSL git
    cannot resolve; git.exe can.  Prefer whichever works, so the tool behaves the same in a
    normal Linux checkout and in this shared-worktree setup.
    """
    for exe in ("git", "git.exe"):
        if not shutil.which(exe):
            continue
        probe = subprocess.run([exe, "rev-parse", "--git-dir"], cwd=str(REPO),
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if probe.returncode == 0:
            return exe
    return "git"


GIT = git_command()


def source_date_epoch() -> str:
    if os.environ.get("SOURCE_DATE_EPOCH"):
        return os.environ["SOURCE_DATE_EPOCH"]
    return run([GIT, "log", "-1", "--format=%ct", "HEAD"], check=False).stdout.strip() or "0"


def iso_utc(epoch: str) -> str:
    return datetime.fromtimestamp(int(epoch), tz=timezone.utc).isoformat().replace("+00:00", "Z")


def tool_version(cmd) -> str:
    out = read(cmd).strip()
    return out.splitlines()[0] if out else "unavailable"


def detect_platform() -> str:
    machine = platform.machine().lower()
    machine = {"amd64": "x86_64", "arm64": "aarch64"}.get(machine, machine)
    return f"{platform.system().lower()}-{machine}"


def input_files() -> list[Path]:
    files: set[Path] = set()
    for pattern in INPUT_GLOBS:
        files.update(REPO.glob(pattern))
    return sorted(files)


def source_digest(files: list[Path]) -> str:
    h = hashlib.sha256()
    for path in files:
        rel = path.relative_to(REPO).as_posix()
        h.update(rel.encode())
        h.update(b"\0")
        h.update(normalized_sha256(path).encode())
        h.update(b"\n")
    return h.hexdigest()


# --------------------------------------------------------------------------------------
# ELF facts and gates
# --------------------------------------------------------------------------------------

class Elf:
    def __init__(self, path: Path):
        self.path = path
        self.header = read([READELF, "-h", path])
        self.segments = read([READELF, "-l", path])
        self.dynamic = read([READELF, "-d", path])
        self.relocs = read([READELF, "-r", path])
        self.attributes = read([READELF, "-A", path])
        self.sections = self._sections()
        self.symbols = self._symbols()
        self.undefined = [ln.strip() for ln in read([NM, "-u", path]).splitlines() if ln.strip()]
        m = re.search(r"Entry point address:\s+0x([0-9a-fA-F]+)", self.header)
        if not m:
            raise Failure(f"{READELF} did not report an entry point for {path}; is the cross toolchain installed?")
        self.entry = int(m.group(1), 16)
        self.size_total = read([SIZE, path]).splitlines()[-1].split()

    def _sections(self):
        out = []
        pat = re.compile(r"^\s*\[\s*(\d+)\]\s+(\S+)\s+(\S+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+\S+\s+(\S*)")
        for line in read([READELF, "-S", "-W", self.path]).splitlines():
            m = pat.match(line)
            if m:
                _, name, kind, addr, off, size, flags = m.groups()
                out.append({"name": name, "type": kind, "addr": int(addr, 16),
                            "off": int(off, 16), "size": int(size, 16), "flags": flags})
        return out

    def _symbols(self):
        syms = {}
        pat = re.compile(r"^([0-9a-fA-F]+)\s+([A-Za-z])\s+(\S+)$")
        for line in read([NM, "-n", self.path]).splitlines():
            m = pat.match(line)
            if m:
                syms[m.group(3)] = (m.group(2), int(m.group(1), 16))
        return syms

    def totals(self):
        text = sum(s["size"] for s in self.sections if "A" in s["flags"] and "W" not in s["flags"])
        data = sum(s["size"] for s in self.sections
                   if "A" in s["flags"] and "W" in s["flags"] and s["type"] != "NOBITS")
        bss = sum(s["size"] for s in self.sections
                  if "A" in s["flags"] and "W" in s["flags"] and s["type"] == "NOBITS")
        return {"text_bytes": text, "data_bytes": data, "bss_bytes": bss,
                "static_total_bytes": text + data + bss}

    def section(self, name):
        for s in self.sections:
            if s["name"] == name:
                return s
        return None


class Gate:
    def __init__(self):
        self.failures = 0

    def ok(self, label, detail=""):
        print(f"  [ok] {label}{(': ' + detail) if detail else ''}")

    def fail(self, label, detail=""):
        self.failures += 1
        print(f"  [FAIL] {label}{(': ' + detail) if detail else ''}")

    def check(self, condition, label, detail=""):
        (self.ok if condition else self.fail)(label, detail)
        return condition


def static_gates(elf: Elf, gate: Gate):
    print("ELF gates (static image, initialisation, relocation)")
    gate.check(re.search(r"^\s*Class:\s+ELF32$", elf.header, re.M) is not None and
               re.search(r"^\s*Machine:\s+ARM$", elf.header, re.M) is not None,
               "ELF32 little-endian ARM")
    gate.check(re.search(r"^\s*Type:\s+EXEC\b", elf.header, re.M) is not None,
               "ET_EXEC image linked at its load address")
    gate.check("Version5 EABI" in elf.header and "soft-float ABI" in elf.header,
               "EABI5, soft-float ABI")
    gate.check("NEEDED" not in elf.dynamic and "There is no dynamic section" in elf.dynamic,
               "no dynamic section and no DT_NEEDED")
    gate.check(not re.search(r"^\s*INTERP\b", elf.segments, re.M), "no program interpreter")
    gate.check("There are no relocations in this file." in elf.relocs,
               "no REL/RELA relocations (no runtime relocation needed)")
    gate.check(not elf.undefined, "no undefined symbols")
    start = elf.symbols.get("_start")
    gate.check(start is not None and start[1] == elf.entry,
               f"entry point 0x{elf.entry:x} is _start")
    gate.check("Tag_CPU_arch: v5TE" in elf.attributes, "ARMv5TE code generation")
    gate.check("Tag_ABI_VFP_args" not in elf.attributes, "no VFP argument ABI (soft-float)")
    gate.check("__libc_init_array" in elf.symbols, "C runtime initialiser linked (.data/.bss setup)")
    text = elf.section(".text")
    gate.check(text is not None and text["addr"] <= elf.entry < text["addr"] + text["size"],
               "entry point inside .text")
    handlers = [n for n in ("sl_input_event", "sl_30d_input_event", "sl_simpf_input_event")
                if n in elf.symbols]
    gate.check(len(handlers) == 3,
               "both platform input clients linked under distinct names",
               ", ".join(handlers))


def budget_gates(elf: Elf, limits: dict, gate: Gate, limits_override=None):
    totals = elf.totals()
    lim = dict(limits)
    if limits_override:
        lim.update(limits_override)
    print("code / data / BSS budgets (loadable ELF sections)")
    for key, label in (("text_bytes", "text"), ("data_bytes", "data"), ("bss_bytes", "BSS"),
                       ("static_total_bytes", "static total")):
        gate.check(totals[key] <= lim[key], f"{label} {totals[key]:,} B <= {lim[key]:,} B")
    ref = limits.get("reference", {}).get("camera_image_reserve_bytes")
    if ref:
        print(f"  note: the camera image reserve is {ref:,} B (code+data+BSS); this image is "
              f"{totals['static_total_bytes'] / ref:.0f}x that and is not deployable")
    return totals


def stack_gate(build_dir: Path, elf: Elf, limits: dict, gate: Gate, limit_override=None):
    limit = limit_override or limits["stack_frame_bytes"]
    rows = []
    for su in sorted(build_dir.glob("*.su")):
        src = su.name[:-3]
        for line in su.read_text(errors="replace").splitlines():
            parts = line.split("\t")
            if len(parts) < 2:
                continue
            try:
                n = int(parts[1])
            except ValueError:
                continue
            func = parts[0].split(":")[-1]
            rows.append((n, src, func))
    linked = [r for r in rows
              if r[2] in elf.symbols or any(s.startswith(r[2] + ".") for s in elf.symbols)]
    if not linked:
        gate.fail("stack usage read from .su files", "no linked function matched")
        return None
    worst = max(linked)
    print("stack budget")
    gate.check(worst[0] <= limit,
               f"max frame {worst[0]} B ({worst[2]}) <= {limit} B",
               f"{len(linked)} linked functions with a .su frame")
    return worst


# --------------------------------------------------------------------------------------
# build, run, compare
# --------------------------------------------------------------------------------------

def build(args, build: str, extra=()):
    env = os.environ.copy()
    env.setdefault("SOURCE_DATE_EPOCH", source_date_epoch())
    cmd = ["make", "-C", "arm_alpha", f"-j{args.jobs}", f"BUILD={build}", *extra, "arm"]
    run(cmd, env=env)
    return ARM_DIR / build / "sl_alpha.elf"


def build_host(args):
    env = os.environ.copy()
    env.setdefault("SOURCE_DATE_EPOCH", source_date_epoch())
    run(["make", "-C", "arm_alpha", f"-j{args.jobs}", "host"], env=env)
    return ARM_DIR / "build-host" / "sl_alpha_host"


def stage_storage(root: Path):
    if root.exists():
        shutil.rmtree(root)
    root.mkdir(parents=True)
    for profile in sorted(REPO.glob(PROFILES_GLOB)):
        shutil.copy2(profile, root / profile.name)
    return root


def run_emulated(elf: Path, storage: Path, extra=()):
    proc = run([QEMU, "-cpu", QEMU_CPU, str(elf), str(storage), *extra], check=False)
    return proc.returncode, proc.stdout


def run_host(binary: Path, storage: Path, extra=()):
    proc = run([str(binary), str(storage), *extra], check=False)
    return proc.returncode, proc.stdout


def check_run_output(log: str, gate: Gate, label: str):
    gate.check("ALPHA OK" in log, f"{label}: ALPHA OK")
    gate.check("\n  [FAIL]" not in log and not log.startswith("  [FAIL]"),
               f"{label}: no failing check")
    m = re.search(r"checks: (\d+), failures: (\d+)", log)
    gate.check(m is not None and m.group(2) == "0",
               f"{label}: {m.group(1) if m else '?'} checks, 0 failures")
    for marker in (".data copied by the C runtime", ".bss zeroed by the C runtime",
                   ".rodata readable", "dial input selected Portra 400",
                   "develop refused", "chart developed through the contract"):
        gate.check(marker in log, f"{label}: {marker}")


def artifact_hashes(directory: Path):
    return {name: {"sha256": sha256_file(directory / name), "size_bytes": (directory / name).stat().st_size}
            for name in ARTIFACTS if (directory / name).is_file()}


def ppm_is_rendered(path: Path) -> bool:
    data = path.read_bytes()
    body = data.split(b"\n255\n", 1)[-1]
    return len(body) > 10000 and len(set(body)) > 2


# --------------------------------------------------------------------------------------
# manifests
# --------------------------------------------------------------------------------------

def component(stage: Path, path: Path, kind: str, status: str, notes: str = ""):
    return {
        "name": path.name,
        "path": path.relative_to(stage).as_posix(),
        "kind": kind,
        "status": status,
        "notes": notes,
        "sha256": sha256_file(path),
        "size_bytes": path.stat().st_size,
    }


def classify(rel: str):
    if rel.startswith("bin/sl_alpha.elf"):
        return "arm-executable", "offline-emulation-image", \
               "armv5te soft-float static ELF; runs under qemu-arm user mode, not a firmware image."
    if rel.startswith("bin/sl_alpha.map"):
        return "linker-map", "informational", "Link map for the budgeted sections."
    if rel.endswith(".film"):
        return "film-profile", "working-host", "Portable film profile data staged for the alpha run."
    if rel.startswith("share/silver-lantern/run/"):
        return "emulation-evidence", "emulated", "Produced by the ARM image under qemu-arm; harness output, not camera evidence."
    if rel.endswith(".json"):
        return "metadata", "informational", "Build, budget or emulation metadata."
    if rel.startswith("docs/") or rel in ("LICENSE", "THIRD_PARTY_LICENSES.md", "VERSION"):
        return "documentation", "informational", "Documentation and licence material."
    return "file", "informational", ""


def write_manifests(stage: Path, args, elf: Elf, totals: dict, worst, emu, git, digest):
    limits = json.loads(BUDGET_FILE.read_text())
    budgets = {
        "schema": "silver-lantern.arm-alpha-budget-report.v1",
        "measured_from": "bin/sl_alpha.elf (loadable sections) and the .su stack records",
        "limits": limits["limits"],
        "measured": totals,
        "stack_max_frame_bytes": worst[0],
        "stack_max_frame_function": worst[2],
        "camera_image_reserve_bytes": limits["reference"]["camera_image_reserve_bytes"],
        "camera_reserve_multiple": round(totals["static_total_bytes"] /
                                         limits["reference"]["camera_image_reserve_bytes"], 2),
        "deployable_firmware": False,
        "notes": limits["basis"],
    }
    (stage / "BUDGETS.json").write_text(json.dumps(budgets, indent=2, sort_keys=True) + "\n")

    emu_doc = {
        "schema": "silver-lantern.arm-alpha-emu-run.v1",
        "emulator": tool_version([QEMU, "--version"]),
        "cpu": QEMU_CPU,
        "command": f"{QEMU} -cpu {QEMU_CPU} bin/sl_alpha.elf <storage-dir>",
        "exit_code": emu["exit_code"],
        "checks": emu["checks"],
        "failures": emu["failures"],
        "artifacts": emu["artifacts"],
        "deterministic_rerun": emu["deterministic_rerun"],
        "host_artifact_equality": emu["host_equality"],
        "evidence_scope": "[EMU] and [HOST] only: qemu-arm user mode over emulated 30D "
                          "services and a simulated platform. No camera execution.",
    }
    (stage / "EMU_RUN.json").write_text(json.dumps(emu_doc, indent=2, sort_keys=True) + "\n")

    build_info = {
        "product": "silver-lantern",
        "version": args.version,
        "artifact": "arm-alpha-offline-emulation-executable",
        "target": "armv5te-soft-float, newlib rdimon, qemu-arm user mode",
        "deployable_firmware": False,
        "git_commit": git["commit"],
        "git_branch": git["branch"],
        "git_worktree_clean": git["clean"],
        "source_tree_sha256": digest,
        "source_date_epoch": args.epoch,
        "build_time_utc": iso_utc(args.epoch),
        "platform": detect_platform(),
        "python": sys.version.split()[0],
        "toolchain": {
            "gcc": tool_version([CROSS + "gcc", "--version"]),
            "ld": tool_version([CROSS + "ld", "--version"]),
            "qemu_arm": tool_version([QEMU, "--version"]),
            "make": tool_version(["make", "--version"]),
            "uname": tool_version(["uname", "-a"]),
        },
        "build_commands": [
            f"make -C arm_alpha -j{args.jobs} BUILD={args.build} arm",
            f"make -C arm_alpha -j{args.jobs} BUILD={args.build}_repro arm",
            "make -C arm_alpha -j{} host".format(args.jobs),
            f"{QEMU} -cpu {QEMU_CPU} {args.build}/sl_alpha.elf <storage-dir>",
        ],
        "reproducibility_notes": [
            "The two ARM builds are produced in different directories from the same sources and "
            "must have the same SHA-256; the build fails otherwise.",
            "SOURCE_DATE_EPOCH is set from the git commit time; the ELF itself embeds no timestamp "
            "and no build path (project objects carry no DWARF; retained newlib DWARF is fixed by "
            "the toolchain).",
            "-frandom-seed is fixed per object, so compiler-generated names are stable.",
            "source_tree_sha256 covers every project-owned input, so a rebuild can be checked "
            "without relying on the commit id (the manifests are committed after the build).",
            "The source digest folds CRLF to LF and .gitattributes keeps the build inputs LF, so "
            "a checkout's line-ending style cannot change the digest.",
            "Cross-machine hashes depend on the toolchain recorded here; no proprietary Canon "
            "firmware, FIR, key material or private RAW fixture is used or packaged.",
        ],
    }
    (stage / "BUILD_INFO.json").write_text(json.dumps(build_info, indent=2, sort_keys=True) + "\n")

    components = []
    for p in sorted(stage.rglob("*")):
        if not p.is_file():
            continue
        kind, status, notes = classify(p.relative_to(stage).as_posix())
        components.append(component(stage, p, kind, status, notes))
    components.sort(key=lambda c: c["path"])
    manifest = {
        "schema": "silver-lantern.arm-alpha-manifest.v1",
        "product": "silver-lantern",
        "release": args.version,
        "release_channel": "alpha",
        "artifact_kind": "offline-emulation-executable",
        "deployable_firmware": False,
        "target": "armv5te-soft-float",
        "emulator": f"{QEMU} user mode, -cpu {QEMU_CPU}",
        "git_commit": git["commit"],
        "source_tree_sha256": digest,
        "build_time_utc": iso_utc(args.epoch),
        "budgets": {k: totals[k] for k in totals},
        "components": components,
        "capability_boundary": {
            "what_runs": "The portable runtime and GUI over the EOS 30D platform adapter "
                         "(emulated services) and over the simulated platform, as one ARM ELF "
                         "under qemu-arm user mode.",
            "not_evidence_of": "No camera execution, no firmware image, no bootflag or flash "
                               "change. Emulator and host results are [EMU]/[HOST] only and "
                               "never imply EOS 30D compatibility.",
            "not_sized_for_camera": "The camera image reserve is 8 KiB code+data+BSS; this "
                                    "executable is far above it by design and must not be "
                                    "installed on a camera.",
        },
    }
    (stage / "MANIFEST.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")

    sums = []
    for p in sorted(stage.rglob("*")):
        if p.is_file() and p.name != "SHA256SUMS":
            sums.append(f"{sha256_file(p)}  {p.relative_to(stage).as_posix()}")
    (stage / "SHA256SUMS").write_text("\n".join(sums) + "\n")
    return budgets, build_info


# --------------------------------------------------------------------------------------
# flows
# --------------------------------------------------------------------------------------

def git_state() -> dict:
    commit = run([GIT, "rev-parse", "HEAD"], check=False).stdout.strip()
    branch = run([GIT, "rev-parse", "--abbrev-ref", "HEAD"], check=False).stdout.strip()
    tracked = [f.relative_to(REPO).as_posix() for f in input_files()]
    dirty = run([GIT, "status", "--porcelain", "--", *tracked], check=False).stdout.strip()
    return {"commit": commit, "branch": branch, "clean": not dirty}


def gate_all(args, elf_path: Path):
    gate = Gate()
    limits = json.loads(BUDGET_FILE.read_text())
    if not elf_path.is_file():
        raise Failure(f"missing ELF: {elf_path}")
    elf = Elf(elf_path)
    static_gates(elf, gate)
    totals = budget_gates(elf, limits["limits"], gate)
    worst = stack_gate(elf_path.parent, elf, limits["limits"], gate)
    return gate, elf, totals, worst, limits


def flow_release(args):
    files = input_files()
    digest = source_digest(files)
    git = git_state()
    args.epoch = source_date_epoch()
    print(f"source_tree_sha256 {digest}")
    print(f"git {git['commit']} ({git['branch']}), inputs clean: {git['clean']}")

    for name in (args.build, args.build + "_repro"):
        shutil.rmtree(ARM_DIR / name, ignore_errors=True)
    print(f"build 1: {args.build}")
    elf1 = build(args, args.build)
    print(f"build 2: {args.build}_repro")
    elf2 = build(args, args.build + "_repro")
    h1, h2 = sha256_file(elf1), sha256_file(elf2)
    if h1 != h2:
        raise Failure(f"builds are not reproducible: {h1} != {h2}")
    print(f"  [ok] two independent builds are byte-identical: {h1}")

    gate, elf, totals, worst, limits = gate_all(args, elf1)

    print("emulated run (qemu-arm user mode)")
    store1 = stage_storage(ARM_DIR / args.build / "run_emu1")
    rc, log = run_emulated(elf1, store1)
    gate.check(rc == 0, f"process exit status {rc}")
    check_run_output(log, gate, "run 1")
    arts1 = artifact_hashes(store1)
    gate.check(set(arts1) == set(ARTIFACTS), "every expected artifact produced")
    gate.check(ppm_is_rendered(store1 / "ALPHA_30D_LCD.PPM"), "30D LCD PPM carries a rendered screen")
    gate.check(ppm_is_rendered(store1 / "ALPHA_SIMULATED_LCD.PPM"), "simulated LCD PPM carries a rendered screen")
    jpeg = (store1 / "ALPHA_CHART.JPG").read_bytes()
    gate.check(jpeg[:2] == b"\xff\xd8" and len(jpeg) > 1000, "developed artifact is a JPEG")

    store2 = stage_storage(ARM_DIR / args.build / "run_emu2")
    rc2, log2 = run_emulated(elf1, store2)
    same = rc2 == rc and artifact_hashes(store2) == arts1 and log2 == log
    gate.check(same, "second emulated run is identical (transcript and artifacts)")

    print("host comparison (same C sources)")
    host = build_host(args)
    storeh = stage_storage(ARM_DIR / "build-host" / "run_host")
    rch, logh = run_host(host, storeh)
    gate.check(rch == 0, f"host process exit status {rch}")
    check_run_output(logh, gate, "host run")
    equality = artifact_hashes(storeh) == arts1
    gate.check(equality, "ARM and host artifacts are byte-identical")

    if gate.failures:
        raise Failure(f"{gate.failures} gate(s) failed")

    checks = int(re.search(r"checks: (\d+)", log).group(1))
    emu = {"exit_code": rc, "checks": checks, "failures": 0, "artifacts": arts1,
           "deterministic_rerun": same, "host_equality": equality}

    stage = Path(args.dist) / "stage"
    if stage.exists():
        shutil.rmtree(stage)
    (stage / "bin").mkdir(parents=True)
    (stage / "docs").mkdir(parents=True)
    (stage / "share" / "silver-lantern" / "profiles").mkdir(parents=True)
    (stage / "share" / "silver-lantern" / "run").mkdir(parents=True)

    shutil.copy2(elf1, stage / "bin" / "sl_alpha.elf")
    (stage / "bin" / "sl_alpha.elf").chmod(0o755)
    mapping = elf1.parent / "sl_alpha.map"
    if mapping.is_file():
        shutil.copy2(mapping, stage / "bin" / "sl_alpha.map")
    for profile in sorted(REPO.glob(PROFILES_GLOB)):
        shutil.copy2(profile, stage / "share" / "silver-lantern" / "profiles" / profile.name)
    for name in ARTIFACTS:
        shutil.copy2(store1 / name, stage / "share" / "silver-lantern" / "run" / name)
    (stage / "share" / "silver-lantern" / "run" / "RUN_LOG.txt").write_text(log)
    for name in DOCS:
        src = REPO / name
        if src.is_file():
            shutil.copy2(src, stage / name)
    for src, dst in ((REPO / "docs" / "ARM_ALPHA.md", stage / "docs" / "ARM_ALPHA.md"),
                     (REPO / "arm_alpha" / "README.md", stage / "docs" / "ARM_ALPHA_BUILD.md"),
                     (BUDGET_FILE, stage / "budgets.source.json")):
        if src.is_file():
            shutil.copy2(src, dst)

    budgets, build_info = write_manifests(stage, args, elf, totals, worst, emu, git, digest)
    summary = {
        "stage": str(stage),
        "elf_sha256": h1,
        "version": args.version,
        "source_tree_sha256": digest,
        "git_commit": git["commit"],
        "budgets": totals,
        "stack_max_frame_bytes": worst[0],
        "manifest_sha256": sha256_file(stage / "MANIFEST.json"),
        "sha256sums_sha256": sha256_file(stage / "SHA256SUMS"),
        "components": len(json.loads((stage / "MANIFEST.json").read_text())["components"]),
        "checks": checks,
        "release_copy": None,
    }
    if not args.no_release_copy:
        out = RELEASE_DIR / f"v{args.version}"
        out.mkdir(parents=True, exist_ok=True)
        for name in ("MANIFEST.json", "SHA256SUMS", "BUILD_INFO.json", "BUDGETS.json"):
            shutil.copy2(stage / name, out / name)
        summary["release_copy"] = str(out)
    print(json.dumps(summary, indent=2, sort_keys=True))
    return 0


def flow_controls(args):
    """Every gate must reject a mutant that lacks the property it checks."""
    limits = json.loads(BUDGET_FILE.read_text())
    elf_path = ARM_DIR / args.build / "sl_alpha.elf"
    host_path = ARM_DIR / args.host_build_dir / "sl_alpha_host"
    rejected = 0
    total = 0

    def control(name, fn, reason):
        nonlocal rejected, total
        total += 1
        ok = fn()
        print(f"  {'[ok]' if ok else '[FAIL]'} control {name}: rejected as expected ({reason})")
        rejected += ok

    elf = Elf(elf_path)

    def budget():
        gate = Gate()
        with contextlib.redirect_stdout(io.StringIO()):
            budget_gates(elf, limits["limits"], gate, limits_override={"text_bytes": 1024})
        return gate.failures > 0

    def stack():
        gate = Gate()
        with contextlib.redirect_stdout(io.StringIO()):
            stack_gate(elf_path.parent, elf, limits["limits"], gate, limit_override=64)
        return gate.failures > 0

    def static_link():
        if not host_path.is_file():
            return False
        gate = Gate()
        with contextlib.redirect_stdout(io.StringIO()):
            static_gates(Elf(host_path), gate)
        return gate.failures > 0

    def determinism():
        ctrl = args.build + "_ctrl"
        shutil.rmtree(ARM_DIR / ctrl, ignore_errors=True)
        ctrl_elf = build(args, ctrl, extra=["CFLAGS=-O1 -std=c99 -Wall -Wextra -Wno-unused-parameter"])
        return sha256_file(ctrl_elf) != sha256_file(elf_path)

    print("negative controls")
    control("text budget", budget, "1 KiB ceiling must fail")
    control("stack budget", stack, "64 B frame limit must fail")
    control("static/relocation gate", static_link, "the host PIE binary is not a static ET_EXEC")
    control("reproducibility comparison", determinism, "-O1 build hash differs from -O2")
    print(f"controls: {rejected}/{total} rejected")
    return 0 if rejected == total else 2


def parse_args():
    p = argparse.ArgumentParser()
    p.add_argument("--version", default=VERSION_FILE.read_text().strip() if VERSION_FILE.exists() else "0.1.0-alpha")
    p.add_argument("--dist", default=str(DEFAULT_DIST))
    p.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    p.add_argument("--build", default="build")
    p.add_argument("--host-build-dir", default="build-host")
    p.add_argument("--build-dir", default="build", help="ELF directory for --gate-only/--controls")
    p.add_argument("--gate-only", action="store_true")
    p.add_argument("--controls", action="store_true")
    p.add_argument("--no-release-copy", action="store_true")
    return p.parse_args()


def main():
    args = parse_args()
    if args.controls:
        return flow_controls(args)
    if args.gate_only:
        gate, elf, totals, worst, limits = gate_all(args, ARM_DIR / args.build_dir / "sl_alpha.elf")
        print(f"gate result: {'FAIL' if gate.failures else 'OK'}")
        return 0 if gate.failures == 0 else 2
    return flow_release(args)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Failure as e:
        print(str(e), file=sys.stderr)
        raise SystemExit(2)
