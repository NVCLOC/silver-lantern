#!/usr/bin/env python3
"""Build, gate and package the Silver Lantern alpha executable for offline emulation.

This is the release driver for `arm_alpha/`, the single authoritative alpha target: one
armv5te soft-float ELF that links the portable runtime, the portable GUI, the EOS 30D
platform adapter over its emulated services, the simulated storage platform and the MPU key
decoder.  It builds the image twice and requires the two images to be byte-identical,
checks the static link, initialisation, relocation, ABI, stack and code/data/BSS budgets,
separates the memory the emulated platform carries from the memory the portable runtime
needs, verifies the dependency surface (module inventory, service boundary, photography
freeze, persistence-free camera sources, contract-only core objects), runs the image under
qemu-arm user mode, compares every produced artifact with the same sources built for the
host, and stages a release directory with MANIFEST.json, SHA256SUMS, BUILD_INFO.json,
BUDGETS.json and EMU_RUN.json.

Run from the repository root through WSL/Linux:

    python3 tools/arm_alpha_build.py
    python3 tools/arm_alpha_build.py --gate-only --build-dir build
    python3 tools/arm_alpha_build.py --controls
    python3 tools/arm_alpha_build.py --refreeze-photography

Nothing here is a firmware image: the output is an ordinary ARM ELF executed by qemu-arm
user mode (newlib rdimon semihosting).  No Canon firmware or private RAW fixture is used.
"""
from __future__ import annotations

import argparse
import tempfile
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
    "docs/PHOTOGRAPHY_FREEZE.sha256",
    "runtime/*.h",
    "runtime/sl_coexist.c",
    "runtime/sl_runtime.c",
    "runtime/sl_cr2src.c",
    "runtime/sl_denoise_stream.c",
    "runtime/sl_30d.c",
    "runtime/sl_30d_pixel.c",
    "runtime/sl_fio.c",
    "runtime/sl_store.c",
    "runtime/sl_input_30d.c",
    "runtime/sl_gui_d30.c",
    "runtime/sl_30d_emu.c",
    "runtime/sl_cf_emu.c",
    "gui/*.h",
    "gui/sl_gui_model.c",
    "gui/sl_gui_render.c",
    "gui/sl_gui_display.c",
    "gui/sl_gui_coexist.c",
    "payload/text/*.h",
    "payload/text/sl_input.c",
    "engine/src/*.h",
    "engine/src/*.c",
    "engine/profiles/*.film",
    "VERSION",
    "tools/arm_alpha_build.py",
]
ARTIFACTS = ["ALPHA_CHART.JPG", "ALPHA_30D_LCD.PPM"]
DOCS = ["LICENSE", "THIRD_PARTY_LICENSES.md", "VERSION"]

# The dependency surface.  Every linked translation unit must belong to exactly one group
# (the lists live in arm_alpha/Makefile); the grouped objects are what the size report and
# the inventory gate work from.
GROUP_VARS = (("PORTABLE", "portable-runtime"), ("EMULATED", "emulated-platform"),
              ("APP", "application-harness"))
# State the harness declares statically.  The emulated devices and Canon's side are emulated
# platform memory; the adapter, policy and runtime instances are the product's own state.
# Both are charged to their group even though the storage lives in the harness object.
DEVICE_SYMBOLS = ("g_emu", "g_cf", "g_stock", "g_co")
PRODUCT_STATE_SYMBOLS = ("g_ad", "g_pf", "g_cx", "g_rt")

# Photography feature freeze: film/colour/grain/JPEG/RAW and the CR2 source.  Changing any
# of these is a feature change and needs an explicit re-freeze plus a recorded rationale.
FROZEN = [
    "engine/src/color.c", "engine/src/color.h",
    "engine/src/cr2_decode.c", "engine/src/cr2_decode.h",
    "engine/src/cr2_meta.c", "engine/src/cr2_meta.h",
    "engine/src/film.c", "engine/src/film.h",
    "engine/src/grain.c", "engine/src/grain.h",
    "engine/src/image.c", "engine/src/image.h",
    "engine/src/jpeg.c", "engine/src/jpeg.h",
    "engine/src/lj92.c", "engine/src/lj92.h",
    "engine/src/profile_io.c", "engine/src/profile_io.h",
    "engine/src/raw_dev.c", "engine/src/raw_dev.h",
    "runtime/sl_cr2src.c", "runtime/sl_cr2src.h",
    "runtime/sl_denoise_stream.c", "runtime/sl_denoise_stream.h",
] + [p.relative_to(REPO).as_posix() for p in sorted((REPO / "engine" / "profiles").glob("*.film"))]
FREEZE_FILE = REPO / "docs" / "PHOTOGRAPHY_FREEZE.sha256"

# Camera-facing sources: they may not reach flash, a bootflag, or a file API.  The alpha
# harness (arm_alpha/sl_alpha.c) is deliberately excluded: it writes PPM/JPEG artifacts with
# stdio, which is how the emulated run is observed, and the linked-image symbol gate still
# forbids process and persistence symbols there.
CAMERA_FACING = [
    "runtime/sl_coexist.c", "runtime/sl_runtime.c", "runtime/sl_cr2src.c",
    "runtime/sl_denoise_stream.c", "runtime/sl_30d.c", "runtime/sl_30d_pixel.c",
    "runtime/sl_fio.c", "runtime/sl_store.c", "runtime/sl_input_30d.c",
    "runtime/sl_gui_d30.c",
    "gui/sl_gui_model.c", "gui/sl_gui_display.c", "payload/text/sl_input.c",
]
FORBIDDEN_PERSISTENCE = [
    "0xF8000004", "0xFF800000", "EnableBootDisk", "DisableBootDisk",
    "fopen(", "fwrite(", "system(", "rename(", "remove(",
]
# Core objects (policy, runtime, CR2 source, NR stream, adapter, file adapter, arbiter, key
# decoders, GUI model, display authority) may reference the contract and these libc helpers
# only: no file I/O, no allocator, no process call.
CORE_OBJECTS = ("sl_coexist.o", "sl_runtime.o", "sl_cr2src.o", "sl_denoise_stream.o",
                "sl_30d.o", "sl_30d_pixel.o", "sl_fio.o", "sl_store.o",
                "sl_input_30d.o", "sl_input.o",
                "sl_gui_model.o", "sl_gui_display.o", "sl_gui_d30.o")

