#!/usr/bin/env python3
"""Automated smoke tests for a staged Silver Lantern host release.

Usage:
    python3 tools/smoke_host_release.py dist/silver-lantern-v0.1.0-alpha-host-linux-x86_64

The tests are host-only. They do not claim camera compatibility.
"""
from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path


class SmokeError(RuntimeError):
    pass


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def run(cmd: list[str], cwd: Path | None = None) -> subprocess.CompletedProcess:
    return subprocess.run(
        cmd,
        cwd=str(cwd) if cwd else None,
        stdin=subprocess.DEVNULL,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )


def assert_true(cond: bool, msg: str) -> None:
    if not cond:
        raise SmokeError(msg)


def write_ppm_p6(path: Path, w: int, h: int, rgb: tuple[int, int, int]) -> None:
    header = f"P6\n{w} {h}\n255\n".encode("ascii")
    body = bytes(rgb) * (w * h)
    path.write_bytes(header + body)


def write_ppm_gradient(path: Path, w: int, h: int) -> None:
    header = f"P6\n{w} {h}\n255\n".encode("ascii")
    pix = bytearray()
    for y in range(h):
        for x in range(w):
            r = int(x * 255 / max(1, w - 1))
            g = int(y * 255 / max(1, h - 1))
            b = int(((x + y) * 255) / max(1, w + h - 2))
            pix.extend([r, g, b])
    path.write_bytes(header + bytes(pix))


def check_required_files(stage: Path) -> None:
    required = [
        "VERSION",
        "MANIFEST.json",
        "SHA256SUMS",
        "BUILD_INFO.json",
        "LICENSE",
        "THIRD_PARTY_LICENSES.md",
        "docs/CAPABILITIES.md",
        "docs/HOST_RELEASE.md",
        "bin/sl",
        "bin/slsim",
    ]
    for rel in required:
        assert_true((stage / rel).exists(), f"missing required file: {rel}")


def check_manifest(stage: Path) -> dict:
    manifest = json.loads((stage / "MANIFEST.json").read_text(encoding="utf-8"))
    assert_true(manifest.get("schema") == "silver-lantern.host-release-manifest.v1", "bad manifest schema")
    assert_true(manifest.get("host_only") is True, "manifest must be host_only")
    components = manifest.get("components", [])
    assert_true(isinstance(components, list) and components, "manifest components missing")
    seen = set()
    for c in components:
        rel = c["path"]
        assert_true(rel not in seen, f"duplicate manifest path: {rel}")
        seen.add(rel)
        p = stage / rel
        assert_true(p.exists(), f"manifest component missing: {rel}")
        actual = sha256_file(p)
        assert_true(actual == c["sha256"], f"sha256 mismatch for {rel}: manifest={c['sha256']} actual={actual}")
        assert_true(p.stat().st_size == c["size_bytes"], f"size mismatch for {rel}")
    return manifest


def check_sha256sums(stage: Path) -> None:
    lines = [l for l in (stage / "SHA256SUMS").read_text(encoding="utf-8").splitlines() if l.strip()]
    assert_true(lines, "SHA256SUMS is empty")
    seen = set()
    for line in lines:
        assert_true("  " in line, f"malformed SHA256SUMS line: {line}")
        digest, rel = line.split("  ", 1)
        assert_true(rel not in seen, f"duplicate SHA256SUMS path: {rel}")
        seen.add(rel)
        p = stage / rel
        assert_true(p.exists(), f"SHA256SUMS references missing file: {rel}")
        actual = sha256_file(p)
        assert_true(actual == digest, f"SHA256SUMS mismatch for {rel}")
    # every file except SHA256SUMS itself should be present
    for p in sorted(stage.rglob("*")):
        if not p.is_file() or p.name == "SHA256SUMS":
            continue
        rel = p.relative_to(stage).as_posix()
        assert_true(rel in seen, f"file missing from SHA256SUMS: {rel}")


def check_capability_boundary(stage: Path) -> None:
    text = (stage / "docs" / "CAPABILITIES.md").read_text(encoding="utf-8", errors="replace")
    for needle in ["Working host features", "Unverified / not claimed for camera", "host-only"]:
        assert_true(needle.lower() in text.lower(), f"CAPABILITIES.md missing boundary marker: {needle}")
    assert_true("[feat]" in text.lower() and "[photo]" in text.lower(), "CAPABILITIES.md missing camera evidence-tag boundary markers")
    assert_true("camera runtime claims" in text.lower() or "not claimed for camera" in text.lower(), "CAPABILITIES.md missing camera-claims boundary")


def check_cli(stage: Path) -> None:
    sl = stage / "bin" / "sl"
    slsim = stage / "bin" / "slsim"
    if os.name != "nt":
        os.chmod(sl, 0o755)
        os.chmod(slsim, 0o755)

    p = run([str(sl)])
    assert_true(p.returncode == 2, f"sl with no args should exit 2, got {p.returncode}: {p.stdout}")
    assert_true("usage" in p.stdout.lower(), "sl usage missing")

    p = run([str(slsim), "--help"])
    # slsim may exit 0 or 2 for help; accept either as long as it runs
    assert_true(p.returncode in (0, 1, 2), f"slsim --help unexpected exit {p.returncode}: {p.stdout}")

    profiles = sorted((stage / "share" / "silver-lantern" / "profiles").glob("*.film"))
    assert_true(profiles, "no film profiles packaged")

    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        inp = tmp / "in.ppm"
        out = tmp / "out.ppm"
        out2 = tmp / "out2.ppm"
        write_ppm_gradient(inp, 32, 24)

        p = run([str(sl), "film", str(profiles[0]), str(inp), str(out)])
        assert_true(p.returncode == 0, f"sl film failed: {p.stdout}")
        assert_true(out.exists() and out.stat().st_size > 0, "sl film output missing")

        # expo/merge
        in2 = tmp / "in2.ppm"
        write_ppm_p6(in2, 32, 24, (120, 120, 120))
        p = run([str(sl), "expo", "avg", str(out2), str(inp), str(in2)])
        assert_true(p.returncode == 0, f"sl expo failed: {p.stdout}")
        assert_true(out2.exists() and out2.stat().st_size > 0, "sl expo output missing")


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: smoke_host_release.py <staged-release-dir>", file=sys.stderr)
        return 2
    stage = Path(sys.argv[1]).resolve()
    assert_true(stage.exists() and stage.is_dir(), f"stage dir not found: {stage}")

    checks = [
        ("required files", lambda: check_required_files(stage)),
        ("manifest integrity", lambda: check_manifest(stage)),
        ("sha256sums integrity", lambda: check_sha256sums(stage)),
        ("capability boundary", lambda: check_capability_boundary(stage)),
        ("cli smoke", lambda: check_cli(stage)),
    ]
    for name, fn in checks:
        fn()
        print(f"PASS: {name}")
    print(f"SMOKE OK: {stage}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except SmokeError as e:
        print(f"FAIL: {e}", file=sys.stderr)
        raise SystemExit(1)
