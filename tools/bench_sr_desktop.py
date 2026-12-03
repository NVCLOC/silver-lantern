#!/usr/bin/env python3
"""Benchmark super-resolution through the desktop bridge.

Runs the real bridge (registration, journaled bands, film and encode) for the
requested reconstruction scales and backends, then compares each GPU output
with the CPU reference.  The tool never invents a sequence: it uses the SLN
container or CR2 list you supply.  ``--duplicate`` exists only for hosts with
no genuine multi-frame sequence; the report labels that input as duplicated
single-frame content, not as a burst.

Examples (from the repository root, with the bridge built by engine.py):

    python tools/bench_sr_desktop.py \
        --sln /path/to/sequence.sln --scales 1x,1.5x,2x,3x \
        --backends cpu,auto --report my-results.md

    # Explicit devices: vulkan:0 is the first physical device.
    python tools/bench_sr_desktop.py --cr2 IMG_0001.CR2 IMG_0002.CR2 \
        --backends cpu,auto,vulkan:0,vulkan:1

[HOST] evidence only. GPLv2. Part of Silver Lantern.
"""

from __future__ import annotations

import argparse
import math
import os
import platform
import struct
import sys
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from desktop.darkroom.engine import Bridge, EngineError  # noqa: E402


@dataclass
class Run:
    scale: str
    backend: str
    requested: str
    device_index: int = -1
    used: str = ""
    device: str = ""
    device_type: str = ""
    wall: float = 0.0
    status: str = "ok"
    error: str = ""
    peak_rss: int = 0
    device_peak: int = 0
    transfer_bytes: int = 0
    output: Path | None = None
    width: int = 0
    height: int = 0
    max_diff: int | None = None
    mean_diff: float | None = None
    psnr: float | None = None


def _tiff_rgb(path: Path) -> tuple[int, int, memoryview]:
    data = path.read_bytes()
    if data[:4] != b"II*\x00":
        raise ValueError(f"{path}: not a little-endian TIFF")
    ifd = struct.unpack("<I", data[4:8])[0]
    n = struct.unpack("<H", data[ifd:ifd + 2])[0]
    tags: dict[int, int] = {}
    for i in range(n):
        off = ifd + 2 + i * 12
        tag, typ, count = struct.unpack("<HHI", data[off:off + 8])
        value = (struct.unpack("<H", data[off + 8:off + 10])[0] if typ == 3 and count == 1
                 else struct.unpack("<I", data[off + 8:off + 12])[0])
        tags[tag] = value
    w, h, strip = tags[256], tags[257], tags[273]
    return w, h, memoryview(data)[strip:strip + w * h * 3]


def _compare(a: bytes | memoryview, b: bytes | memoryview) -> tuple[int, float]:
    if len(a) != len(b):
        raise ValueError("output sizes differ")
    try:
        import numpy as np  # optional; the report only needs the metrics
        x = np.frombuffer(a, dtype=np.uint8).astype(np.int16)
        y = np.frombuffer(b, dtype=np.uint8).astype(np.int16)
        d = np.abs(x - y)
        return int(d.max()), float(d.mean())
    except ImportError:
        total = 0
        worst = 0
        for p, q in zip(a, b):
            v = abs(int(p) - int(q))
            total += v
            if v > worst:
                worst = v
        return worst, total / len(a) if a else 0.0


def _parse_backends(values: list[str]) -> list[tuple[str, int]]:
    out: list[tuple[str, int]] = []
    for raw in values:
        for item in str(raw).split(","):
            text = item.strip().lower()
            if not text:
                continue
            if text == "cpu":
                out.append(("cpu", -1))
            elif text == "auto":
                out.append(("auto", -1))
            elif text.startswith("vulkan:"):
                out.append(("vulkan", int(text.split(":", 1)[1])))
            elif text == "vulkan":
                out.append(("vulkan", -1))
            else:
                raise SystemExit(f"unknown backend {raw!r}; use cpu, auto, vulkan, vulkan:N")
    return out


def _entry_count(bridge: Bridge, sln: Path) -> int:
    info = bridge.sln_info(sln)
    count = int(info.get("count", 0))
    if count < 2:
        raise SystemExit(f"{sln}: need at least two entries, found {count}")
    return count


def _make_archive(args, bridge: Bridge, root: Path) -> tuple[Path, int, bool]:
    if args.sln:
        sln = Path(args.sln).resolve()
        return sln, _entry_count(bridge, sln), False
    raws = [Path(p).resolve() for p in args.cr2]
    if not raws:
        raise SystemExit("provide --sln or --cr2")
    duplicated = False
    if len(raws) == 1 and args.duplicate > 1:
        raws = raws * args.duplicate
        duplicated = True
    if len(raws) < 2:
        raise SystemExit("need at least two exposures (or --duplicate N)")
    sln = root / "bench.sln"
    bridge.collect(bridge.sln_export_args(raws, sln))
    return sln, len(raws), duplicated