# The product's entry surface: what a loader and Canon's hooks call (sl_coexist.h, sl_30d.h,
# sl_input_30d.h, sl_gui_display.h).  The product closure is everything the linker keeps from
# the PORTABLE objects with these as the only roots; its undefined symbols are the product's
# real external dependencies on the target.
PRODUCT_ROOTS = ("sl_cx_init_with_display", "sl_cx_init", "sl_cx_display", "sl_cx_notify",
                 "sl_cx_filter_key", "sl_cx_jump", "sl_cx_power_off", "sl_cx_iterate",
                 "sl_30d_init", "sl_30d_platform", "sl_30d_shutdown", "sl_30d_capture_signal",
                 "sl_30d_classify_key", "sl_gui_display_init", "sl_gui_d30_init",
                 "sl_gui_d30_present", "sl_gui_d30_close")
# Every external symbol the closure may need, by class.  A new dependency fails the gate until
# it is classified here and documented (docs/EMBEDDED_ARCHITECTURE.md, section 4).
PRODUCT_EXTERNAL = {
    "compiler-runtime": re.compile(r"^__aeabi_\w+$"),
    "libc-memory-string": re.compile(r"^(memcpy|memmove|memset|memcmp|strchr|strcmp|strlen|"
                                     r"strncpy|strpbrk)$"),
    "libc-format": re.compile(r"^v?snprintf$"),
    "libm": re.compile(r"^pow$"),
}
# Host stdio and the host allocator are not a product dependency (R-41): the alpha builds the
# frozen engine with SL_ENGINE_NO_HOST_IO (arm_alpha/Makefile), which compiles the JPEG
# encoder's FILE/heap output modes and the LJ92 file bitstream out of the paths the product
# reaches.  A symbol in this set fails the gate as a host stdio/allocator dependency.
HOST_IO_RE = re.compile(r"^(fopen|fclose|fflush|fread|fwrite|fseek|ftell|ferror|"
                        r"malloc|calloc|realloc|free)$")
# Symbols that belong to emulator infrastructure or the harness: the product must not need any.
NON_PRODUCT_SYMBOL_RE = re.compile(r"^(sl_30d_emu_|sl_cf_emu_|sl_gui_coexist_|sl_gui_platform_|"
                                   r"sl_simpf|g_emu$|g_cf$|g_stock$|g_co$)")
LIBC_ALLOWED = re.compile(
    r"^(sl_|memcpy$|memmove$|memset$|memcmp$|strlen$|strcmp$|strncpy$|strchr$|"
    r"v?snprintf$|__aeabi_)")
# Installer and flash-adjacent calls that must not be reachable in the image at all.
# remove/rename are deliberately not here: the SIMULATED storage platform implements its
# contract file_remove with host remove(), and the JPEG file developer (unreachable, host
# only) uses rename(); the core-object gate below is what forbids them in camera-side code.
FORBIDDEN_SYMBOL_RE = re.compile(
    r"^(system|popen|execv|execve|execl|execle|execlp|mount|chmod|truncate|symlink|unlink)$")
DOC_INVENTORY = REPO / "docs" / "EMBEDDED_ARCHITECTURE.md"
UNATTRIBUTED_MEMORY_LIMIT = 256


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
# dependency surface (supplied by the Makefile, the headers and the committed freeze)
# --------------------------------------------------------------------------------------

def make_var(text: str, name: str) -> list[str]:
    """Read one (possibly backslash-continued) assignment out of a Makefile."""
    lines = text.splitlines()
    for i, line in enumerate(lines):
        m = re.match(rf"^{re.escape(name)}\s*:?=\s*(.*)$", line)
        if not m:
            continue
        parts = [m.group(1)]
        j = i
        while parts[-1].rstrip().endswith("\\"):
            parts[-1] = parts[-1].rstrip()[:-1]
            j += 1
            parts.append(lines[j])
        return [tok for part in parts for tok in part.split()]
    raise Failure(f"Makefile variable {name} not found")


def link_groups() -> dict[str, str]:
    """Map each linked object name to its group, from arm_alpha/Makefile.

    The Makefile is the single source of truth: the report and the inventory gate both
    read these lists, so a source added to the build but not classified is a gate failure
    rather than a silent hole in the size report.
    """
    text = (ARM_DIR / "Makefile").read_text(encoding="utf-8")
    mapping: dict[str, str] = {}
    for var, group in GROUP_VARS:
        for src in make_var(text, var):
            obj = Path(src).with_suffix(".o").name
            if obj in mapping:
                raise Failure(f"{obj} listed in more than one build group")
            mapping[obj] = group
    if not mapping:
        raise Failure("arm_alpha/Makefile lists no sources")
    return mapping


def source_for(obj: str) -> Path | None:
    """Resolve a linked object back to its project source file."""
    stem = obj[:-2] + ".c"
    for base in (ARM_DIR, REPO / "runtime", REPO / "gui", REPO / "engine" / "src",
                 REPO / "payload" / "text"):
        p = base / stem
        if p.is_file():
            return p
    return None


def hash_lines() -> list[tuple[str, str]]:
    """(LF-normalized hash, repo-relative path) for every frozen source."""
    out = []
    for rel in sorted(set(FROZEN)):
        p = REPO / rel
        if not p.is_file():
            raise Failure(f"photography freeze: missing frozen file {rel}")
        out.append((normalized_sha256(p), rel))
    return out


