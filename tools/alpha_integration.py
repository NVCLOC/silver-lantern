#!/usr/bin/env python3
"""alpha_integration.py -- authoritative gate runner for the offline embedded alpha.

It does not add a second build system: the build stays in runtime/Makefile
(`alpha`, `alpha-arm`, `alpha-symbols`). This script checks provenance, the photography
freeze, the linked module inventory, the service boundary, the symbol surface and the
absence of persistence paths; it then runs the host and armv5te targets, and records a
reproducible manifest under release/alpha/.

Offline only: no camera, no FIR/BIN, no bootflag, no flash, no card write. A PASS here is
evidence of the host/emulated integration only ([SRC] [HOST] [EMU]), never camera behaviour.

usage:
  python3 tools/alpha_integration.py                 # run every gate
  python3 tools/alpha_integration.py --require-clean # ... and fail on a dirty tree
  python3 tools/alpha_integration.py --refreeze      # explicitly re-record the photo freeze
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
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RUNTIME = ROOT / "runtime"
DOC = ROOT / "docs" / "ALPHA_INTEGRATION.md"
FREEZE = ROOT / "docs" / "PHOTOGRAPHY_FREEZE.sha256"
RELEASE = ROOT / "release" / "alpha" / "v0.1.0-alpha-embedded"
HOST_BIN = RUNTIME / "build" / "host" / "alpha_integration"
ARM_BIN = RUNTIME / "build" / "arm" / "alpha_integration.elf"

SERVICES = [
    "display_begin", "display_end", "input_pop", "reserve_base", "reserve_size",
    "card_present", "log",
]

# Photography feature surface frozen for this alpha. Changing any of these is a feature
# change and must be an explicit re-freeze plus a recorded rationale.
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
] + [str(p.relative_to(ROOT)) for p in sorted((ROOT / "engine" / "profiles").glob("*.film"))]

CAMERA_FACING = [
    "runtime/alpha_integration.c", "runtime/sl_30d.c", "runtime/sl_30d_emu.c",
    "runtime/sl_runtime.c", "runtime/sl_coexist.c", "runtime/sl_cr2src.c",
    "gui/sl_gui_model.c",
]
FORBIDDEN_PERSISTENCE = [
    "0xF8000004", "0xFF800000", "EnableBootDisk", "DisableBootDisk",
    "fopen(", "fwrite(", "system(", "rename(", "remove(",
]


def git_env() -> dict:
    """Make Linux git understand a Windows-created worktree (and CRLF checkouts)."""
    env = os.environ.copy()
    dotgit = ROOT / ".git"
    if dotgit.is_file():
        m = re.search(r"gitdir:\s*(.+)", dotgit.read_text(encoding="utf-8", errors="replace"))
        if m:
            gd = m.group(1).strip()
            if os.name != "nt" and re.match(r"^[A-Za-z]:[\\/]", gd):
                gd = "/mnt/" + gd[0].lower() + gd[2:].replace("\\", "/")
            env["GIT_DIR"] = gd
            env["GIT_WORK_TREE"] = str(ROOT)
    return env


def run(cmd: list[str], cwd: Path = ROOT, check: bool = False,
        env: dict | None = None) -> subprocess.CompletedProcess:
    print("  $ " + " ".join(cmd))
    return subprocess.run(cmd, cwd=cwd, text=True, capture_output=True, check=check,
                          env=env if env is not None else os.environ.copy())


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    h.update(path.read_bytes())
    return h.hexdigest()


def sha256_text(path: Path) -> str:
    """Line-ending independent hash for source files (the manifest is cross-platform)."""
    return hashlib.sha256(path.read_bytes().replace(b"\r\n", b"\n")).hexdigest()


def git_exe() -> str:
    """Prefer native git in a WSL checkout: the shared repo's packed-refs is tolerated by
    git.exe but not by every Linux git build. Never modify the shared git metadata."""
    return shutil.which("git.exe") or "git"


def git(*args: str) -> subprocess.CompletedProcess:
    exe = git_exe()
    env = None if exe.lower().endswith(".exe") else git_env()
    return run([exe, "-c", "core.autocrlf=true", *args], env=env)


# ---------------------------------------------------------------- freeze

def freeze_entries() -> list[tuple[str, str]]:
    out = []
    for rel in sorted(set(FROZEN)):
        p = ROOT / rel
        if not p.is_file():
            raise SystemExit(f"freeze: missing frozen file {rel}")
        out.append((sha256_text(p), rel))
    return out


def write_freeze(entries: list[tuple[str, str]]) -> None:
    lines = ["# Photography feature freeze -- offline embedded alpha.",
             "# Verify with: python3 tools/alpha_integration.py",
             "# Re-record only with: python3 tools/alpha_integration.py --refreeze",
             ""]
    lines += [f"{h}  {rel}" for h, rel in entries]
    FREEZE.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"  freeze recorded: {len(entries)} files -> {FREEZE.relative_to(ROOT)}")


def check_freeze() -> tuple[bool, str]:
    if not FREEZE.is_file():
        return False, f"freeze manifest missing: {FREEZE.relative_to(ROOT)}"
    recorded: dict[str, str] = {}
    for line in FREEZE.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        parts = line.split(None, 1)
        if len(parts) != 2:
            return False, f"malformed freeze line: {line!r}"
        recorded[parts[1].strip()] = parts[0]
    actual = dict((rel, h) for h, rel in freeze_entries())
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


# ---------------------------------------------------------------- inventory / services

def make_var(text: str, name: str) -> list[str]:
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
    raise SystemExit(f"inventory: variable {name} not found in runtime/Makefile")


def linked_modules() -> list[str]:
    mk = (RUNTIME / "Makefile").read_text(encoding="utf-8")
    portable = make_var(mk, "PORTABLE")
    sim = make_var(mk, "SIM")
    mods = portable + ["sl_30d.c", "sl_30d_emu.c", "alpha_integration.c"]
    mods += [m for m in sim if m == "sl_input.c"]
    return sorted(set(mods))


def check_inventory() -> tuple[bool, str]:
    doc = DOC.read_text(encoding="utf-8") if DOC.is_file() else ""
    if not doc:
        return False, f"inventory doc missing: {DOC.relative_to(ROOT)}"
    mods = linked_modules()
    undoc = [m for m in mods if Path(m).name not in doc]
    really_missing = []
    for m in mods:
        name = Path(m).name
        if (RUNTIME / m).is_file():
            continue
        if not any((d / name).is_file() for d in (ROOT / "engine" / "src", ROOT / "gui",
                                                  ROOT / "payload" / "text")):
            really_missing.append(m)
    if undoc:
        return False, "linked modules not documented: " + ", ".join(sorted(undoc))
    if really_missing:
        return False, "linked sources not found: " + ", ".join(sorted(really_missing))
    return True, f"{len(mods)} linked modules exist and are documented"


def fields_of(header: Path, typedef: str) -> list[str]:
    text = header.read_text(encoding="utf-8")
    m = re.search(r"typedef struct \{(.*?)\}\s*" + re.escape(typedef) + r"\s*;", text, re.S)
    if not m:
        raise SystemExit(f"service ledger: {typedef} not found in {header}")
    return re.findall(r"\(\*\s*(\w+)\s*\)", m.group(1))


def check_services() -> tuple[bool, str, dict]:
    svc_fields = fields_of(RUNTIME / "sl_30d.h", "sl_30d_services_t")
    contract_fields = fields_of(RUNTIME / "sl_contract.h", "sl_platform_t")
    if svc_fields != SERVICES:
        return False, "service table changed: " + ", ".join(svc_fields), {}
    emu = (RUNTIME / "sl_30d_emu.c").read_text(encoding="utf-8")
    no_impl = [f for f in svc_fields if not re.search(rf"\bs\.{re.escape(f)}\s*=", emu)]
    if no_impl:
        return False, "emulated body misses services: " + ", ".join(no_impl), {}
    # Any other C file that assigns most of the service table is a second body. A test may
    # deliberately blank one field, so require a quorum rather than a single assignment.
    others = []
    for p in sorted(ROOT.glob("runtime/*.c")):
        if p.name == "sl_30d_emu.c" or p.name.startswith("test_"):
            continue
        text = p.read_text(encoding="utf-8", errors="replace")
        assigned = [f for f in svc_fields if re.search(rf"\.\s*{re.escape(f)}\s*=", text)]
        if len(assigned) >= 5:
            others.append(p.name)
    if others:
        return False, "unexpected service body(s): " + ", ".join(others), {}
    adapter = (RUNTIME / "sl_30d.c").read_text(encoding="utf-8")
    missing = [f for f in contract_fields if not re.search(rf"\bp\.{re.escape(f)}\s*=", adapter)]
    if missing:
        return False, "adapter table misses contract entries: " + ", ".join(missing), {}
    detail = {
        "contract_entries": len(contract_fields),
        "service_entries": len(svc_fields),
        "emulated_body": len(svc_fields),
        "camera_body": 0,
    }
    return (True,
            f"{len(svc_fields)}/{len(svc_fields)} services implemented by the emulated body; "
            f"camera body absent; {len(contract_fields)}/{len(contract_fields)} contract entries set",
            detail)


def check_persistence() -> tuple[bool, str]:
    hits = []
    for rel in CAMERA_FACING:
        p = ROOT / rel
        if not p.is_file():
            return False, f"camera-facing source missing: {rel}"
        text = p.read_text(encoding="utf-8", errors="replace")
        for token in FORBIDDEN_PERSISTENCE:
            pat = re.escape(token)
            if token.endswith("("):
                pat = r"(?<![A-Za-z0-9_])" + pat
            if re.search(pat, text):
                hits.append(f"{rel}:{token}")
    if hits:
        return False, "persistence/file token in camera-facing code: " + ", ".join(hits)
    return True, f"{len(CAMERA_FACING)} camera-facing sources carry no flash/bootflag/file call"


# ---------------------------------------------------------------- runs

def parse_alpha(stdout: str) -> tuple[bool, int, int]:
    m = re.search(r"ALPHA INTEGRATION: (PASS|FAIL) \((\d+) checks, (\d+) failed\)", stdout)
    if not m:
        return False, 0, 0
    return m.group(1) == "PASS", int(m.group(2)), int(m.group(3))


def run_gate(gates: list[dict], gid: str, title: str, fn) -> bool:
    print(f"\n-- {gid} {title}")
    ok, detail, *rest = fn()
    gates.append({"id": gid, "title": title, "result": "PASS" if ok else "FAIL",
                  "detail": detail, **({"data": rest[0]} if rest and rest[0] else {})})
    print(f"  {'PASS' if ok else 'FAIL'}  {detail}")
    return ok


def manifest(gates: list[dict], toolchain: dict, detail: dict) -> None:
    mods = []
    for m in linked_modules():
        p = None
        for cand in [RUNTIME / m, ROOT / m] + [d / Path(m).name for d in
                                              (ROOT / "engine" / "src", ROOT / "gui",
                                               ROOT / "payload" / "text")]:
            if cand.is_file():
                p = cand
                break
        if p:
            mods.append({"module": m, "path": str(p.relative_to(ROOT)), "sha256": sha256_text(p)})
    arts = []
    for p, kind in ((HOST_BIN, "host"), (ARM_BIN, "armv5te")):
        if p.is_file():
            arts.append({"path": str(p.relative_to(ROOT)), "kind": kind, "sha256": sha256(p)})
    head = git("rev-parse", "HEAD").stdout.strip()
    epoch = git("log", "-1", "--format=%ct").stdout.strip()
    branch = git("rev-parse", "--abbrev-ref", "HEAD").stdout.strip()
    data = {
        "release": "v0.1.0-alpha-embedded",
        "kind": "offline-executable-integration-target",
        "not_a_firmware_installer": True,
        "contract": {"major": 0, "minor": 2},
        "git": {"head": head, "branch": branch},
        "source_date_epoch": int(epoch) if epoch.isdigit() else 0,
        "toolchain": toolchain,
        "photography_freeze": {
            "manifest": str(FREEZE.relative_to(ROOT)),
            "files": len(FROZEN),
            "sha256": sha256_text(FREEZE),
        },
        "services": detail,
        "modules": mods,
        "artifacts": arts,
        "gates": gates,
        "result": "PASS" if all(g["result"] == "PASS" for g in gates) else "FAIL",
    }
    RELEASE.mkdir(parents=True, exist_ok=True)
    (RELEASE / "ALPHA_MANIFEST.json").write_text(json.dumps(data, indent=2, sort_keys=True) + "\n",
                                                 encoding="utf-8")
    sums = [f"{a['sha256']}  {a['path']}" for a in arts]
    (RELEASE / "SHA256SUMS").write_text("\n".join(sorted(sums)) + "\n", encoding="utf-8")
    src = ["# LF-normalized source hashes (Windows and Linux checkouts agree).",
           "# Recompute with tools/alpha_integration.py; artifacts are in SHA256SUMS."]
    src += [f"{m['sha256']}  {m['path']}" for m in mods]
    src.append(f"{sha256_text(FREEZE)}  {FREEZE.relative_to(ROOT)}")
    (RELEASE / "SOURCE_SHA256SUMS").write_text("\n".join(src) + "\n", encoding="utf-8")
    print(f"\n  manifest: {RELEASE.relative_to(ROOT)}/ALPHA_MANIFEST.json")


def main() -> int:
    ap = argparse.ArgumentParser(description="offline embedded alpha integration gates")
    ap.add_argument("--require-clean", action="store_true",
                    help="fail if the worktree has uncommitted changes")
    ap.add_argument("--refreeze", action="store_true",
                    help="explicitly re-record docs/PHOTOGRAPHY_FREEZE.sha256")
    args = ap.parse_args()

    print("Silver Lantern -- offline embedded alpha integration gates")
    if args.refreeze:
        write_freeze(freeze_entries())
        print("Re-freeze recorded. Review the diff and commit it as a photography feature change.")
        return 0

    gates: list[dict] = []
    detail: dict = {}
    ok = True

    def provenance():
        rh = git("rev-parse", "HEAD")
        rb = git("rev-parse", "--abbrev-ref", "HEAD")
        rs = git("status", "--porcelain")
        head = rh.stdout.strip()
        branch = rb.stdout.strip()
        if rh.returncode != 0 or not head:
            return False, "git HEAD resolution failed: " + (rh.stderr.strip() or "no output")
        if rb.returncode != 0 or not branch:
            return False, "git branch resolution failed: " + (rb.stderr.strip() or "no output")
        if rs.returncode != 0:
            return False, "git status failed: " + (rs.stderr.strip() or "no output")
        dirty = bool(rs.stdout.strip())
        if args.require_clean and dirty:
            return False, f"tracked changes present (commit before release run); head {head[:12]}"
        return True, f"branch {branch} at {head[:12]}, tracked changes: {'yes' if dirty else 'no'}"

    def host_run():
        r = run(["make", "-C", str(RUNTIME), "alpha"], cwd=ROOT)
        passed, checks, failed = parse_alpha(r.stdout)
        if r.returncode != 0 or not passed:
            return False, f"host target failed (exit {r.returncode}, {checks} checks, {failed} failed)"
        return True, f"host target PASS ({checks} checks, 0 failed)"

    def arm_run():
        r = run(["make", "-C", str(RUNTIME), "alpha-arm"], cwd=ROOT)
        passed, checks, failed = parse_alpha(r.stdout)
        if r.returncode != 0 or not passed:
            return False, f"armv5te/qemu target failed (exit {r.returncode}, {checks} checks, {failed} failed)"
        return True, f"armv5te/qemu target PASS ({checks} checks, 0 failed)"

    def symbol_run():
        r = run(["make", "-C", str(RUNTIME), "alpha-symbols"], cwd=ROOT)
        if r.returncode != 0:
            return False, "symbol gate failed: " + r.stdout.strip().splitlines()[-1]
        return True, "linked ELF resolved; core objects contract/libc only; no host helper"

    ok &= run_gate(gates, "A1", "provenance", provenance)
    ok &= run_gate(gates, "A2", "module inventory", check_inventory)
    ok &= run_gate(gates, "A3", "photography freeze", check_freeze)
    ok &= run_gate(gates, "A4", "service boundary", lambda: check_services())
    # check_services returns third element; run_gate captures it as data
    detail = next((g.get("data") for g in gates if g["id"] == "A4"), None) or {}
    ok &= run_gate(gates, "A5", "persistence-free sources", check_persistence)
    ok &= run_gate(gates, "A6", "host integration target", host_run)
    ok &= run_gate(gates, "A7", "armv5te integration target", arm_run)
    ok &= run_gate(gates, "A8", "symbol surface", symbol_run)

    toolchain = {
        "host_cc": run(["cc", "--version"]).stdout.splitlines()[0],
        "arm_cc": run(["arm-none-eabi-gcc", "--version"]).stdout.splitlines()[0],
        "qemu_arm": " ".join(run(["qemu-arm", "--version"]).stdout.splitlines()[0].split()[0:3]),
        "python": sys.version.split()[0],
    }

    print("\n== ALPHA INTEGRATION GATES ==")
    for g in gates:
        print(f"  {g['result']:4}  {g['id']}  {g['title']}: {g['detail']}")
    result = all(g["result"] == "PASS" for g in gates)
    print(f"\nRESULT: {'PASS' if result else 'FAIL'} -- offline only; no camera claim")

    if result:
        manifest(gates, toolchain, detail)
    else:
        print("  manifest not written: a gate failed")
    return 0 if result else 1


if __name__ == "__main__":
    sys.exit(main())
