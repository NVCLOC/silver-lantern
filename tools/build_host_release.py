#!/usr/bin/env python3
"""Build a reproducible Silver Lantern host release package.

Produces host binaries, build manifests, component hashes, and a staged
release directory. Intended to run from the repository root via WSL/Linux:

    python3 tools/build_host_release.py

The script does not require proprietary Canon firmware. Camera firmware/FIR
artifacts are intentionally excluded from the host release.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
VERSION_FILE = REPO / "VERSION"
DEFAULT_DIST = REPO / "dist"
RELEASE_MANIFEST_DIR = REPO / "release" / "host"

HOST_BINARIES = ["sl", "slsim"]
PROFILE_GLOB = "engine/profiles/*.film"
BRANDING_DIR = REPO / "assets" / "branding"
DOCS = [
    REPO / "LICENSE",
    REPO / "THIRD_PARTY_LICENSES.md",
    REPO / "README.md",
    REPO / "docs" / "CAPABILITIES.md",
    REPO / "docs" / "HOST_RELEASE.md",
]
EXTRA_FILES = [REPO / "VERSION"]


class CmdError(RuntimeError):
    pass


def run(cmd: list[str], cwd: Path | None = None, env: dict[str, str] | None = None) -> str:
    proc = subprocess.run(
        cmd,
        cwd=str(cwd or REPO),
        env=env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    if proc.returncode != 0:
        raise CmdError(f"command failed ({proc.returncode}): {' '.join(cmd)}\n{proc.stdout}")
    return proc.stdout


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def git(cmd: list[str]) -> str:
    return run(["git", *cmd], cwd=REPO).strip()


def git_commit() -> str:
    return git(["rev-parse", "HEAD"])


def source_date_epoch() -> str:
    env = os.environ.get("SOURCE_DATE_EPOCH")
    if env:
        return env
    try:
        return git(["log", "-1", "--format=%ct", "HEAD"])
    except Exception:
        return str(int(datetime.now(timezone.utc).timestamp()))


def iso_utc(epoch: str) -> str:
    return datetime.fromtimestamp(int(epoch), tz=timezone.utc).isoformat().replace("+00:00", "Z")


def tool_version(cmd: list[str]) -> str:
    try:
        out = run(cmd)
    except Exception as e:
        return f"unavailable: {e}"
    return out.strip().splitlines()[0] if out.strip() else "unknown"


def detect_platform() -> str:
    sysname = platform.system().lower()
    machine = platform.machine().lower()
    machine = {
        "x86_64": "x86_64",
        "amd64": "x86_64",
        "aarch64": "aarch64",
        "arm64": "aarch64",
    }.get(machine, machine)
    return f"{sysname}-{machine}"


def copy_file(src: Path, dst: Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)


def collect_files(root: Path) -> list[Path]:
    return sorted([p for p in root.rglob("*") if p.is_file()])


def component_entry(name: str, path: Path, root: Path, kind: str, status: str, notes: str = "") -> dict:
    rel = path.relative_to(root).as_posix()
    return {
        "name": name,
        "path": rel,
        "kind": kind,
        "status": status,
        "sha256": sha256_file(path),
        "size_bytes": path.stat().st_size,
        "notes": notes,
    }


def build_engine(jobs: int, skip_tests: bool) -> None:
    env = os.environ.copy()
    env.setdefault("SOURCE_DATE_EPOCH", source_date_epoch())
    run(["make", "-C", "engine", "clean"], env=env)
    run(["make", "-C", "engine", f"-j{jobs}"], env=env)
    if not skip_tests:
        run(["make", "-C", "engine", "test"], env=env)


def stage_release(stage: Path) -> dict:
    if stage.exists():
        shutil.rmtree(stage)
    (stage / "bin").mkdir(parents=True)
    (stage / "share" / "silver-lantern" / "profiles").mkdir(parents=True)
    (stage / "share" / "silver-lantern" / "assets").mkdir(parents=True)
    (stage / "docs").mkdir(parents=True)

    components = []

    for name in HOST_BINARIES:
        src = REPO / "engine" / name
        if not src.exists():
            raise CmdError(f"missing host binary: {src}")
        dst = stage / "bin" / name
        copy_file(src, dst)
        dst.chmod(0o755)
        components.append(
            component_entry(
                name,
                dst,
                stage,
                "host-binary",
                "working-host",
                "Built from engine/ via make; host-only executable.",
            )
        )

    for profile in sorted(REPO.glob(PROFILE_GLOB)):
        dst = stage / "share" / "silver-lantern" / "profiles" / profile.name
        copy_file(profile, dst)
        components.append(
            component_entry(
                f"profile:{profile.stem}",
                dst,
                stage,
                "film-profile",
                "working-host",
                "Portable film profile data; photographic calibration unverified on camera.",
            )
        )

    if BRANDING_DIR.exists():
        dst_brand = stage / "share" / "silver-lantern" / "assets" / "branding"
        shutil.copytree(BRANDING_DIR, dst_brand)
        for p in collect_files(dst_brand):
            components.append(
                component_entry(
                    f"branding:{p.name}",
                    p,
                    stage,
                    "branding-asset",
                    "official-v3-branding",
                    "Official V3 Shutter Lantern mark and branding assets.",
                )
            )

    for doc in DOCS:
        if doc.exists():
            dst = stage / "docs" / doc.name if doc.parent.name == "docs" else stage / doc.name
            copy_file(doc, dst)
            components.append(
                component_entry(
                    f"doc:{doc.name}",
                    dst,
                    stage,
                    "documentation",
                    "informational",
                    "Documentation included in release package.",
                )
            )

    for extra in EXTRA_FILES:
        if extra.exists():
            dst = stage / extra.name
            copy_file(extra, dst)
            components.append(
                component_entry(
                    f"meta:{extra.name}",
                    dst,
                    stage,
                    "metadata",
                    "informational",
                    "",
                )
            )

    components.sort(key=lambda c: c["path"])
    return {"components": components}


def write_manifest(stage: Path, components: list[dict], build_info: dict) -> None:
    manifest = {
        "schema": "silver-lantern.host-release-manifest.v1",
        "product": "silver-lantern",
        "release": build_info["version"],
        "release_channel": "alpha",
        "host_only": True,
        "git_commit": build_info["git_commit"],
        "build_time_utc": build_info["build_time_utc"],
        "platform": build_info["platform"],
        "components": components,
        "capability_boundary": {
            "working_host_features": "See docs/CAPABILITIES.md; host engine CLI, profiles, and tests validated on host.",
            "unverified_camera_features": "No [FEAT]/[PHOTO] camera runtime claims for this host release. Camera execution is limited to documented volatile experiments; normal shooting/runtime integration is unverified.",
        },
    }
    (stage / "MANIFEST.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    sums = []
    for p in collect_files(stage):
        if p.name == "SHA256SUMS":
            continue
        sums.append(f"{sha256_file(p)}  {p.relative_to(stage).as_posix()}")
    (stage / "SHA256SUMS").write_text("\n".join(sums) + "\n", encoding="utf-8")


def write_build_info(stage: Path, args: argparse.Namespace) -> dict:
    epoch = source_date_epoch()
    info = {
        "product": "silver-lantern",
        "version": args.version,
        "git_commit": git_commit(),
        "git_branch": git(["rev-parse", "--abbrev-ref", "HEAD"]),
        "source_date_epoch": epoch,
        "build_time_utc": iso_utc(epoch),
        "platform": detect_platform(),
        "python": sys.version.split()[0],
        "toolchain": {
            "cc": tool_version([os.environ.get("CC", "cc"), "--version"]),
            "make": tool_version(["make", "--version"]),
            "uname": tool_version(["uname", "-a"]),
        },
        "build_commands": ["(build skipped: existing engine binaries staged)"] if args.skip_build else [
            "make -C engine clean",
            f"make -C engine -j{args.jobs}",
            *(["(tests skipped)"] if args.skip_tests else ["make -C engine test"]),
        ],
        "reproducibility_notes": [
            "Binary hashes depend on host toolchain, libc, and environment; BUILD_INFO records them.",
            "SOURCE_DATE_EPOCH is set from git commit time when not provided.",
            "No proprietary Canon firmware, decrypted firmware, or private RAW fixtures are packaged.",
            "Camera/FIR artifacts are excluded from the host release; see FIR_MANIFEST.md for research artifact provenance.",
        ],
    }
    (stage / "BUILD_INFO.json").write_text(json.dumps(info, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return info


def write_release_manifest_copy(stage: Path, version: str) -> Path:
    out_dir = RELEASE_MANIFEST_DIR / f"v{version}"
    out_dir.mkdir(parents=True, exist_ok=True)
    for name in ["MANIFEST.json", "SHA256SUMS", "BUILD_INFO.json"]:
        shutil.copy2(stage / name, out_dir / name)
    return out_dir


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser()
    p.add_argument("--version", default=VERSION_FILE.read_text(encoding="utf-8").strip() if VERSION_FILE.exists() else "0.1.0-alpha")
    p.add_argument("--dist", default=str(DEFAULT_DIST))
    p.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    p.add_argument("--skip-build", action="store_true", help="Use existing engine binaries; still stages and hashes.")
    p.add_argument("--skip-tests", action="store_true", help="Build but skip make test (not recommended for release).")
    p.add_argument("--no-release-copy", action="store_true", help="Do not copy manifest files into release/host/v<version>/.")
    args = p.parse_args()
    # The version becomes one directory component and is rm -rf'd when staging.
    if (not args.version or args.version in (".", "..")
            or Path(args.version).name != args.version
            or "/" in args.version or "\\" in args.version):
        p.error(f"--version must be a single path component: {args.version!r}")
    return args


def main() -> int:
    args = parse_args()
    dist = Path(args.dist)
    dist.mkdir(parents=True, exist_ok=True)
    stage_name = f"silver-lantern-v{args.version}-host-{detect_platform()}"
    stage = dist / stage_name

    if not args.skip_build:
        build_engine(args.jobs, args.skip_tests)

    staged = stage_release(stage)
    build_info = write_build_info(stage, args)
    build_info_component = component_entry(
        "meta:BUILD_INFO.json",
        stage / "BUILD_INFO.json",
        stage,
        "metadata",
        "informational",
        "Build environment and reproducibility metadata.",
    )
    staged["components"].append(build_info_component)
    staged["components"].sort(key=lambda c: c["path"])
    write_manifest(stage, staged["components"], build_info)

    release_copy = None
    if not args.no_release_copy:
        release_copy = write_release_manifest_copy(stage, args.version)

    summary = {
        "stage": str(stage),
        "version": args.version,
        "git_commit": build_info["git_commit"],
        "platform": build_info["platform"],
        "component_count": len(staged["components"]),
        "manifest_sha256": sha256_file(stage / "MANIFEST.json"),
        "sha256sums_sha256": sha256_file(stage / "SHA256SUMS"),
        "release_manifest_copy": str(release_copy) if release_copy else None,
    }
    print(json.dumps(summary, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except CmdError as e:
        print(str(e), file=sys.stderr)
        raise SystemExit(2)