def parse_freeze(path: Path) -> dict[str, str]:
    recorded: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        parts = line.split(None, 1)
        if len(parts) != 2:
            raise Failure(f"malformed freeze line: {line!r}")
        recorded[parts[1].strip()] = parts[0]
    return recorded


def check_freeze(path: Path | None = None,
                 recorded_override: dict[str, str] | None = None) -> tuple[bool, str]:
    path = path or FREEZE_FILE
    if not path.is_file():
        return False, f"freeze manifest missing: {path.relative_to(REPO)}"
    recorded = recorded_override if recorded_override is not None else parse_freeze(path)
    actual = dict((rel, h) for h, rel in hash_lines())
    changed = sorted(k for k in actual if k in recorded and actual[k] != recorded[k])
    missing = sorted(set(actual) - set(recorded))
    extra = sorted(set(recorded) - set(actual))
    if changed or missing or extra:
        detail = []
        if changed:
            detail.append("changed: " + ", ".join(changed))
        if missing:
            detail.append("not recorded: " + ", ".join(missing))
        if extra:
            detail.append("stale: " + ", ".join(extra))
        return False, "photography freeze drift (" + "; ".join(detail) + ")"
    return True, f"{len(actual)} frozen photography files match their recorded hashes"


def write_freeze(path: Path | None = None) -> None:
    path = path or FREEZE_FILE
    lines = ["# Photography feature freeze -- offline alpha.",
             "# Verify with: python3 tools/arm_alpha_build.py",
             "# Re-record only with: python3 tools/arm_alpha_build.py --refreeze-photography",
             ""]
    lines += [f"{h}  {rel}" for h, rel in hash_lines()]
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"  freeze recorded: {len(lines) - 4} files -> {path.relative_to(REPO)}")


def typedef_fields(header: Path, typedef: str) -> list[str]:
    text = header.read_text(encoding="utf-8")
    m = re.search(r"typedef struct \{(.*?)\}\s*" + re.escape(typedef) + r"\s*;", text, re.S)
    if not m:
        raise Failure(f"{typedef} not found in {header}")
    return re.findall(r"\(\*\s*(\w+)\s*\)", m.group(1))


def check_services(emu_text: str | None = None,
                   adapter_text: str | None = None) -> tuple[bool, str, dict]:
    """One emulated service body, all services assigned, every contract entry set."""
    svc_fields = typedef_fields(REPO / "runtime" / "sl_30d.h", "sl_30d_services_t")
    contract_fields = typedef_fields(REPO / "runtime" / "sl_contract.h", "sl_platform_t")
    emu = emu_text if emu_text is not None else \
        (REPO / "runtime" / "sl_30d_emu.c").read_text(encoding="utf-8")
    no_impl = [f for f in svc_fields if not re.search(rf"\bs\.{re.escape(f)}\s*=", emu)]
    if no_impl:
        return False, "emulated body misses services: " + ", ".join(no_impl), {}
    others = []
    for p in sorted((REPO / "runtime").glob("*.c")):
        if p.name == "sl_30d_emu.c" or p.name.startswith("test_"):
            continue
        text = p.read_text(encoding="utf-8", errors="replace")
        assigned = [f for f in svc_fields if re.search(rf"\.\s*{re.escape(f)}\s*=", text)]
        if len(assigned) >= 5:
            others.append(p.name)
    if others:
        return False, "unexpected service body(s): " + ", ".join(others), {}
    adapter = adapter_text if adapter_text is not None else \
        (REPO / "runtime" / "sl_30d.c").read_text(encoding="utf-8")
    missing = [f for f in contract_fields if not re.search(rf"\bp\.{re.escape(f)}\s*=", adapter)]
    if missing:
        return False, "adapter table misses contract entries: " + ", ".join(missing), {}
    detail = {"contract_entries": len(contract_fields), "service_entries": len(svc_fields),
              "emulated_body": len(svc_fields), "camera_body": 0}
    return (True,
            f"{len(svc_fields)}/{len(svc_fields)} services implemented by the emulated body; "
            f"camera body absent; {len(contract_fields)}/{len(contract_fields)} contract "
            f"entries assigned", detail)


def check_persistence(sources: list[str] | None = None,
                      extra: dict[str, str] | None = None) -> tuple[bool, str]:
    """No flash/bootflag/file/process token in a camera-facing source."""
    sources = sources if sources is not None else CAMERA_FACING
    hits = []
    for rel in sources:
        if extra and rel in extra:
            text = extra[rel]
        else:
            p = REPO / rel
            if not p.is_file():
                return False, f"camera-facing source missing: {rel}"
            text = p.read_text(encoding="utf-8", errors="replace")
        for token in FORBIDDEN_PERSISTENCE:
            pat = re.escape(token)
            if token.endswith("("):
                # a libc call, not a member call such as the FIO service's svc.remove(
                pat = r"(?<![A-Za-z0-9_.>])" + pat
            if re.search(pat, text):
                hits.append(f"{rel}:{token}")
    if hits:
        return False, "persistence/file token in camera-facing code: " + ", ".join(hits)
    return True, f"{len(sources)} camera-facing sources carry no flash/bootflag/file call"


def check_inventory(groups: dict[str, str] | None = None,
                    doc: Path | None = None) -> tuple[bool, str, list[dict]]:
    """Every linked source exists, is classified, and is documented."""
    groups = groups or link_groups()
    doc = doc or DOC_INVENTORY
    text = doc.read_text(encoding="utf-8") if doc.is_file() else ""
    if not text:
        return False, f"inventory document missing: {doc.relative_to(REPO)}", []
    rows = []
    undocumented = []
    missing = []
    for obj, group in sorted(groups.items()):
        src = source_for(obj)
        if src is None:
            missing.append(obj)
            continue
        if src.name not in text:
            undocumented.append(src.name)
        rows.append({"object": obj, "group": group,
                     "path": src.relative_to(REPO).as_posix(),
                     "sha256": normalized_sha256(src)})
    if missing:
        return False, "linked sources not found: " + ", ".join(missing), rows
    if undocumented:
        return False, "linked modules not documented: " + ", ".join(sorted(undocumented)), rows
    return True, f"{len(rows)} linked modules exist, are classified and are documented", rows


