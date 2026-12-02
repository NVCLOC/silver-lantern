"""Locate, build and drive the native Silver Lantern engine bridge.

The bridge is a thin C command-line program that links the unmodified engine
sources. Building it writes only under ``desktop/build``; no engine source is
edited. All image processing happens in the engine, not in Python.
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import threading
from pathlib import Path
from typing import Callable, Iterable, Sequence

from . import paths

ProgressFn = Callable[[float, str], None]


class EngineError(RuntimeError):
    pass


ENGINE_SOURCES = [
    "src/color.c",
    "src/image.c",
    "src/film.c",
    "src/grain.c",
    "src/expo.c",
    "src/profile_io.c",
    "src/preview.c",
    "src/cr2_meta.c",
    "src/lj92.c",
    "src/jpeg.c",
    "src/cr2_decode.c",
    "src/raw_dev.c",
]

NATIVE_SOURCES = [
    "desktop/native/bridge.c",
    "desktop/native/tiff_writer.c",
]


def _source_paths() -> list[Path]:
    root = paths.repo_root()
    return [root / s for s in NATIVE_SOURCES] + [paths.engine_dir() / s for s in ENGINE_SOURCES]


def _vswhere() -> Path | None:
    candidates = [
        Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
        / "Microsoft Visual Studio" / "Installer" / "vswhere.exe",
        Path(os.environ.get("ProgramFiles", r"C:\Program Files"))
        / "Microsoft Visual Studio" / "Installer" / "vswhere.exe",
    ]
    for c in candidates:
        if c.exists():
            return c
    return shutil.which("vswhere")


def _msvc_environment() -> tuple[Path | None, Path | None] | None:
    """Return (vcvars64.bat, cl.exe) for an installed MSVC toolchain."""
    cl = shutil.which("cl")
    if cl and not _vswhere():
        return None, Path(cl)
    vswhere = _vswhere()
    if not vswhere:
        return (None, Path(cl)) if cl else None
    try:
        out = subprocess.check_output(
            [str(vswhere), "-latest", "-products", "*",
             "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
             "-property", "installationPath"],
            text=True, timeout=20, stderr=subprocess.DEVNULL,
        ).strip().splitlines()
    except (OSError, subprocess.SubprocessError):
        return (None, Path(cl)) if cl else None
    if not out:
        return (None, Path(cl)) if cl else None
    vcvars = Path(out[-1]) / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"
    exe = Path(out[-1]) / "VC" / "Tools" / "MSVC"
    cl_candidates = sorted(exe.glob("*/bin/Hostx64/x64/cl.exe")) if exe.exists() else []
    if vcvars.exists():
        return vcvars, (cl_candidates[-1] if cl_candidates else Path("cl.exe"))
    return (None, Path(cl)) if cl else None


def _include_dir() -> Path:
    return paths.engine_dir() / "src"


def _build_command(exe: Path, log: list[str]) -> list[str] | None:
    root = paths.repo_root()
    sources = [str(p) for p in _source_paths()]
    if sys.platform == "win32":
        gcc = shutil.which("gcc") or shutil.which("cc")
        if gcc:
            return [
                gcc, "-O2", "-std=c99", "-Wall", "-Wextra", "-Wno-unused-parameter",
                "-I", str(_include_dir()),
                "-o", str(exe), *sources, "-lm",
            ]
        env = _msvc_environment()
        if not env:
            log.append("No C compiler found. Install gcc/MinGW or Visual Studio Build Tools (C++ workload).")
            return None
        vcvars, cl_exe = env
        compat = root / "desktop" / "native" / "msvc_compat.h"
        cl_cmd = (
            f'cl /nologo /O2 /std:c11 /W3 /D_CRT_SECURE_NO_WARNINGS '
            f'/I "{_include_dir()}" /FI "{compat}" '
            f'/Fe:"{exe}" '
            + " ".join(f'"{s}"' for s in sources)
            + ' /link /SUBSYSTEM:CONSOLE'
        )
        if vcvars is None:
            return [
                str(cl_exe or "cl"), "/nologo", "/O2", "/std:c11", "/W3",
                "/D_CRT_SECURE_NO_WARNINGS", "/I", str(_include_dir()),
                "/FI", str(compat), f"/Fe:{exe}", *sources,
                "/link", "/SUBSYSTEM:CONSOLE",
            ]
        batch = paths.build_dir() / "build_msvc.bat"
        batch.write_text(
            "@echo off\r\n"
            f'call "{vcvars}" >nul 2>nul\r\n'
            f'cd /d "{paths.build_dir()}"\r\n'
            f"{cl_cmd}\r\n"
            "exit /b %ERRORLEVEL%\r\n",
            encoding="utf-8",
        )
        return ["cmd", "/d", "/c", str(batch)]
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        log.append("No C compiler found (need cc, gcc or clang).")
        return None
    return [
        cc, "-O2", "-std=c99", "-Wall", "-Wextra", "-Wno-unused-parameter",
        "-I", str(_include_dir()),
        "-o", str(exe), *sources, "-lm",
    ]


class Bridge:
    """Builds the native bridge once and runs bridge commands."""

    def __init__(self, exe: Path | None = None):
        self.exe = exe or paths.bridge_path()
        self._build_lock = threading.Lock()
        self._build_log: list[str] = []

    # ---- build -----------------------------------------------------------
    def stale(self) -> bool:
        if not self.exe.exists():
            return True
        built = self.exe.stat().st_mtime
        return any(p.exists() and p.stat().st_mtime > built for p in _source_paths())

    def ensure_built(self, force: bool = False) -> Path:
        with self._build_lock:
            if not force and not self.stale():
                return self.exe
            paths.build_dir().mkdir(parents=True, exist_ok=True)
            log: list[str] = []
            cmd = _build_command(self.exe, log)
            self._build_log = log
            if not cmd:
                raise EngineError("\n".join(log) or "cannot build the engine bridge")
            proc = subprocess.run(
                cmd, cwd=str(paths.repo_root()), text=True,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            )
            output = proc.stdout or ""
            self._build_log = [line for line in output.splitlines() if line.strip()]
            if proc.returncode != 0 or not self.exe.exists():
                tail = "\n".join(self._build_log[-30:])
                raise EngineError(f"engine bridge build failed ({proc.returncode}):\n{tail}")
            meta = paths.build_dir() / "build.json"
            try:
                meta.write_text(json.dumps({
                    "bridge": str(self.exe),
                    "sources": [str(p.relative_to(paths.repo_root())) for p in _source_paths()],
                    "command": cmd,
                }, indent=2) + "\n", encoding="utf-8")
            except OSError:
                pass
            return self.exe

    @property
    def build_log(self) -> list[str]:
        return list(self._build_log)

    # ---- process helpers -------------------------------------------------
    def start(self, args: Sequence[str]) -> subprocess.Popen:
        self.ensure_built()
        cmd = [str(self.exe), *map(str, args)]
        kwargs = {}
        if sys.platform == "win32":
            kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        return subprocess.Popen(
            cmd, cwd=str(paths.repo_root()), stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True, encoding="utf-8",
            errors="replace", bufsize=1, **kwargs,
        )

    def collect(
        self, args: Sequence[str], on_progress: ProgressFn | None = None
    ) -> dict:
        proc = self.start(args)
        result: dict | None = None
        error = ""
        log: list[str] = []
        assert proc.stdout is not None
        for raw in proc.stdout:
            line = raw.rstrip("\r\n")
            if line.startswith("PROGRESS "):
                parts = line.split(" ", 2)
                try:
                    value = float(parts[1])
                except (IndexError, ValueError):
                    continue
                stage = parts[2] if len(parts) > 2 else ""
                if on_progress:
                    on_progress(value, stage)
            elif line.startswith("OK "):
                try:
                    result = json.loads(line[3:])
                except json.JSONDecodeError:
                    error = "bridge returned malformed JSON"
            elif line.startswith("ERR "):
                error = line[4:]
            elif line:
                log.append(line)
        try:
            proc.stdout.close()
        except OSError:
            pass
        rc = proc.wait()
        if error:
            raise EngineError(error)
        if rc != 0:
            tail = "\n".join(log[-12:])
            raise EngineError(f"bridge exited {rc}" + (f":\n{tail}" if tail else ""))
        if result is None:
            raise EngineError("bridge returned no result")
        return result

    # ---- commands --------------------------------------------------------
    def probe(self, path: str | Path) -> dict:
        return self.collect(["probe", str(path)])

    def profile_info(self, profile_path: str | Path) -> dict:
        return self.collect(["profile", str(profile_path)])

    def thumb(self, source: str | Path, out: str | Path, max_w: int, max_h: int) -> dict:
        return self.collect(["thumb", str(source), str(out), str(max_w), str(max_h)])

    def cache_args(self, source: str | Path, out: str | Path, max_w: int, max_h: int) -> list[str]:
        return [
            "cache", "--out", str(out), "--max-w", str(max_w), "--max-h", str(max_h),
            "--", str(source),
        ]

    def preview_args(
        self,
        caches: Iterable[str | Path],
        out: str | Path,
        profile: str | Path | None,
        blend: str,
        weight: float,
        seed: int,
        max_w: int,
        max_h: int,
        overrides: dict[str, float] | None = None,
    ) -> list[str]:
        args = [
            "preview", "--out", str(out), "--max-w", str(max_w), "--max-h", str(max_h),
            "--profile", "-" if profile is None else str(profile),
            "--blend", blend, "--weight", f"{weight:.6f}", "--seed", str(seed),
        ]
        args += _override_args(overrides)
        args += ["--", *[str(p) for p in caches]]
        return args

    def develop_args(
        self,
        raws: Iterable[str | Path],
        out: str | Path,
        fmt: str,
        quality: int,
        profile: str | Path | None,
        blend: str,
        weight: float,
        seed: int,
        preview_out: str | Path | None,
        preview_w: int = 1200,
        preview_h: int = 900,
        overrides: dict[str, float] | None = None,
    ) -> list[str]:
        args = [
            "develop", "--out", str(out), "--format", fmt, "--quality", str(quality),
            "--profile", "-" if profile is None else str(profile),
            "--blend", blend, "--weight", f"{weight:.6f}", "--seed", str(seed),
            "--preview", "none" if preview_out is None else str(preview_out),
            "--preview-max-w", str(preview_w), "--preview-max-h", str(preview_h),
        ]
        args += _override_args(overrides)
        args += ["--", *[str(p) for p in raws]]
        return args


def _override_args(overrides: dict[str, float] | None) -> list[str]:
    if not overrides:
        return []
    mapping = {
        "push_pull": "--push",
        "grain_intensity": "--grain",
        "grain_size": "--grain-size",
        "halation_intensity": "--halation",
        "saturation": "--saturation",
        "contrast": "--contrast",
        "bloom": "--bloom",
    }
    out: list[str] = []
    for key, flag in mapping.items():
        if key in overrides and overrides[key] is not None:
            out += [flag, f"{float(overrides[key]):.6f}"]
    return out