def _run_one(bridge: Bridge, run: Run, sln: Path, entries: int, args,
             work_root: Path) -> None:
    out = work_root / f"{run.backend.replace(':', '-')}-{run.scale}.tif"
    run.output = out
    job_root = work_root / f"jobs-{run.backend.replace(':', '-')}-{run.scale}"
    job_root.mkdir(parents=True, exist_ok=True)
    bridge.ensure_built()
    cmd = bridge.develop_args(
        list(range(entries)), out, "tiff", 90, None, "average", 1.0, 1, None,
        fusion="superres", sln=sln, sr_scale=run.scale, sr_backend=run.requested,
        sr_gpu=run.device_index,
        vram_budget_mb=args.vram_budget_mb, reference=0,
        ram_budget_mb=args.ram_budget_mb, work_root=job_root)
    # develop_args builds the exact CLI; the run fields are the single source of
    # truth for the requested backend and device index.
    t0 = time.perf_counter()
    try:
        result = bridge.collect(cmd)
    except EngineError as exc:
        run.status = "error"
        run.error = str(exc)
        run.wall = time.perf_counter() - t0
        return
    run.wall = time.perf_counter() - t0
    run.width = int(result.get("width", 0))
    run.height = int(result.get("height", 0))
    sr = result.get("sr_backend") or {}
    run.requested = str(sr.get("requested", run.requested))
    run.used = str(sr.get("used", ""))
    run.device = str(sr.get("device", ""))
    run.device_type = str(sr.get("device_type", ""))
    run.device_peak = int(sr.get("device_peak_bytes", 0) or 0)
    run.transfer_bytes = int(sr.get("transfer_bytes", 0) or 0)
    if sr.get("fallback_reason"):
        run.status = "fallback"
        run.error = str(sr["fallback_reason"])
    run.peak_rss = int((result.get("memory") or {}).get("peak_rss", 0) or 0)


def _fill_agreement(run: Run, reference: Run) -> None:
    if not run.output or not reference.output or not run.output.exists() or not reference.output.exists():
        return
    w, h, a = _tiff_rgb(reference.output)
    w2, h2, b = _tiff_rgb(run.output)
    if (w, h) != (w2, h2):
        run.status = "error"
        run.error = f"output size {w2}x{h2} differs from CPU {w}x{h}"
        return
    worst, mean = _compare(a, b)
    run.max_diff = worst
    run.mean_diff = mean
    run.psnr = 999.0 if mean == 0 else 10.0 * math.log10(255.0 * 255.0 / mean)


def _fmt_mib(n: int) -> str:
    return f"{n / (1 << 20):.1f}"