def check_core_dependencies(symbols: list[str]) -> tuple[bool, str]:
    """Runtime/CR2/adapter objects may reference the contract and allowlisted libc only."""
    bad = sorted({s for s in symbols if not LIBC_ALLOWED.match(s)})
    if bad:
        return False, "unexpected core dependency: " + ", ".join(bad)
    return True, "core objects reference the contract and allowlisted libc helpers only"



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
                idx, name, kind, addr, off, size, flags = m.groups()
                out.append({"index": int(idx), "name": name, "type": kind,
                            "addr": int(addr, 16), "off": int(off, 16),
                            "size": int(size, 16), "flags": flags})
        return out

    def section_class(self, ndx: str):
        """'text', 'data', 'bss' or None for a symbol's section index."""
        try:
            i = int(ndx, 0)
        except ValueError:
            return None
        for s in self.sections:
            if s["index"] == i:
                if "A" not in s["flags"]:
                    return None
                if "W" in s["flags"]:
                    return "bss" if s["type"] == "NOBITS" else "data"
                return "text"
        return None

    def sized_symbols(self):
        """All defined FUNC/OBJECT symbols that live in a loadable section."""
        pat = re.compile(r"^\s*\d+:\s+([0-9a-fA-F]+)\s+(\S+)\s+(FUNC|OBJECT)\s+\S+\s+\S+\s+(\S+)\s+(.*)$")
        out = []
        for line in read([READELF, "-s", "-W", self.path]).splitlines():
            m = pat.match(line)
            if not m:
                continue
            value, size, kind, ndx, name = m.groups()
            cls = self.section_class(ndx)
            if cls is None:
                continue
            out.append({"name": name.strip(), "size": int(size, 0), "kind": kind,
                        "section_class": cls, "section_index": int(ndx, 0),
                        "value": int(value, 16)})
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
    gate.check("sl_input_event" in elf.symbols and "sl_cx_iterate" in elf.symbols and
               "sl_30d_platform" in elf.symbols,
               "one platform: the 30D adapter is the input client, under the policy")
    simulated = sorted(n for n in elf.symbols if n.startswith(("sl_simpf", "sl_30d_input_event")))
    gate.check(not simulated, "no second (simulated) platform is linked", ", ".join(simulated))
    names = set(elf.symbols)
    names.update(u.split()[-1] for u in elf.undefined if u.split())
    forbidden = sorted(n for n in names if FORBIDDEN_SYMBOL_RE.match(n))
    gate.check(not forbidden,
               "no process-spawn or persistence symbol in the image",
               ", ".join(forbidden))
    gate.check("sl_gui_render_ppm" not in elf.symbols,
               "host-only PPM screenshot helper is not linked")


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
# memory attribution
# --------------------------------------------------------------------------------------

def object_symbols(build_dir: Path, obj: str) -> set[str]:
    """Symbol names defined by one project object (used to attribute ELF symbols)."""
    path = build_dir / obj
    if not path.is_file():
        return set()
    out = set()
    for line in read([NM, "--defined-only", "-S", "-P", path]).splitlines():
        parts = line.split()
        if len(parts) >= 4 and parts[1].lower() in ("t", "d", "b", "r", "w", "v", "n"):
            out.add(parts[0])
    return out


