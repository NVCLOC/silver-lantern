"""Command line entry point for the host sensor calibration tools."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

from . import __version__
from .analysis import analyze_frame
from .cr2 import Cr2MetadataError, parse_cr2_metadata
from .native import DecodeError, decode_raw, library_path
from .profile import (
    TOOL_NAME,
    build_comparison,
    build_profile,
    render_report,
    scan_dataset,
    sha256_file,
    write_outputs,
    write_per_frame,
)


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="python3 -m tools.sensor_calibration",
        description=(
            "Host-side EOS 30D sensor characterization from genuine CR2 frames. "
            "Reads only; writes JSON/CSV/Markdown calibration outputs."
        ),
    )
    parser.add_argument("--version", action="version", version=f"{TOOL_NAME} {__version__}")
    sub = parser.add_subparsers(dest="command", required=True)

    cal = sub.add_parser("calibrate", help="analyze CR2 frames and write a profile/report")
    cal.add_argument(
        "--dataset-root",
        action="append",
        required=True,
        help="explicit authorized directory to scan for *.CR2 (repeatable)",
    )
    cal.add_argument("--output", required=True, help="output directory for profile/report")
    cal.add_argument("--camera", default="Canon EOS 30D", help="model substring to accept")
    cal.add_argument(
        "--prefer",
        choices=["auto", "engine", "dcraw"],
        default="auto",
        help="sensor decoder backend (default: auto, engine first)",
    )
    cal.add_argument(
        "--no-build",
        action="store_true",
        help="do not build the engine decoder; fall back to dcraw if needed",
    )
    cal.add_argument("--max-files", type=int, default=None, help="limit scanned files")
    cal.add_argument(
        "--strict",
        action="store_true",
        help="exit non-zero if any candidate file was skipped or failed",
    )
    cal.add_argument("--quiet", action="store_true", help="suppress the stdout summary")
    return parser


def _report_skipped(skipped: list[dict[str, str]]) -> None:
    """Print each skipped candidate. Scan records carry 'root', analysis records 'file'."""
    for item in skipped:
        where = item.get("file") or item.get("root") or "?"
        print(f"skipped: {where}: {item['reason']}", file=sys.stderr)


def _analyze(args: argparse.Namespace) -> int:
    files, scan_skipped = scan_dataset(
        args.dataset_root, max_files=args.max_files
    )
    skipped: list[dict[str, str]] = list(scan_skipped)
    analyzed: list[dict] = []
    seen_hashes: set[str] = set()
    backend_names: set[str] = set()
    backend_versions: set[str] = set()
    source_records: list[dict] = []

    for path in files:
        try:
            meta = parse_cr2_metadata(path)
        except Cr2MetadataError as exc:
            skipped.append({"file": str(path), "reason": f"metadata: {exc}"})
            continue
        if args.camera and args.camera.upper() not in meta.model.upper():
            skipped.append(
                {"file": str(path), "reason": f"camera model {meta.model!r} does not match {args.camera!r}"}
            )
            continue
        try:
            digest = sha256_file(path)
        except OSError as exc:
            skipped.append({"file": str(path), "reason": f"read: {exc}"})
            continue
        if digest in seen_hashes:
            skipped.append({"file": str(path), "reason": "duplicate SHA-256 of an earlier frame"})
            continue
        seen_hashes.add(digest)
        try:
            decoded = decode_raw(
                path,
                prefer=args.prefer,
                allow_build=not args.no_build,
                slices=meta.slices,
                expected_height=meta.ljpeg_height,
                expected_width=meta.sensor_width or meta.frame_width,
            )
        except (DecodeError, OSError) as exc:
            skipped.append({"file": str(path), "reason": f"decode: {exc}"})
            continue
        if decoded.samples.ndim != 2:
            skipped.append({"file": str(path), "reason": "decoder returned a non-2-D mosaic"})
            continue
        frame = analyze_frame(
            meta,
            decoded.samples,
            backend=decoded.backend,
            backend_version=decoded.backend_version,
            source_sha256=digest,
            slices=decoded.slices,
            reconstructed_slices=decoded.reconstructed_slices,
        )
        if not frame["decoded"]["frame_matches_metadata"]:
            skipped.append({"file": str(path), "reason": "decoded frame size does not match the CR2 metadata"})
            continue
        analyzed.append(frame)
        backend_names.add(decoded.backend)
        backend_versions.add(decoded.backend_version)
        source_records.append(
            {
                "file": meta.path.name,
                "path": str(path),
                "sha256": digest,
                "size": meta.file_size,
                "model": meta.model,
                "iso": meta.iso,
                "exposure_time_s": meta.exposure_time_s,
                "f_number": meta.f_number,
                "datetime_original": meta.datetime_original,
            }
        )

    if not analyzed:
        if not args.quiet:
            print("No EOS 30D frames could be analyzed.", file=sys.stderr)
        return 2

    analyzed.sort(key=lambda f: (f["metadata"].get("iso") or 0, f["metadata"]["file"]))
    lib = library_path()
    lib_hash = sha256_file(lib) if lib.exists() else None
    dataset = {
        "roots": [str(Path(root).resolve()) for root in args.dataset_root],
        "files": source_records,
        "skipped": skipped,
        "backends": sorted(backend_names),
        "backend_versions": sorted(backend_versions),
        "frame_count": len(source_records),
        "analysis": {
            "camera_filter": args.camera,
            "prefer": args.prefer,
        },
    }
    profile = build_profile(analyzed, dataset, native_library_sha256=lib_hash)
    comparison = build_comparison(profile, analyzed)
    report = render_report(profile, comparison)
    paths = write_outputs(args.output, profile, comparison, report)
    write_per_frame(args.output, analyzed)

    if not args.quiet:
        print(f"Analyzed {len(analyzed)} frame(s); {len(skipped)} skipped.")
        for key, path in paths.items():
            print(f"  {key}: {path}")
        print(f"  per_frame: {Path(args.output) / 'per_frame.json'}")
        print(json.dumps(profile["measurements"]["white_level"], indent=2))

    if args.strict and skipped:
        _report_skipped(skipped)
        return 1
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = _build_parser()
    args = parser.parse_args(argv)
    if args.command == "calibrate":
        return _analyze(args)
    parser.error(f"unknown command {args.command}")   # exits


if __name__ == "__main__":
    raise SystemExit(main())
