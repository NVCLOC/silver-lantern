"""Dataset aggregation, calibration profiles and reproducibility reports."""

from __future__ import annotations

import csv
import hashlib
import json
import math
from collections import Counter, defaultdict
from pathlib import Path
from typing import Any, Iterable

from . import SCHEMA, __version__
from .analysis import CFA_PATTERN

TOOL_NAME = "silver-lantern-sensor-calibration"
STANDARD_ISOS = [100, 200, 400, 800, 1600]


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def scan_dataset(
    roots: Iterable[str | Path],
    *,
    max_files: int | None = None,
) -> tuple[list[Path], list[dict[str, Any]]]:
    """Find CR2 files under explicit, user-supplied dataset roots.

    Roots are never guessed from the filesystem.  Symlinked files are skipped
    and files are de-duplicated by resolved path here; the caller filters by
    camera model and de-duplicates by SHA-256 after its metadata pass.
    """
    files: list[Path] = []
    skipped: list[dict[str, Any]] = []
    seen: set[Path] = set()
    for root in roots:
        root_path = Path(root)
        if not root_path.is_dir():
            skipped.append({"root": str(root_path), "reason": "not a directory"})
            continue
        candidates = sorted(
            (p for p in root_path.rglob("*.CR2") if p.is_file() and not p.is_symlink()),
            key=lambda p: str(p).lower(),
        )
        for path in candidates:
            if max_files is not None and len(files) >= max_files:
                return files, skipped
            real = path.resolve()
            if real in seen:
                continue
            seen.add(real)
            files.append(path)
    return files, skipped