def memory_attribution(elf: Elf, build_dir: Path, groups: dict[str, str],
                       device_symbols=DEVICE_SYMBOLS,
                       product_state_symbols=PRODUCT_STATE_SYMBOLS) -> dict:
    """Attribute every loadable ELF byte to a code group, by linked symbol.

    Each symbol's size is taken from the linked image (not from the object file), so linker
    merging and --gc-sections are reflected.  A symbol is charged to the group of the object
    that defines it; the statically declared emulated devices are charged to the emulated
    platform even though the harness hosts their storage.  Bytes no symbol covers (alignment,
    veneers, linker-merged read-only data) are reported as unattributed, and the groups plus
    that residual equal the section totals exactly.
    """
    totals = {"text": 0, "data": 0, "bss": 0}
    for s in elf.sections:
        cls = elf.section_class(str(s["index"]))
        if cls:
            totals[cls] += s["size"]

    defined: dict[str, set[str]] = {}
    for obj in sorted(set(groups) | {o.name for o in build_dir.glob("*.o")}):
        defined[obj] = object_symbols(build_dir, obj)

    dev = set(device_symbols)
    product_state = set(product_state_symbols)
    per_group = {g: {"text_bytes": 0, "data_bytes": 0, "bss_bytes": 0}
                 for g in ("portable-runtime", "emulated-platform",
                           "application-harness", "c-library")}
    unattributed_symbols: list[str] = []
    ambiguous: list[str] = []

    def charge(group, cls, size):
        per_group[group][f"{cls}_bytes"] += size

    # Toolchain aliases (`__aeabi_dsub`/`__subdf3`, `__eqdf2`/`__nedf2`/...) share one
    # address and one body.  Charge each address once, device symbols first, so an alias
    # cannot be counted twice.
    symbols = elf.sized_symbols()
    charged_ranges: set[tuple[int, int]] = set()
    pinned = dev | product_state
    for sym in sorted(symbols, key=lambda s: (s["name"] not in pinned, s["section_index"],
                                              s["value"], s["name"])):
        size = sym["size"]
        if not size:
            continue
        key = (sym["section_index"], sym["value"])
        if key in charged_ranges:
            continue
        charged_ranges.add(key)
        cls = sym["section_class"]
        if sym["name"] in dev:
            charge("emulated-platform", cls, size)
            continue
        if sym["name"] in product_state:
            charge("portable-runtime", cls, size)
            continue
        owners = {groups[o] for o, names in defined.items() if o in groups and sym["name"] in names}
        if len(owners) == 1:
            charge(owners.pop(), cls, size)
        elif not owners:
            charge("c-library", cls, size)
        else:
            ambiguous.append(sym["name"])
            unattributed_symbols.append(sym["name"])

    attributed = {c: sum(g[f"{c}_bytes"] for g in per_group.values()) for c in totals}
    residual = {c: totals[c] - attributed[c] for c in totals}
    for g in per_group.values():
        g["memory_bytes"] = g["data_bytes"] + g["bss_bytes"]

    device_bytes = 0
    device_detail = {}
    for sym in elf.sized_symbols():
        if sym["name"] in dev:
            device_detail[sym["name"]] = sym["size"]
            device_bytes += sym["size"]

    reserve = json.loads(BUDGET_FILE.read_text())["reference"]["camera_image_reserve_bytes"]
    portable_memory = per_group["portable-runtime"]["memory_bytes"]
    return {
        "schema": "silver-lantern.arm-alpha-memory-report.v1",
        "method": "linked ELF symbol sizes in loadable sections, charged to the group of the "
                  "defining object; unattributed bytes are linker output no symbol covers",
        "groups": per_group,
        "totals": {f"{c}_bytes": n for c, n in totals.items()},
        "unattributed": {f"{c}_bytes": n for c, n in residual.items()},
        "unattributed_symbols": sorted(unattributed_symbols),
        "ambiguous_symbols": sorted(ambiguous),
        "device_state": {"symbols": device_detail, "total_bytes": device_bytes},
        "camera_comparison": {
            "camera_image_reserve_bytes": reserve,
            "portable_runtime_memory_bytes": portable_memory,
            "emulated_platform_memory_bytes": per_group["emulated-platform"]["memory_bytes"],
            "note": "Emulated platform memory (the SIMULATED LCD, reserve and storage bodies) "
                    "is simulator state and never ships; it must not be read as a runtime "
                    "requirement. Neither figure is a camera fit claim.",
        },
    }


def memory_gates(report: dict, gate: Gate, limits: dict | None = None):
    totals = report["totals"]
    print("memory attribution (linked symbols, loadable sections)")
    labels = (("portable-runtime", "portable runtime"),
              ("emulated-platform", "emulated platform"),
              ("application-harness", "application harness"),
              ("c-library", "C library"))
    for key, label in labels:
        g = report["groups"][key]
        print(f"  {label:19s} text {g['text_bytes']:>7,}  data {g['data_bytes']:>5,}  "
              f"bss {g['bss_bytes']:>7,}  memory {g['memory_bytes']:>7,}")
    un = report["unattributed"]
    print(f"  {'unattributed':19s} text {un['text_bytes']:>7,}  data {un['data_bytes']:>5,}  "
          f"bss {un['bss_bytes']:>7,}  memory {un['data_bytes'] + un['bss_bytes']:>7,}")
    print(f"  {'total':19s} text {totals['text_bytes']:>7,}  data {totals['data_bytes']:>5,}  "
          f"bss {totals['bss_bytes']:>7,}  "
          f"memory {totals['data_bytes'] + totals['bss_bytes']:>7,}")

    for cls in ("text", "data", "bss"):
        charged = sum(g[f"{cls}_bytes"] for g in report["groups"].values()) + un[f"{cls}_bytes"]
        gate.check(charged == totals[f"{cls}_bytes"],
                   f"{cls} attribution reconciles: {charged:,} B = ELF total")
        gate.check(un[f"{cls}_bytes"] >= 0,
                   f"{cls} residual is not negative (no symbol charged twice)")
    mem_un = un["data_bytes"] + un["bss_bytes"]
    mem_limit = (limits or {}).get("unattributed_memory_bytes", UNATTRIBUTED_MEMORY_LIMIT)
    gate.check(mem_un <= mem_limit,
               f"unattributed memory {mem_un:,} B <= {mem_limit:,} B")
    gate.check(not report["ambiguous_symbols"],
               "no symbol is defined by objects in two groups")
    device = report["device_state"]["total_bytes"]
    emu_mem = report["groups"]["emulated-platform"]["memory_bytes"]
    gate.check(device > 0 and emu_mem >= device,
               f"emulated platform carries its device state "
               f"({device:,} B of {emu_mem:,} B memory)")
    return totals


def dependency_gates(gate: Gate) -> dict:
    """Inventory, freeze, service boundary and persistence: the dependency surface."""
    print("dependency surface")
    inv_ok, inv_detail, modules = check_inventory()
    gate.check(inv_ok, "module inventory", inv_detail)
    freeze_ok, freeze_detail = check_freeze()
    gate.check(freeze_ok, "photography freeze", freeze_detail)
    svc_ok, svc_detail, services = check_services()
    gate.check(svc_ok, "service boundary", svc_detail)
    persist_ok, persist_detail = check_persistence()
    gate.check(persist_ok, "persistence-free camera sources", persist_detail)
    return {"modules": modules, "services": services,
            "freeze": {"files": len(FROZEN),
                       "sha256": normalized_sha256(FREEZE_FILE)}}


def callers_of(build_dir: Path, objects: list[str], kept: set[str],
               targets: set[str]) -> dict[str, list[str]]:
    """Kept product functions that call each target (from the objects' call relocations)."""
    out: dict[str, set[str]] = {t: set() for t in targets}
    for obj in objects:
        func = None
        for line in read([CROSS + "objdump", "-dr", build_dir / obj]).splitlines():
            m = re.match(r"^[0-9a-f]+ <(.+)>:$", line)
            if m:
                func = m.group(1)
                continue
            m = re.search(r"R_ARM_(?:CALL|JUMP24|PC24|ABS32)\s+(\S+)$", line)
            if m and func in kept and m.group(1) in out:
                out[m.group(1)].add(f"{obj[:-2]}:{func}")
    return {t: sorted(v) for t, v in out.items()}


