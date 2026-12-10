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
    "src/tile.c",
    "src/lut3d.c",
    # Experimental host modules (outside the frozen camera alpha).
    "experimental/sln/sln_format.c",
    "experimental/sln/sha256.c",
    "experimental/registration/sl_register.c",
    "experimental/multiframe/sl_multiframe.c",
    "experimental/superresolution/sr.c",
    "experimental/scratch/sl_scratch.c",
    "experimental/scratch/sl_journal.c",
    "experimental/scratch/sl_store_file.c",
    "experimental/sequence/sl_seq_policy.c",
    "experimental/film/sl_fx.c",
    "experimental/film/sl_fx16.c",
    "experimental/film/sl_cube.c",
    "experimental/film/sl_lutf.c",
    "experimental/hdr/sl_hdr.c",
    # Optional desktop Vulkan super-resolution compute backend. Loaded at
    # runtime (no Vulkan import library); absent drivers fall back to the CPU.
    "experimental/superresolution/gpu/vulkan/sr_vk.c",
    "experimental/superresolution/gpu/vulkan/vk_loader.c",
]

ENGINE_INCLUDES = [
    "src",
    "experimental/sln",
    "experimental/registration",
    "experimental/multiframe",
    "experimental/superresolution",
    "experimental/superresolution/gpu/vulkan",
    "experimental/superresolution/gpu/vulkan/third_party/vulkan/include",
    "experimental/scratch",
    "experimental/sequence",
    "experimental/film",
    "experimental/hdr",
]

NATIVE_SOURCES = [
    "desktop/native/bridge.c",
    "desktop/native/bridge_common.c",
    "desktop/native/bridge_preview.c",
    "desktop/native/bridge_develop.c",
    "desktop/native/bridge_util.c",
    "desktop/native/preview_reg.c",
    "desktop/native/sequence.c",
    "desktop/native/seq_common.c",
    "desktop/native/hdr_seq.c",
    "desktop/native/cr2_exif.c",
    "desktop/native/sr_gpu.c",
    "desktop/native/tiff_writer.c",
    "desktop/native/hidpi_dev.c",
    "desktop/native/hidpi_writer.c",
    "desktop/native/cr2_frame.c",
]


def _source_paths() -> list[Path]:
    root = paths.repo_root()
    return [root / s for s in NATIVE_SOURCES] + [paths.engine_dir() / s for s in ENGINE_SOURCES]


def _header_paths() -> list[Path]:
    return sorted(p for d in _include_dirs() for p in d.glob("*.h"))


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


def _include_dirs() -> list[Path]:
    return [paths.engine_dir() / d for d in ENGINE_INCLUDES] + [paths.desktop_dir() / "native"]


def _gcc_includes() -> list[str]:
    return [arg for d in _include_dirs() for arg in ("-I", str(d))]