def _render(report_path: Path, args, runs: list[Run], input_desc: str,
            duplicated: bool, entries: int, probe: dict) -> None:
    lines = [
        "# Desktop super-resolution backend benchmark",
        "",
        "Status: **[SRC] [HOST] only.** No camera, ARM, emulator or photographic claim.",
        "Produced by `tools/bench_sr_desktop.py` through the real desktop bridge",
        "(RAW development, registration, journaled fusion bands, film and TIFF encode).",
        "",
        "## Host and input",
        "",
        f"- Platform: {platform.platform()}",
        f"- Python: {platform.python_version()}",
        f"- Input: {input_desc}",
        f"- Exposures: {entries}",
        "- Multi-frame sequence: "
        + ("**no** (the same genuine frame was duplicated; throughput and CPU/GPU "
           "agreement only, not a burst or a detail-gain result)" if duplicated
           else "yes (caller-supplied exposures)"),
        f"- Scales: {', '.join(args.scales)}",
        f"- Memory budget: {args.ram_budget_mb} MiB host, {args.vram_budget_mb} MiB GPU cap",
        f"- Vulkan probe: compiled={probe.get('compiled')}, available={probe.get('available')}",
    ]
    if probe.get("loader_reason"):
        lines.append(f"- Probe reason: {probe['loader_reason']}")
    for dev in probe.get("devices", []):
        status = "supported" if dev.get("supported") else f"unsupported: {dev.get('reason')}"
        lines.append(
            f"- GPU {dev.get('index')}: {dev.get('name')} ({dev.get('type')}), "
            f"{dev.get('api_version')} / driver {dev.get('driver_version')}, "
            f"heap {_fmt_mib(int(dev.get('heap_bytes', 0)))} MiB, {status}")
    lines += [
        "",
        "Wall time is the complete bridge call (RAW development, registration, all bands,",
        "film and encode) for one export. GPU timing includes the first context and",
        "pipeline creation, because it is measured through the bridge and is not",
        "discarded as a warm-up. Agreement compares the full output RGB to the",
        "CPU run at the same scale and tile plan.",
        "",
        "## Results",
        "",
        "| scale | backend | used | device | wall s | peak RSS MiB | device peak MiB | transfer MiB | max diff | mean diff | PSNR dB | note |",
        "|---|---|---|---|---:|---:|---:|---:|---:|---:|---:|---|",
    ]
    for r in runs:
        note = r.error if r.status in ("fallback", "error") else ""
        if r.used == "cpu" and r.requested != "cpu":
            note = note or "CPU fallback"
        lines.append(
            f"| {r.scale} | {r.backend} | {r.used or '-'} | {r.device or '-'} | "
            f"{r.wall:.2f} | {_fmt_mib(r.peak_rss)} | {_fmt_mib(r.device_peak)} | "
            f"{_fmt_mib(r.transfer_bytes)} | "
            f"{'-' if r.max_diff is None else r.max_diff} | "
            f"{'-' if r.mean_diff is None else f'{r.mean_diff:.6f}'} | "
            f"{'-' if r.psnr is None else f'{r.psnr:.2f}'} | {note} |")
    lines += [
        "",
        "## Limits",
        "",
        "- Host-only evidence on this machine and these drivers. Another GPU, driver,",
        "  power state or Vulkan implementation can produce different numbers.",
        "- The output is 8-bit sRGB TIFF from the desktop path; the comparison is to the",
        "  CPU backend, not to an analytic reference.",
        "- A duplicated frame is not a multi-frame capture: it measures the GPU/CPU",
        "  path, resource use and numerical agreement, not an SR detail gain.",
        "",
    ]
    report_path.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text("\n".join(lines), encoding="utf-8")
    print("\n".join(lines))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--sln", help="existing SLN container")
    parser.add_argument("--cr2", nargs="+", default=[], help="two or more CR2 exposures")
    parser.add_argument("--duplicate", type=int, default=2,
                        help="with one --cr2, duplicate it N times (no genuine sequence)")
    parser.add_argument("--scales", default="1x,1.5x,2x,3x")
    parser.add_argument("--backends", nargs="+", default=["cpu", "auto"],
                        help="cpu, auto, vulkan, vulkan:N")
    parser.add_argument("--ram-budget-mb", type=int, default=512)
    parser.add_argument("--vram-budget-mb", type=int, default=256)
    parser.add_argument("--report", default=str(ROOT / "BENCH_SR_DESKTOP.md"))
    parser.add_argument("--keep", action="store_true", help="keep outputs and job directories")
    args = parser.parse_args()
    args.scales = [s.strip() for s in args.scales.split(",") if s.strip()]
    for scale in args.scales:
        if scale not in ("1x", "1.5x", "2x", "3x"):
            raise SystemExit(f"unknown scale {scale!r}")

    bridge = Bridge()
    probe = bridge.gpu_probe()
    root = Path(tempfile.mkdtemp(prefix="sl-sr-bench-"))
    sln, entries, duplicated = _make_archive(args, bridge, root)
    runs: list[Run] = []
    for scale in args.scales:
        reference: Run | None = None
        for requested, device in _parse_backends(args.backends):
            label = "cpu" if requested == "cpu" else (
                "auto" if requested == "auto" else
                ("vulkan" if device < 0 else f"vulkan:{device}"))
            run = Run(scale=scale, backend=label, requested=requested)
            run.device_index = device
            print(f"[{scale}] {label} ...", flush=True)
            _run_one(bridge, run, sln, entries, args, root)
            if run.output and run.output.exists() and reference is not None:
                _fill_agreement(run, reference)
            if requested == "cpu":
                reference = run
            print(f"  -> {run.status} {run.wall:.2f}s used={run.used or '-'} "
                  f"max={run.max_diff}", flush=True)
            runs.append(run)

    input_desc = (f"SLN `{sln}`" if args.sln
                  else "CR2 " + ", ".join(f"`{Path(p).name}`" for p in args.cr2))
    _render(Path(args.report), args, runs, input_desc, duplicated, entries, probe)
    if not args.keep:
        import shutil
        shutil.rmtree(root, ignore_errors=True)
    else:
        print(f"work root: {root}")
    return 0 if all(r.status != "error" for r in runs) else 1


if __name__ == "__main__":
    raise SystemExit(main())