def check_product_closure(undefined: list[str]) -> tuple[bool, str, dict]:
    classes: dict[str, list[str]] = {k: [] for k in PRODUCT_EXTERNAL}
    unknown, foreign, host_io = [], [], []
    for sym in sorted(set(undefined)):
        if NON_PRODUCT_SYMBOL_RE.match(sym):
            foreign.append(sym)
            continue
        if HOST_IO_RE.match(sym):
            host_io.append(sym)
            continue
        for cls, pat in PRODUCT_EXTERNAL.items():
            if pat.match(sym):
                classes[cls].append(sym)
                break
        else:
            unknown.append(sym)
    if foreign:
        return False, "product needs emulator/harness symbols: " + ", ".join(foreign), classes
    if host_io:
        return False, "product needs host stdio/allocator symbols: " + ", ".join(host_io), classes
    if unknown:
        return False, "unclassified product dependency: " + ", ".join(unknown), classes
    return True, "; ".join(f"{k} {len(v)}" for k, v in classes.items()), classes


def product_closure_gate(build_dir: Path, gate: Gate) -> dict:
    """Link the PORTABLE objects alone from the product entry points and report what remains.

    This is the product as a camera build would link it, minus the harness and the emulators:
    the linker keeps only code reachable from PRODUCT_ROOTS, and every undefined symbol left
    is an external dependency the target must provide.
    """
    print("product closure (PORTABLE objects only, product entry points as roots)")
    objects = [o for o, g in sorted(link_groups().items()) if g == "portable-runtime"]
    out = build_dir / "product_closure.elf"
    cmd = [CROSS + "gcc", "-march=armv5te", "-marm", "-mfloat-abi=soft", "-nostdlib",
           "-nostartfiles", "-Wl,--gc-sections", "-Wl,-e," + PRODUCT_ROOTS[6],
           "-Wl,--unresolved-symbols=ignore-all", "-Wl,--no-warn-rwx-segments",
           "-Wl,--build-id=none", "-o", str(out)]
    cmd += [f"-Wl,-u,{r}" for r in PRODUCT_ROOTS]
    cmd += [str(build_dir / o) for o in objects]
    run(cmd)
    undefined = [ln.split()[-1] for ln in read([NM, "-u", out]).splitlines() if ln.split()]
    kept = {ln.split()[-1] for ln in read([NM, "--defined-only", out]).splitlines()
            if len(ln.split()) == 3}
    roots_kept = all(r in kept for r in PRODUCT_ROOTS)
    gate.check(roots_kept, "every product entry point is in the closure")
    ok, detail, classes = check_product_closure(undefined)
    gate.check(ok, "product external dependencies are classified", detail)
    host_io = sorted({s for s in undefined if HOST_IO_RE.match(s)})
    gate.check(not host_io, "product closure needs no host stdio or allocator",
               ", ".join(host_io))
    libm = classes.get("libm", [])
    who = callers_of(build_dir, objects, kept, set(libm))
    for sym in libm:
        print(f"    {sym:8s} <- {', '.join(who.get(sym, [])) or '?'}")
    size = read([SIZE, out]).splitlines()[-1].split()
    return {"objects": objects, "roots": list(PRODUCT_ROOTS),
            "text_bytes": int(size[0]), "data_bytes": int(size[1]), "bss_bytes": int(size[2]),
            "external": classes, "host_dependency_callers": who,
            "note": "Product code reachable from its entry points, linked without the harness, "
                    "emulators or any library. Undefined symbols are what a target must "
                    "provide. Not a camera fit claim."}


def core_dependency_gate(build_dir: Path, gate: Gate) -> None:
    symbols = []
    for obj in CORE_OBJECTS:
        for line in read([NM, "-u", build_dir / obj]).splitlines():
            parts = line.split()
            if len(parts) == 2:
                symbols.append(parts[1])
    ok, detail = check_core_dependencies(sorted(set(symbols)))
    gate.check(ok, "core object dependencies", detail)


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
    for marker in ("A0 image", "A1 initialisation", "A2 stock menus", "A3 Silver Lantern menu",
                   "A4 stock photography coexistence", "A5 resource ownership", "A6 shutdown",
                   "A7 photography path"):
        gate.check(f"\n{marker}" in log, f"{label}: gate group {marker} ran")
    for marker in (".data copied by the C runtime", "WAIT_CANON step touches no display",
                   "LCD equals the GUI frame", "no SL row is presented after the capture",
                   "concurrent mode made no card call", "nothing accumulates",
                   "not freed under the suspended step", "chart developed through the contract"):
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