def _build_command(exe: Path, log: list[str]) -> list[str] | None:
    root = paths.repo_root()
    sources = [str(p) for p in _source_paths()]
    if sys.platform == "win32":
        gcc = shutil.which("gcc") or shutil.which("cc")
        if gcc:
            return [
                gcc, "-O2", "-std=c99", "-Wall", "-Wextra", "-Wno-unused-parameter",
                "-DSL_SR_ENABLE_VULKAN",
                *_gcc_includes(),
                "-o", str(exe), *sources, "-lm",
            ]
        env = _msvc_environment()
        if not env:
            log.append("No C compiler found. Install gcc/MinGW or Visual Studio Build Tools (C++ workload).")
            return None
        vcvars, cl_exe = env
        compat = root / "desktop" / "native" / "msvc_compat.h"
        cl_cmd = (
            f'cl /nologo /O2 /std:c11 /W3 /D_CRT_SECURE_NO_WARNINGS /DSL_SR_ENABLE_VULKAN '
            + " ".join(f'/I "{d}"' for d in _include_dirs())
            + f' /FI "{compat}" '
            f'/Fe:"{exe}" '
            + " ".join(f'"{s}"' for s in sources)
            + ' /link /SUBSYSTEM:CONSOLE /Brepro'
        )
        if vcvars is None:
            return [
                str(cl_exe or "cl"), "/nologo", "/O2", "/std:c11", "/W3",
                "/D_CRT_SECURE_NO_WARNINGS", "/DSL_SR_ENABLE_VULKAN",
                *[a for d in _include_dirs() for a in ("/I", str(d))],
                "/FI", str(compat), f"/Fe:{exe}", *sources,
                "/link", "/SUBSYSTEM:CONSOLE", "/Brepro",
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
    libs = ["-lm"] + (["-ldl"] if sys.platform.startswith("linux") else [])
    return [
        cc, "-O2", "-std=c99", "-Wall", "-Wextra", "-Wno-unused-parameter",
        "-DSL_SR_ENABLE_VULKAN",
        *_gcc_includes(),
        "-o", str(exe), *sources, *libs,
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
        return any(p.exists() and p.stat().st_mtime > built
                   for p in _source_paths() + _header_paths())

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
                encoding="utf-8", errors="replace",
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

    def thumb_args(self, source: str | Path, out: str | Path, max_w: int, max_h: int) -> list[str]:
        return ["thumb", str(source), str(out), str(max_w), str(max_h)]

    def policy(self, n: int) -> dict:
        return self.collect(["policy", str(int(n))])

    def gpu_probe(self) -> dict:
        """Vulkan capability probe: compiled backend, devices, support reasons."""
        return self.collect(["gpu-probe"])

    def sln_info(self, path: str | Path) -> dict:
        return self.collect(["sln-info", str(path)])

    def sln_export_args(self, raws: Iterable[str | Path], out: str | Path) -> list[str]:
        return ["sln-export", "--out", str(out), "--", *[str(p) for p in raws]]

    def sln_recover_args(self, source: str | Path, out: str | Path) -> list[str]:
        return ["sln-recover", str(source), str(out)]

    def cache_args(
        self, source: str | Path, out: str | Path, max_w: int, max_h: int,
        entry: int | None = None, calibration: Sequence[str] = (),
    ) -> list[str]:
        args = ["cache", "--out", str(out), "--max-w", str(max_w), "--max-h", str(max_h),
                *calibration]
        if entry is not None:
            return args + ["--sln", str(source), "--entry", str(int(entry)), "--"]
        return args + ["--", str(source)]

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
        *,
        fusion: str = "blend",
        before_out: str | Path | None = None,
        mask_out: str | Path | None = None,
        reg_cache: str | Path | None = None,
        reference: int = 0,
        reg_max_dim: int = 640,
        lut: str | Path | None = None,
        film_engine: str = "advanced",
        look: str = "neutral",
        hdr_tonemap: str = "reinhard",
        hdr_exposure: float = 0.0,
        hdr_white: float = 4.0,
        hdr_deghost: bool = True,
        exposures: str = "",
    ) -> list[str]:
        """Registered recipe preview over the cached proxies.

        ``fusion`` selects the same path as export: ``blend`` composites the
        proxies without alignment; ``denoise``/``superres``/``hdr`` register
        them first, and ``hdr`` reconstructs exposure-normalized radiance.
        ``before_out`` receives the same composite before the film render, and
        ``mask_out`` the local-motion mask. ``reg_cache`` is the transform cache.
        """
        args = [
            "preview", "--out", str(out), "--max-w", str(max_w), "--max-h", str(max_h),
            "--profile", "-" if profile is None else str(profile),
            "--blend", blend, "--weight", f"{weight:.6f}", "--seed", str(seed),
            "--fusion", fusion, "--reference", str(int(reference)),
            "--reg-max-dim", str(int(reg_max_dim)),
            "--film-engine", film_engine, "--look", look,
        ]
        if fusion == "hdr":
            args += [
                "--hdr-tonemap", hdr_tonemap,
                "--hdr-exposure", f"{float(hdr_exposure):.6f}",
                "--hdr-white", f"{float(hdr_white):.6f}",
                "--hdr-deghost", "1" if hdr_deghost else "0",
            ]
            if exposures:
                args += ["--exposures", str(exposures)]
        if before_out is not None:
            args += ["--before", str(before_out)]
        if mask_out is not None:
            args += ["--mask", str(mask_out)]
        if reg_cache is not None:
            args += ["--reg-cache", str(reg_cache)]
        if lut:
            args += ["--lut", str(lut)]
        args += _override_args(overrides)
        args += ["--", *[str(p) for p in caches]]
        return args

    def develop16_args(
        self,
        raws: Iterable[str | Path],
        out: str | Path,
        fmt: str,
        blend: str,
        weight: float,
        *,
        profile: str | Path | None = None,
        push_pull: float = 0.0,
        exposure_seconds: float | None = None,
        fnumber: float | None = None,
        iso: int | None = None,
        captured_at: str = "",
        source_name: str = "",
        lut: str | Path | None = None,
        calibration: Sequence[str] = (),
        fusion: str = "blend",
        sln: str | Path | None = None,
        reference: int = 0,
        ram_budget_mb: int = 512,
        work_root: str | Path | None = None,
        preview_out: str | Path | None = None,
        preview_w: int = 0,
        preview_h: int = 0,
        seed: int = 1,
        overrides: dict[str, float] | None = None,
        film_engine: str = "advanced",
        look: str = "neutral",
        hdr_tonemap: str = "reinhard",
        hdr_exposure: float = 0.0,
        hdr_white: float = 4.0,
        hdr_deghost: bool = True,
        exposures: str = "",
    ) -> list[str]:
        """High-precision 16-bit TIFF / linear DNG export of 1-64 exposures.

        The bridge reconstructs 16-bit linear samples directly from the RAW
        rows; no 8-bit engine output is involved. ``fusion="hdr"`` runs the
        exposure-normalized reconstruction and ends in 16-bit C2 sRGB for TIFF
        (optional LUT + advanced film) or scene-linear C1 for DNG (which
        strictly refuses LUT and film).
        """
        args = [
            "develop16", "--out", str(out), "--format", fmt,
            "--blend", blend, "--weight", f"{weight:.6f}",
            "--push", f"{float(push_pull):.6f}",
            "--seed", str(int(seed)),
            "--film-engine", film_engine, "--look", look,
        ]
        if profile is not None:
            args += ["--profile", str(profile)]
        if exposure_seconds:
            args += ["--exposure-time", f"{float(exposure_seconds):.9f}"]
        if fnumber:
            args += ["--fnumber", f"{float(fnumber):.6f}"]
        if iso:
            args += ["--iso", str(int(iso))]
        if captured_at:
            args += ["--captured-at", str(captured_at)]
        if source_name:
            args += ["--source-name", str(source_name)]
        if fusion != "blend":
            args += ["--fusion", fusion]
        if fusion == "hdr":
            args += [
                "--hdr-tonemap", hdr_tonemap,
                "--hdr-exposure", f"{float(hdr_exposure):.6f}",
                "--hdr-white", f"{float(hdr_white):.6f}",
                "--hdr-deghost", "1" if hdr_deghost else "0",
                "--reference", str(int(reference)),
                "--ram-budget-mb", str(int(ram_budget_mb)),
            ]
            if exposures:
                args += ["--exposures", str(exposures)]
            if work_root is not None:
                args += ["--work-root", str(work_root)]
            if preview_out is not None:
                args += ["--preview", str(preview_out),
                         "--preview-max-w", str(int(preview_w)),
                         "--preview-max-h", str(int(preview_h))]
        if sln is not None:
            args += ["--sln", str(sln)]
        if lut:
            args += ["--lut", str(lut)]
        args += list(calibration)
        args += _override_args(overrides)
        args += ["--", *[str(p) for p in raws]]
        return args

    def develop_args(
        self,
        raws: Iterable[str | Path | int],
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
        *,
        fusion: str = "blend",
        sln: str | Path | None = None,
        sr_scale: str = "native",
        sr_backend: str = "auto",
        sr_gpu: int = -1,
        vram_budget_mb: int = 256,
        reference: int = 0,
        ram_budget_mb: int = 512,
        work_root: str | Path | None = None,
        lut: str | Path | None = None,
        calibration: Sequence[str] = (),
        film_engine: str = "advanced",
        look: str = "neutral",
        hdr_tonemap: str = "reinhard",
        hdr_exposure: float = 0.0,
        hdr_white: float = 4.0,
        hdr_deghost: bool = True,
        exposures: str = "",
    ) -> list[str]:
        """``raws`` are CR2 paths, or entry numbers of the ``sln`` container.

        ``sr_backend`` is ``auto`` (Vulkan when usable, CPU fallback),
        ``cpu`` (portable reference) or ``vulkan`` (request the GPU; the run
        still completes on the CPU and reports why if it is refused).
        ``vram_budget_mb`` caps backend device allocations.
        """
        args = [
            "develop", "--out", str(out), "--format", fmt, "--quality", str(quality),
            "--profile", "-" if profile is None else str(profile),
            "--blend", blend, "--weight", f"{weight:.6f}", "--seed", str(seed),
            "--preview", "none" if preview_out is None else str(preview_out),
            "--preview-max-w", str(preview_w), "--preview-max-h", str(preview_h),
            "--film-engine", film_engine, "--look", look,
        ]
        if fusion != "blend":
            args += ["--fusion", fusion, "--sr-scale", sr_scale, "--reference", str(int(reference)),
                     "--ram-budget-mb", str(int(ram_budget_mb))]
            if fusion == "superres":
                args += ["--sr-backend", str(sr_backend), "--sr-gpu", str(int(sr_gpu)),
                         "--vram-budget-mb", str(int(vram_budget_mb))]
        if fusion == "hdr":
            args += [
                "--hdr-tonemap", hdr_tonemap,
                "--hdr-exposure", f"{float(hdr_exposure):.6f}",
                "--hdr-white", f"{float(hdr_white):.6f}",
                "--hdr-deghost", "1" if hdr_deghost else "0",
            ]
            if exposures:
                args += ["--exposures", str(exposures)]
        if fusion == "superres" and sr_scale == "3x":
            args += ["--allow-3x", "1"]
        if work_root is not None:
            args += ["--work-root", str(work_root)]
        if sln is not None:
            args += ["--sln", str(sln)]
        if lut:
            args += ["--lut", str(lut)]
        args += list(calibration)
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
        "toe": "--toe",
        "shoulder": "--shoulder",
        "pivot": "--pivot",
        "hue_shift": "--hue",
        "grain_shadow_boost": "--grain-shadow-boost",
        "grain_highlight_falloff": "--grain-highlight-falloff",
        "halation_threshold": "--halation-threshold",
        "halation_red_shift": "--halation-red-shift",
        "bloom_radius": "--bloom-radius",
        "bloom_threshold": "--bloom-threshold",
        "bloom_veil": "--bloom-veil",
        "bloom_veil_radius": "--bloom-veil-radius",
        "bloom_veil_threshold": "--bloom-veil-threshold",
        "shadow_strength": "--shadow-strength",
        "highlight_strength": "--highlight-strength",
    }
    out: list[str] = []
    for key, flag in mapping.items():
        if key in overrides and overrides[key] is not None:
            out += [flag, f"{float(overrides[key]):.6f}"]
    for prefix, flag in (("shadow_tint", "--shadow-tint"),
                         ("highlight_tint", "--highlight-tint")):
        rgb = [overrides.get(f"{prefix}_{channel}") for channel in "rgb"]
        if all(v is not None for v in rgb):
            out += [flag, ",".join(f"{float(v):.6f}" for v in rgb)]
    return out