def _median(values: list[float]) -> float | None:
    vals = [v for v in values if v is not None and math.isfinite(float(v))]
    if not vals:
        return None
    vals.sort()
    n = len(vals)
    if n % 2:
        return float(vals[n // 2])
    return (float(vals[n // 2 - 1]) + float(vals[n // 2])) / 2.0


def _f(value: float | None, digits: int = 4) -> float | None:
    if value is None or not math.isfinite(float(value)):
        return None
    return round(float(value), digits)


def _range(values: list[float]) -> list[float | None]:
    vals = [float(v) for v in values if v is not None and math.isfinite(float(v))]
    return [_f(min(vals), 3), _f(max(vals), 3)] if vals else [None, None]


def _iso_summary(frames: list[dict[str, Any]]) -> list[dict[str, Any]]:
    groups: dict[int | None, list[dict[str, Any]]] = defaultdict(list)
    for frame in frames:
        groups[frame["metadata"].get("iso")].append(frame)
    out = []
    for iso in sorted((k for k in groups if k is not None)):
        group = groups[iso]
        black = [f["black_level"].get("median_dn") for f in group]
        read = [f["black_level"].get("read_noise_estimate_dn") for f in group]
        total = [f["black_level"].get("sigma_total_dn") for f in group]
        colf = [f["black_level"].get("column_fpn_sigma_dn") for f in group]
        clips = [f["white_level"].get("observed_clip_dn") for f in group if f["white_level"].get("observed_clip_dn")]
        out.append(
            {
                "iso": iso,
                "frames": len(group),
                "confidence": "low (one frame)" if len(group) == 1 else "limited",
                "black_level_dn": {
                    "median": _f(_median(black), 3),
                    "range": _range(black),
                },
                "read_noise_estimate_dn": {
                    "median": _f(_median(read), 3),
                    "range": _range(read),
                },
                "dark_sigma_total_dn": {
                    "median": _f(_median(total), 3),
                    "range": _range(total),
                },
                "column_fpn_sigma_dn": {
                    "median": _f(_median(colf), 3),
                    "range": _range(colf),
                },
                "observed_clip_codes_dn": sorted({int(v) for v in clips}),
                "has_repeated_dark_capture": False,
            }
        )
    return out


def aggregate_defects(
    frames: list[dict[str, Any]],
    *,
    min_fraction: float = 0.75,
    max_listed: int = 20000,
) -> dict[str, Any]:
    """Intersect per-frame defect candidates by sensor coordinate."""
    n = len(frames)
    required = max(2, int(math.ceil(min_fraction * n)))   # one frame alone confirms nothing
    counts: Counter[tuple[str, int, int]] = Counter()
    scores: dict[tuple[str, int, int], float] = {}
    for frame in frames:
        d = frame.get("defects", {})
        for kind, points in (("hot", d.get("hot_points", [])), ("dead", d.get("dead_points", []))):
            for x, y, score in points:
                key = (kind, int(x), int(y))
                counts[key] += 1
                scores[key] = max(scores.get(key, 0.0), float(score))
    confirmed = [
        (key, count, scores[key])
        for key, count in counts.items()
        if count >= required
    ]
    confirmed.sort(key=lambda item: (-item[1], item[0][0], item[0][1], item[0][2]))
    listed = confirmed[:max_listed]
    pixels = sum(
        int(f.get("decoded", {}).get("width", 0)) * int(f.get("decoded", {}).get("height", 0))
        for f in frames
    ) / max(n, 1)
    return {
        "status": "provisional",
        "frames": n,
        "required_occurrences": required,
        "candidate_count": len(confirmed),
        "listed_count": len(listed),
        "rate_per_megapixel": _f(len(confirmed) / (pixels / 1e6), 4) if pixels else None,
        "hot_count": sum(1 for key, _, _ in confirmed if key[0] == "hot"),
        "dead_count": sum(1 for key, _, _ in confirmed if key[0] == "dead"),
        "points": [
            {"type": key[0], "x": key[1], "y": key[2], "frames": count, "score_dn": _f(score, 2)}
            for key, count, score in listed
        ],
        "method": (
            "same-colour horizontal and vertical outlier test per frame; keep "
            f"coordinates present in at least {required} of {n} frames"
        ),
        "limits": (
            "These are candidates from ordinary photographs. Confirmation needs "
            "repeated dark frames (hot/stuck) and flat fields (dead/PRNU), with "
            "the lens capped and the same ISO/temperature."
        ),
    }


def _active_area_summary(frames: list[dict[str, Any]]) -> dict[str, Any]:
    crops = []
    for f in frames:
        crop = f["active_area"].get("metadata_crop")
        if crop:
            crops.append(tuple(sorted(crop.items())))
    consistent = len(set(crops)) <= 1 if crops else False
    first = frames[0]["active_area"].get("metadata_crop") if frames else None
    tops = [f["active_area"]["detected_masked_borders"].get("rows_top", 0) for f in frames]
    bottoms = [f["active_area"]["detected_masked_borders"].get("rows_bottom", 0) for f in frames]
    lefts = [f["active_area"]["detected_masked_borders"].get("cols_left", 0) for f in frames]
    rights = [f["active_area"]["detected_masked_borders"].get("cols_right", 0) for f in frames]
    return {
        "metadata_crop": first,
        "metadata_crop_consistent": consistent,
        "metadata_crop_source": "Canon SensorInfo (maker note 0x00e0); active-area declaration",
        "detected_masked_border_range": {
            "top_rows": _range([float(v) for v in tops]),
            "bottom_rows": _range([float(v) for v in bottoms]),
            "left_cols": _range([float(v) for v in lefts]),
            "right_cols": _range([float(v) for v in rights]),
        },
        "status": "measured masked borders + metadata crop",
        "limits": (
            "The stored frame is wider/taller than the declared active crop and "
            "contains dummy/readout margins. Only margins with dark signal are "
            "reported as masked; a flat-field capture is needed to separate the "
            "remaining inactive pixels from dark scene content."
        ),
    }


def _white_level_summary(frames: list[dict[str, Any]]) -> dict[str, Any]:
    depths = [f["metadata"].get("raw", {}).get("bits_per_sample") for f in frames]
    depth = next((int(d) for d in depths if d), None)
    clip_list = [
        int(f["white_level"]["observed_clip_dn"])
        for f in frames
        if f["white_level"].get("observed_clip_dn")
    ]
    clip_codes = sorted(set(clip_list))
    theoretical = (2 ** depth - 1) if depth else None
    stable = False
    measured = None
    if len(clip_list) >= 2:
        lo, hi = min(clip_list), max(clip_list)
        stable = (hi - lo) <= max(1, int(0.01 * theoretical if theoretical else 0))
        if stable:
            measured = int(round(_median([float(v) for v in clip_list]) or 0))
    return {
        "sensor_white_level_dn": measured if stable else theoretical,
        "status": "measured (stable clip plateau across frames)" if stable else "estimated (bit-depth full scale)",
        "bit_depth": depth,
        "theoretical_full_scale_dn": theoretical,
        "observed_clip_codes_dn": clip_codes,
        "clip_plateaus_stable": stable,
        "method": "hard top-code plateau per frame; aggregate only if all plateaus agree within 1%",
        "limits": (
            "The 30D does not store a white level in these CR2 tags. Observed clip "
            "codes differ between frames, so none is promoted to a sensor constant. "
            "Dedicated bracketed saturation captures are required."
        ),
    }


def _cfa_summary(frames: list[dict[str, Any]]) -> dict[str, Any]:
    imbalances = [
        f["cfa"].get("green_branch_imbalance")
        for f in frames
        if f["cfa"].get("green_branch_imbalance") is not None
    ]
    return {
        "pattern": CFA_PATTERN,
        "status": "estimated (model convention); green branch balance measured",
        "source": frames[0]["cfa"].get("source") if frames else None,
        "green_branch_imbalance_range": _range(imbalances),
        "measured_block_means": [
            {
                "file": f["metadata"]["file"],
                "iso": f["metadata"].get("iso"),
                "block_means_rggb_dn": f["cfa"].get("block_means_rggb_dn"),
            }
            for f in frames
        ],
        "limits": (
            "The spatial sampling geometry is the same for every Bayer phase; the "
            "R/B diagonal assignment needs a neutral grey card or colour target. "
            "Do not treat RGGB as a measured phase until that capture exists."
        ),
    }


def _required_captures(iso_summary: list[dict[str, Any]]) -> list[dict[str, Any]]:
    present = {item["iso"] for item in iso_summary}
    missing = [iso for iso in STANDARD_ISOS if iso not in present]
    out: list[dict[str, Any]] = []
    out.append(
        {
            "id": "dark-frames",
            "priority": "required",
            "capture": ">=16 lens-capped dark frames per ISO (100, 200, 400, 800, 1600), 1/4000 s and 1 s",
            "reason": "Only normal photographs are present; there is no repeated dark capture to separate temporal read noise, DSNU, dark current and banding.",
            "measures": ["read noise", "black level drift", "fixed-pattern noise", "banding", "dark current"],
        }
    )
    out.append(
        {
            "id": "flat-fields",
            "priority": "required",
            "capture": ">=8 uniform diffuser flat fields per ISO and aperture, 40-60% histogram, defocused",
            "reason": "No flat-field set is available, so photon-transfer gain, PRNU, vignetting and shot-noise coefficients cannot be measured.",
            "measures": ["gain (DN/e-)", "PRNU", "vignetting", "shot noise"],
        }
    )
    out.append(
        {
            "id": "saturation-frames",
            "priority": "required",
            "capture": "bracketed overexposed uniform target per ISO until the top code plateaus",
            "reason": "Observed clip codes differ across the current frames, so they cannot establish the sensor white level.",
            "measures": ["white level", "saturation behaviour", "ISO-dependent highlight headroom"],
        }
    )
    out.append(
        {
            "id": "neutral-cfa-target",
            "priority": "required",
            "capture": "neutral grey card (or colour target) under daylight, one frame per ISO",
            "reason": "The Bayer R/B diagonal assignment is a labelling that ordinary scenes cannot identify.",
            "measures": ["CFA phase (R/B)", "white balance sanity", "channel gains"],
        }
    )
    out.append(
        {
            "id": "defect-map",
            "priority": "required",
            "capture": ">=16 dark frames at base ISO plus >=8 long-exposure dark frames at high ISO; matching flat fields",
            "reason": "Current defect candidates come from different scenes and are consistency-filtered but not confirmed.",
            "measures": ["hot/stuck pixels", "dead pixels", "defect map"],
        }
    )
    out.append(
        {
            "id": "iso-coverage",
            "priority": "recommended",
            "capture": f"add captures at missing standard ISOs: {', '.join(str(v) for v in missing)}" if missing else "standard ISO set covered",
            "reason": "Noise and black level are ISO-dependent; the current set covers only the ISO values present.",
            "measures": ["ISO-dependent noise", "black level vs ISO"],
        }
    )
    out.append(
        {
            "id": "temperature-log",
            "priority": "recommended",
            "capture": "record ambient/sensor temperature and warm-up time for every calibration capture",
            "reason": "Dark current and hot pixels are temperature-dependent; the CR2 does not carry a usable sensor temperature.",
            "measures": ["temperature dependence", "repeatability"],
        }
    )
    out.append(
        {
            "id": "repeatability",
            "priority": "recommended",
            "capture": "repeat the full set on a second body and after a warm-up interval",
            "reason": "A single body and a small frame set cannot separate unit-to-unit variation from model behaviour.",
            "measures": ["unit variation", "thermal drift"],
        }
    )
    return out


def build_profile(
    frames: list[dict[str, Any]],
    dataset: dict[str, Any],
    *,
    native_library_sha256: str | None = None,
) -> dict[str, Any]:
    iso_summary = _iso_summary(frames)
    white = _white_level_summary(frames)
    cfa = _cfa_summary(frames)
    active = _active_area_summary(frames)
    defects = aggregate_defects(frames)
    black_sources = ", ".join(sorted({f["black_level"].get("source", "unknown") for f in frames}))
    black_measured = all(f["black_level"].get("status") == "measured" for f in frames)
    models = sorted({f["metadata"].get("model", "") for f in frames})
    sensor_widths = sorted({f["metadata"].get("sensor_width") for f in frames if f["metadata"].get("sensor_width")})
    sensor_heights = sorted({f["metadata"].get("sensor_height") for f in frames if f["metadata"].get("sensor_height")})
    return {
        "schema": SCHEMA,
        "tool": {"name": TOOL_NAME, "version": __version__},
        "camera": {
            "model": models[0] if len(models) == 1 else models,
            "sensor_width": sensor_widths[0] if len(sensor_widths) == 1 else sensor_widths,
            "sensor_height": sensor_heights[0] if len(sensor_heights) == 1 else sensor_heights,
            "bit_depth": white.get("bit_depth"),
        },
        "dataset": dataset,
        "measurements": {
            "black_level": {
                "per_iso": iso_summary,
                "status": ((("measured from " if black_measured else "estimated from ") + black_sources)
                           if frames else "unavailable"),
                "limits": (
                    "Masked rows are present in normal frames but are not a dedicated "
                    "dark calibration. ISO groups with one frame have low confidence."
                ),
            },
            "white_level": white,
            "cfa": cfa,
            "active_area": active,
            "fixed_pattern_noise": {
                "per_frame": [
                    {
                        "file": f["metadata"]["file"],
                        "iso": f["metadata"].get("iso"),
                        **{k: v for k, v in f["fixed_pattern_noise"].items() if k not in ("method", "limits")},
                    }
                    for f in frames
                ],
                "status": "provisional",
                "limits": (
                    "Scene content contaminates row/column profiles. Calibrated FPN "
                    "and banding require repeated dark frames and flat fields."
                ),
            },
            "defects": defects,
        },
        "required_captures": _required_captures(iso_summary),
        "provenance": {
            "native_library_sha256": native_library_sha256,
            "input_hashes": [
                {"file": f["metadata"]["file"], "sha256": f["source_sha256"]} for f in frames
            ],
            "evidence_tag": "[HOST]",
            "note": (
                "Host-side analysis only. It is not [EXEC], [FEAT] or [PHOTO] "
                "evidence for camera behaviour. No source image is embedded."
            ),
        },
    }


def comparison_rows(frames: list[dict[str, Any]]) -> list[dict[str, Any]]:
    rows = []
    for f in frames:
        md = f["metadata"]
        rows.append(
            {
                "file": md.get("file"),
                "sha256": f["source_sha256"],
                "iso": md.get("iso"),
                "exposure_time_s": md.get("exposure_time_s"),
                "f_number": md.get("f_number"),
                "orientation": md.get("orientation"),
                "frame_width": f["decoded"]["width"],
                "frame_height": f["decoded"]["height"],
                "active_crop": f["active_area"].get("metadata_crop"),
                "masked_top_rows": f["active_area"]["detected_masked_borders"].get("rows_top"),
                "black_median_dn": f["black_level"].get("median_dn"),
                "read_noise_dn": f["black_level"].get("read_noise_estimate_dn"),
                "dark_sigma_dn": f["black_level"].get("sigma_total_dn"),
                "column_fpn_dn": f["black_level"].get("column_fpn_sigma_dn"),
                "observed_clip_dn": f["white_level"].get("observed_clip_dn"),
                "clipped_fraction": f["white_level"].get("clipped_fraction"),
                "green_branch_imbalance": f["cfa"].get("green_branch_imbalance"),
                "raw_hot_candidates": f["defects"].get("hot_count"),
                "raw_dead_candidates": f["defects"].get("dead_count"),
            }
        )
    return rows


def build_comparison(profile: dict[str, Any], frames: list[dict[str, Any]]) -> dict[str, Any]:
    rows = comparison_rows(frames)
    by_iso: dict[str, dict[str, Any]] = {}
    for item in profile["measurements"]["black_level"]["per_iso"]:
        by_iso[str(item["iso"])] = item
    return {
        "schema": SCHEMA,
        "tool": profile["tool"],
        "camera": profile["camera"],
        "dataset": profile["dataset"],
        "rows": rows,
        "by_iso": by_iso,
        "white_level": profile["measurements"]["white_level"],
        "cfa": profile["measurements"]["cfa"],
        "active_area": profile["measurements"]["active_area"],
        "defects": profile["measurements"]["defects"],
        "provenance": profile["provenance"],
    }


def _fmt(value: Any, digits: int = 2) -> str:
    if value is None:
        return "-"
    if isinstance(value, float):
        return f"{value:.{digits}f}"
    return str(value)


def render_report(profile: dict[str, Any], comparison: dict[str, Any]) -> str:
    rows = comparison["rows"]
    lines: list[str] = []
    camera = profile["camera"]
    dataset = profile["dataset"]
    lines.append("# EOS 30D sensor calibration comparison")
    lines.append("")
    lines.append(
        "Host-side `[HOST]` analysis of genuine CR2 frames. This report does not "
        "claim camera compatibility or `[PHOTO]` evidence, and it embeds no image data."
    )
    lines.append("")
    lines.append("## Dataset")
    lines.append("")
    lines.append(f"- Camera: `{camera.get('model')}`")
    lines.append(f"- Stored sensor frame: {camera.get('sensor_width')} x {camera.get('sensor_height')}")
    lines.append(f"- Bit depth: {camera.get('bit_depth')}")
    lines.append(f"- Frames: {len(rows)}")
    lines.append(f"- Roots: {', '.join('`' + str(r) + '`' for r in dataset.get('roots', []))}")
    lines.append("")
    lines.append("| File | ISO | Exposure s | Orientation | Black DN | Read noise DN | Column FPN DN | Clip DN | Clip frac | Green imbalance |")
    lines.append("|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
    for r in rows:
        lines.append(
            "| {file} | {iso} | {exp} | {ori} | {black} | {read} | {colf} | {clip} | {clipf} | {imb} |".format(
                file=r.get("file"),
                iso=_fmt(r.get("iso")),
                exp=_fmt(r.get("exposure_time_s"), 4),
                ori=_fmt(r.get("orientation")),
                black=_fmt(r.get("black_median_dn"), 2),
                read=_fmt(r.get("read_noise_dn"), 2),
                colf=_fmt(r.get("column_fpn_dn"), 2),
                clip=_fmt(r.get("observed_clip_dn")),
                clipf=_fmt(r.get("clipped_fraction"), 5),
                imb=_fmt(r.get("green_branch_imbalance"), 5),
            )
        )
    lines.append("")
    lines.append("## ISO summary")
    lines.append("")
    lines.append("| ISO | Frames | Black median DN | Read noise DN | Dark sigma DN | Column FPN DN | Observed clip codes | Confidence |")
    lines.append("|---:|---:|---:|---:|---:|---:|---|---|")
    for item in profile["measurements"]["black_level"]["per_iso"]:
        lines.append(
            "| {iso} | {n} | {b} | {r} | {s} | {c} | {clips} | {conf} |".format(
                iso=item["iso"],
                n=item["frames"],
                b=_fmt(item["black_level_dn"]["median"], 2),
                r=_fmt(item["read_noise_estimate_dn"]["median"], 2),
                s=_fmt(item["dark_sigma_total_dn"]["median"], 2),
                c=_fmt(item["column_fpn_sigma_dn"]["median"], 2),
                clips=", ".join(str(v) for v in item.get("observed_clip_codes_dn", [])) or "-",
                conf=item["confidence"],
            )
        )
    lines.append("")
    lines.append("## Measured vs estimated")
    lines.append("")
    lines.append("| Property | Result | Status |")
    lines.append("|---|---|---|")
    active = profile["measurements"]["active_area"]
    crop = active.get("metadata_crop") or {}
    lines.append(
        f"| Active-area crop | left {crop.get('left')}, top {crop.get('top')}, "
        f"{crop.get('width')} x {crop.get('height')} | metadata (SensorInfo), "
        f"consistent={active.get('metadata_crop_consistent')} |"
    )
    lines.append(
        f"| Masked border rows | {active.get('detected_masked_border_range', {}).get('top_rows')} | measured |"
    )
    lines.append(
        f"| Black level | {profile['measurements']['black_level']['per_iso'][0]['black_level_dn']['median'] if profile['measurements']['black_level']['per_iso'] else '-'} DN (ISO {profile['measurements']['black_level']['per_iso'][0]['iso'] if profile['measurements']['black_level']['per_iso'] else '-'}) | measured from masked rows |"
    )
    white = profile["measurements"]["white_level"]
    lines.append(
        f"| Sensor white level | {white.get('sensor_white_level_dn')} DN | {white.get('status')} |"
    )
    lines.append(
        f"| Observed clip codes | {', '.join(str(v) for v in white.get('observed_clip_codes_dn', [])) or '-'} DN | measured per frame, not a sensor constant |"
    )
    cfa = profile["measurements"]["cfa"]
    lines.append(
        f"| CFA pattern | {cfa.get('pattern')} | {cfa.get('status')} |"
    )
    lines.append(
        f"| Green branch imbalance | {cfa.get('green_branch_imbalance_range')} | measured |"
    )
    defects = profile["measurements"]["defects"]
    lines.append(
        f"| Defect candidates | {defects.get('candidate_count')} ({defects.get('hot_count')} hot, {defects.get('dead_count')} dead) | {defects.get('status')} |"
    )
    lines.append("")
    lines.append("## Fixed pattern noise and banding")
    lines.append("")
    lines.append("| File | ISO | Masked column FPN DN | Scene column profile DN | Scene row profile DN | Scene col period px | Scene row period px |")
    lines.append("|---|---:|---:|---:|---:|---:|---:|")
    for item in profile["measurements"]["fixed_pattern_noise"]["per_frame"]:
        lines.append(
            "| {file} | {iso} | {mc} | {c} | {r} | {cp} | {rp} |".format(
                file=item.get("file"),
                iso=_fmt(item.get("iso")),
                mc=_fmt(item.get("masked_column_fpn_sigma_dn"), 2),
                c=_fmt(item.get("scene_column_profile_sigma_dn"), 2),
                r=_fmt(item.get("scene_row_profile_sigma_dn"), 2),
                cp=_fmt(item.get("scene_column_dominant_period_px")),
                rp=_fmt(item.get("scene_row_dominant_period_px")),
            )
        )
    lines.append("")
    lines.append(
        "These are provisional scene-based metrics. Dark frames and flat fields are "
        "required before they can be treated as calibrated FPN or banding."
    )
    lines.append("")
    lines.append("## Required calibration captures")
    lines.append("")
    lines.append("| ID | Priority | Capture | Reason |")
    lines.append("|---|---|---|---|")
    for item in profile.get("required_captures", []):
        lines.append(
            "| {id} | {priority} | {capture} | {reason} |".format(
                id=item.get("id"),
                priority=item.get("priority"),
                capture=item.get("capture"),
                reason=item.get("reason"),
            )
        )
    lines.append("")
    lines.append("## Reproducibility")
    lines.append("")
    lines.append("```sh")
    lines.append(
        "python3 -m tools.sensor_calibration calibrate "
        + " ".join(f"--dataset-root {root}" for root in dataset.get("roots", []))
        + " --output <dir>"
    )
    lines.append("```")
    lines.append("")
    lines.append("- Input SHA-256 values are recorded in `comparison.json` and `profile.json`.")
    lines.append(f"- Native decoder library SHA-256: `{profile['provenance'].get('native_library_sha256')}`")
    lines.append("- The output is deterministic for the same inputs, tool version and arguments.")
    lines.append("")
    lines.append("## Evidence limits")
    lines.append("")
    lines.append("- `[HOST]` only. Not `[EXEC]`, `[FEAT]` or `[PHOTO]` evidence.")
    lines.append("- No dark-frame or flat-field calibration set is present in this dataset.")
    lines.append("- The CFA R/B assignment and the sensor white level remain estimates.")
    lines.append("- Defect candidates are consistency-filtered but not confirmed.")
    lines.append("")
    return "\n".join(lines)


def write_outputs(
    output_dir: str | Path,
    profile: dict[str, Any],
    comparison: dict[str, Any],
    report: str,
) -> dict[str, Path]:
    out = Path(output_dir)
    out.mkdir(parents=True, exist_ok=True)
    paths = {
        "profile": out / "profile.json",
        "comparison": out / "comparison.json",
        "report": out / "report.md",
        "defects": out / "defects.csv",
    }
    paths["profile"].write_text(
        json.dumps(profile, indent=2, sort_keys=True, ensure_ascii=False) + "\n", encoding="utf-8"
    )
    paths["comparison"].write_text(
        json.dumps(comparison, indent=2, sort_keys=True, ensure_ascii=False) + "\n", encoding="utf-8"
    )
    paths["report"].write_text(report, encoding="utf-8")
    with paths["defects"].open("w", newline="", encoding="utf-8") as fh:
        writer = csv.writer(fh)
        writer.writerow(["type", "x", "y", "frames", "score_dn"])
        for point in profile["measurements"]["defects"].get("points", []):
            writer.writerow(
                [point["type"], point["x"], point["y"], point["frames"], point["score_dn"]]
            )
    return paths


def write_per_frame(output_dir: str | Path, frames: list[dict[str, Any]]) -> Path:
    out = Path(output_dir)
    out.mkdir(parents=True, exist_ok=True)
    path = out / "per_frame.json"
    path.write_text(
        json.dumps(frames, indent=2, sort_keys=True, ensure_ascii=False) + "\n", encoding="utf-8"
    )
    return path