def write_manifests(stage: Path, args, elf: Elf, totals: dict, worst, emu, git, digest,
                    report: dict, deps: dict):
    limits = json.loads(BUDGET_FILE.read_text())
    budgets = {
        "schema": "silver-lantern.arm-alpha-budget-report.v2",
        "measured_from": "bin/sl_alpha.elf (loadable sections), its symbol table and the "
                         ".su stack records",
        "limits": limits["limits"],
        "measured": totals,
        "stack_max_frame_bytes": worst[0],
        "stack_max_frame_function": worst[2],
        "camera_image_reserve_bytes": limits["reference"]["camera_image_reserve_bytes"],
        "camera_reserve_multiple": round(totals["static_total_bytes"] /
                                         limits["reference"]["camera_image_reserve_bytes"], 2),
        "deployable_firmware": False,
        "memory": report,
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
        "schema": "silver-lantern.arm-alpha-manifest.v2",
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
        "memory_split": {
            "portable_runtime_memory_bytes":
                report["groups"]["portable-runtime"]["memory_bytes"],
            "emulated_platform_memory_bytes":
                report["groups"]["emulated-platform"]["memory_bytes"],
            "application_harness_memory_bytes":
                report["groups"]["application-harness"]["memory_bytes"],
            "c_library_memory_bytes": report["groups"]["c-library"]["memory_bytes"],
            "unattributed_memory_bytes": report["unattributed"]["data_bytes"] +
                                         report["unattributed"]["bss_bytes"],
            "report": "BUDGETS.json memory",
        },
        "dependencies": deps,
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
    groups = link_groups()
    built = {p.name for p in elf_path.parent.glob("*.o")}
    gate.check(built == set(groups),
               "build objects match the classified link set",
               f"{len(built)} objects, {len(groups)} classified")
    report = memory_attribution(elf, elf_path.parent, groups)
    memory_totals = memory_gates(report, gate, limits["limits"])
    deps = dependency_gates(gate)
    core_dependency_gate(elf_path.parent, gate)
    deps["product_closure"] = product_closure_gate(elf_path.parent, gate)
    if memory_totals != {k: totals[k] for k in memory_totals}:
        gate.fail("memory report totals match the size gate")
    return gate, elf, totals, worst, limits, report, deps


def flow_release(args):
    files = input_files()
    digest = source_digest(files)
    git = git_state()
    args.epoch = source_date_epoch()
    print(f"source_tree_sha256 {digest}")
    print(f"git {git['commit']} ({git['branch']}), inputs clean: {git['clean']}")
    if args.require_clean and not git["clean"]:
        raise Failure(f"tracked inputs are dirty; commit before a release run (head {git['commit'][:12]})")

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

    gate, elf, totals, worst, limits, report, deps = gate_all(args, elf1)

    print("emulated run (qemu-arm user mode)")
    store1 = stage_storage(ARM_DIR / args.build / "run_emu1")
    rc, log = run_emulated(elf1, store1)
    gate.check(rc == 0, f"process exit status {rc}")
    check_run_output(log, gate, "run 1")
    arts1 = artifact_hashes(store1)
    gate.check(set(arts1) == set(ARTIFACTS), "every expected artifact produced")
    gate.check(ppm_is_rendered(store1 / "ALPHA_30D_LCD.PPM"), "30D LCD PPM carries a rendered screen")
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

    budgets, build_info = write_manifests(stage, args, elf, totals, worst, emu, git, digest,
                                           report, deps)
    summary = {
        "stage": str(stage),
        "elf_sha256": h1,
        "version": args.version,
        "source_tree_sha256": digest,
        "git_commit": git["commit"],
        "budgets": totals,
        "memory_split": {g: report["groups"][g]["memory_bytes"]
                         for g in report["groups"]},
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
    elf_path = ARM_DIR / args.build_dir / "sl_alpha.elf"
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
        ctrl = args.build_dir + "_ctrl"
        shutil.rmtree(ARM_DIR / ctrl, ignore_errors=True)
        ctrl_elf = build(args, ctrl, extra=["CFLAGS=-O1 -std=c99 -Wall -Wextra -Wno-unused-parameter"])
        return sha256_file(ctrl_elf) != sha256_file(elf_path)

    def memory_device():
        """Charging the device state to the harness must break the split."""
        groups = link_groups()
        with contextlib.redirect_stdout(io.StringIO()):
            report = memory_attribution(elf, elf_path.parent, groups, device_symbols=())
            gate = Gate()
            memory_gates(report, gate, limits["limits"])
        return gate.failures > 0

    def freeze_tamper():
        recorded = parse_freeze(FREEZE_FILE)
        rel = sorted(recorded)[0]
        forged = dict(recorded)
        forged[rel] = "0" * 64
        ok, _ = check_freeze(recorded_override=forged)
        return not ok

    def inventory_gap():
        groups = dict(link_groups())
        groups["unlisted_unit.o"] = "portable-runtime"
        ok, _, _ = check_inventory(groups)
        return not ok

    def persistence():
        ok, _ = check_persistence(["arm_alpha/sl_alpha.c"],
                                  extra={"arm_alpha/sl_alpha.c": "void f(void) { fopen(\"x\", \"rb\"); }"})
        return not ok

    def core_dependency():
        ok, _ = check_core_dependencies(["sl_rt_init", "memcpy", "system"])
        return not ok

    def closure_foreign():
        ok, _, _ = check_product_closure(["memcpy", "__aeabi_idiv", "sl_30d_emu_key"])
        return not ok

    def closure_unclassified():
        ok, _, _ = check_product_closure(["memcpy", "qsort"])
        return not ok

    def closure_host_io():
        ok, _, _ = check_product_closure(["memcpy", "fwrite", "realloc", "malloc"])
        return not ok

    def closure_profile():
        """The product profile must be load-bearing: without it the FILE modes come back."""
        ctrl = args.build_dir + "_noprofile"
        shutil.rmtree(ARM_DIR / ctrl, ignore_errors=True)
        build(args, ctrl, extra=["PRODUCT_DEFINES="])
        gate = Gate()
        with contextlib.redirect_stdout(io.StringIO()):
            product_closure_gate(ARM_DIR / ctrl, gate)
        return gate.failures > 0

    # Behaviour controls: the executable's own acceptance gates (A1..A7) must fail when the
    # product loses the property they check.  Each mutant edits one product source in a
    # temporary copy, rebuilds the host executable from the same link set and runs it.
    def behaviour(rel: str, old: str, new: str, gate_line: str):
        def fn():
            src = REPO / rel
            text = src.read_text(encoding="utf-8").replace("\r\n", "\n")
            if text.count(old) != 1:
                print(f"    mutation did not apply to {rel}")
                return False
            with tempfile.TemporaryDirectory() as tmp:
                tmpd = Path(tmp)
                mutant = tmpd / src.name
                mutant.write_text(text.replace(old, new), encoding="utf-8")
                sources = []
                for obj in sorted(link_groups()):
                    path = source_for(obj)
                    sources.append(str(mutant if path == src else path))
                cpp = [f"-I{REPO / d}" for d in ("arm_alpha", "runtime", "gui", "engine/src",
                                                 "engine", "payload/text")]
                exe = tmpd / "sl_alpha_mutant"
                build_proc = run(["cc", "-O2", "-std=c99", "-w", *cpp, "-o", str(exe), *sources,
                                  "-lm"], check=False)
                if build_proc.returncode != 0:
                    print(f"    mutant did not build: {rel}")
                    return False
                store = stage_storage(tmpd / "run")
                rc, log = run_host(exe, store)
                if rc < 0:          # killed by a signal: the mutant crashed the product
                    return True
                if rc == 0 or f"[FAIL] {gate_line}" not in log:
                    print(f"    exit {rc}; failing lines: " +
                          "; ".join(l.strip() for l in log.splitlines() if "[FAIL]" in l)[:400])
                    return False
                return True
        return fn

    def service_gap():
        emu = (REPO / "runtime" / "sl_30d_emu.c").read_text(encoding="utf-8")
        mutated = re.sub(r"\bs\.log\s*=", "s.log_disabled =", emu, count=1)
        if mutated == emu:
            return False
        ok, _, _ = check_services(emu_text=mutated)
        return not ok

    print("negative controls")
    control("text budget", budget, "1 KiB ceiling must fail")
    control("stack budget", stack, "64 B frame limit must fail")
    control("static/relocation gate", static_link, "the host PIE binary is not a static ET_EXEC")
    control("reproducibility comparison", determinism, "-O1 build hash differs from -O2")
    control("memory split", memory_device,
            "device state charged to the harness must fail the emulated-platform check")
    control("photography freeze", freeze_tamper, "a forged hash must not match the freeze")
    control("module inventory", inventory_gap, "an unclassified object must be rejected")
    control("persistence scan", persistence, "an fopen( in a camera-facing source must be caught")
    control("core dependencies", core_dependency, "a system( reference in a core object must fail")
    control("product closure: emulator", closure_foreign,
            "a product dependency on an emulator symbol must fail")
    control("product closure: new libc", closure_unclassified,
            "an unclassified dependency (qsort) must fail")
    control("product closure: host stdio", closure_host_io,
            "a host stdio/allocator dependency (fwrite/realloc/malloc) must fail")
    control("product closure: profile", closure_profile,
            "an engine build without SL_ENGINE_NO_HOST_IO must fail the closure gate")
    control("service boundary", service_gap, "a missing service assignment must be rejected")
    control("A1 storage withheld", behaviour(
        "runtime/sl_coexist.c", "    o->max_path_bytes = 0;\n    /* Capture-side",
        "    /* Capture-side",
        "the policy withholds every file capability in concurrent mode (R-29)"),
        "a policy that leaves the card path visible must fail A1")
    control("A4 display gate", behaviour(
        "runtime/sl_coexist.c",
        "static int cx_foreground(const sl_cx_t *cx) {\n"
        "    return cx->state == SL_CX_FOREGROUND && !cx->shooting && !cx->power_off && cx_guest_owns(cx);\n"
        "}",
        "static int cx_foreground(const sl_cx_t *cx) {\n    (void)cx; return 1;\n}",
        "no SL row is presented after the capture notification"),
        "drawing on after a capture between rows must fail A4")
    control("A6 power-off display", behaviour(
        "runtime/sl_coexist.c",
        "    cx_set_owner(cx, 0);                         /* Canon's screen, with or without notify */\n",
        "",
        "display returned and session released before the handler returns (SL-016)"),
        "a power-off that keeps the display must fail A6")
    control("A6 lifetime owner", behaviour(
        "runtime/sl_coexist.c",
        "    if (!cx->rt_busy) cx_release(cx);",
        "    if (1) cx_release(cx);",
        "display returned at once; the session is not freed under the suspended step"),
        "freeing the session under a suspended step must fail A6")
    control("A2 Canon keys", behaviour(
        "runtime/sl_input_30d.c",
        "    case 0xA1: return key(SL_30D_KEY_CANON, SL_INPUT_NONE, 0); /* INFO  */",
        "    case 0xA1: return key(SL_30D_KEY_NAV, SL_INPUT_SET, 1);    /* INFO  */",
        "INFO is Canon's even inside SL's menu: it returns the display"),
        "SL taking Canon's INFO key must fail A2")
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
    p.add_argument("--require-clean", action="store_true",
                   help="fail the release run if the tracked inputs have uncommitted changes")
    p.add_argument("--refreeze-photography", action="store_true",
                   help="explicitly re-record docs/PHOTOGRAPHY_FREEZE.sha256")
    args = p.parse_args()
    # Build directories are deleted with rmtree: keep them strictly inside arm_alpha/.
    for d in (args.build, args.build_dir, args.host_build_dir):
        if ARM_DIR.resolve() not in (ARM_DIR / d).resolve().parents:
            p.error(f"build directory must be inside arm_alpha/: {d!r}")
    return args


def main():
    args = parse_args()
    if args.refreeze_photography:
        write_freeze()
        print("Re-freeze recorded. Review the diff and commit it as a photography feature change.")
        return 0
    if args.controls:
        return flow_controls(args)
    if args.gate_only:
        gate, elf, totals, worst, limits, report, deps = gate_all(
            args, ARM_DIR / args.build_dir / "sl_alpha.elf")
        print(f"gate result: {'FAIL' if gate.failures else 'OK'}")
        return 0 if gate.failures == 0 else 2
    return flow_release(args)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Failure as e:
        print(str(e), file=sys.stderr)
        raise SystemExit(2)
