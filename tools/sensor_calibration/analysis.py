"""Measured sensor metrics for EOS 30D CR2 frames.

Every result carries an explicit ``status``:

``measured``
    The value comes directly from the supplied genuine sensor samples with a
    stated region and method.
``estimated``
    The value is inferred from metadata, model convention, bit depth, or a
    small sample.  It must not be presented as a calibrated constant.
``unavailable``
    The supplied captures cannot support the measurement.

Nothing in this module changes a source frame.  Arrays are read-only by
convention; helpers that need scratch space copy first.
"""

from __future__ import annotations

import math
from typing import Any

import numpy as np

CFA_PATTERN = "RGGB"
CFA_SOURCE = "Canon EOS 30D model convention; not measured with a colour target"


def _f(value: float | None, digits: int = 4) -> float | None:
    if value is None or not math.isfinite(float(value)):
        return None
    return round(float(value), digits)


def robust_sigma(values: np.ndarray) -> float:
    values = np.asarray(values, dtype=np.float64)
    if values.size == 0:
        return float("nan")
    med = float(np.median(values))
    mad = float(np.median(np.abs(values - med)))
    if mad > 0:
        return 1.4826 * mad
    return float(np.std(values))


def _c4(n: int) -> float:
    """Unbiased standard-deviation correction factor for sample size n."""
    if n < 2:
        return float("nan")
    return math.sqrt(2.0 / (n - 1.0)) * math.exp(
        math.lgamma(n / 2.0) - math.lgamma((n - 1.0) / 2.0)
    )


def _edge_runs(profile: np.ndarray, max_len: int, dark_reference: float, span: float) -> tuple[int, int]:
    """Return leading/trailing run lengths close to the global dark level.

    The reference is the frame's low percentile, not the profile minimum: a
    scene with a slightly darker left edge must not be mistaken for a masked
    column.  A true masked border sits at the same level as the darkest pixels
    in the frame.
    """
    if profile.size == 0:
        return 0, 0
    threshold = dark_reference + max(12.0, 0.002 * span)
    top = 0
    while top < min(max_len, profile.size) and profile[top] <= threshold:
        top += 1
    bottom = 0
    while bottom < min(max_len, profile.size - top) and profile[profile.size - 1 - bottom] <= threshold:
        bottom += 1
    if top < 2:
        top = 0
    if bottom < 2:
        bottom = 0
    return top, bottom


def detect_masked_borders(raw: np.ndarray, max_margin: int = 64) -> dict[str, Any]:
    """Find contiguous dark rows/columns at the stored-frame edges.

    The 30D stores a few optically masked rows at the top of the frame.  The
    detector is deliberately conservative: a run shorter than two pixels is
    reported as absent, and a detected run is still labelled by its row/column
    indices so the caller can inspect it.
    """
    row_means = raw.mean(axis=1)
    col_means = raw.mean(axis=0)
    dark_reference = float(np.percentile(raw, 0.1))
    span = float(np.percentile(raw, 99.9) - dark_reference)
    frame_median = float(np.median(raw))
    # A masked border is only identifiable when it is separated from the bulk
    # of the scene.  In a uniformly dark frame the detector must say "unknown"
    # rather than invent a border.
    identifiable = (frame_median - dark_reference) >= 16.0
    top, bottom = _edge_runs(row_means, max_margin, dark_reference, span) if identifiable else (0, 0)
    left, right = _edge_runs(col_means, max_margin, dark_reference, span) if identifiable else (0, 0)
    h, w = raw.shape
    return {
        "rows_top": top,
        "rows_bottom": bottom,
        "cols_left": left,
        "cols_right": right,
        "row_indices": list(range(0, top)) + list(range(h - bottom, h)),
        "col_indices": list(range(0, left)) + list(range(w - right, w)),
        "method": "contiguous edge run of row/column means below min+max(6 DN, 0.2% span)",
    }


def _channel_masks(rows: np.ndarray, width: int) -> dict[str, np.ndarray]:
    rr = rows[:, None]
    cc = np.arange(width)[None, :]
    return {
        "R": (rr % 2 == 0) & (cc % 2 == 0),
        "G1": (rr % 2 == 0) & (cc % 2 == 1),
        "G2": (rr % 2 == 1) & (cc % 2 == 0),
        "B": (rr % 2 == 1) & (cc % 2 == 1),
    }


def measure_black_level(raw: np.ndarray, borders: dict[str, Any]) -> dict[str, Any]:
    """Measure black level and read noise from masked border rows."""
    row_indices = np.asarray(borders.get("row_indices", []), dtype=int)
    col_indices = np.asarray(borders.get("col_indices", []), dtype=int)
    h, w = raw.shape
    if row_indices.size:
        # Drop transition rows whose upper tail already contains scene signal.
        keep = []
        for y in row_indices:
            row = raw[y]
            if np.percentile(row, 99.0) <= float(np.percentile(raw[y], 50.0)) + 64.0:
                keep.append(y)
        row_indices = np.asarray(keep, dtype=int)

    if row_indices.size >= 2:
        dark = raw[row_indices, :].astype(np.float64)
        region_desc = f"masked border rows ({row_indices.size} rows)"
        source = "masked rows"
    elif col_indices.size >= 2:
        dark = raw[:, col_indices].T.astype(np.float64)
        region_desc = f"masked border columns ({col_indices.size} columns)"
        source = "masked columns"
    else:
        # Fall back to the lowest percentile; this is an estimate, not a
        # masked-region measurement.
        dark = np.percentile(raw, 0.1, axis=None, keepdims=True).reshape(1, 1)
        region_desc = "lowest 0.1% of frame samples"
        source = "estimate from dark tail"

    masks = _channel_masks(
        row_indices if row_indices.size >= 2 else np.arange(min(2, h)), w
    ) if source == "masked rows" else None

    per_channel: dict[str, Any] = {}
    if masks is not None:
        for name, mask in masks.items():
            vals = dark[mask].astype(np.float64)
            if vals.size:
                per_channel[name] = {
                    "median_dn": _f(np.median(vals), 3),
                    "mean_dn": _f(np.mean(vals), 3),
                    "sigma_dn": _f(robust_sigma(vals), 3),
                    "samples": int(vals.size),
                }

    flat = dark.reshape(-1)
    median = float(np.median(flat))
    # A masked border can contain a few defective/transition pixels.  Trim at
    # +/-64 DN around the median so one hot pixel cannot dominate the noise
    # estimate; report the trimming in the region description.
    limit = 64.0
    keep = (flat >= median - limit) & (flat <= median + limit)
    trimmed = int(flat.size - np.count_nonzero(keep))
    flat = flat[keep]
    dark = np.clip(dark, median - limit, median + limit)
    sigma_total = float(np.std(flat))
    sigma_robust = robust_sigma(flat)

    read_noise = None
    read_noise_samples = 0
    if source == "masked rows" and dark.shape[0] >= 2:
        within = []
        for parity in (0, 1):
            sub = dark[row_indices % 2 == parity]
            n = sub.shape[0]
            if n >= 2 and _c4(n) > 0:
                within.append(sub.std(axis=0, ddof=1) / _c4(n))
        if within:
            joined = np.concatenate(within)
            read_noise = float(np.median(joined))
            read_noise_samples = int(joined.size)

    column_fpn = None
    if source == "masked rows" and dark.shape[0] >= 2:
        col_means = dark.mean(axis=0)
        parity_median = np.array(
            [np.median(col_means[0::2]), np.median(col_means[1::2])], dtype=np.float64
        )
        residual = col_means - parity_median[np.arange(col_means.size) % 2]
        column_fpn = robust_sigma(residual)

    row_mean_profile = dark.mean(axis=1)
    row_fpn = robust_sigma(row_mean_profile - np.median(row_mean_profile)) if row_mean_profile.size >= 2 else None

    status = "measured" if source.startswith("masked") else "estimated"
    return {
        "status": status,
        "source": source,
        "region": region_desc,
        "trimmed_outlier_pixels": trimmed,
        "median_dn": _f(median, 3),
        "mean_dn": _f(float(np.mean(flat)), 3),
        "sigma_total_dn": _f(sigma_total, 3),
        "sigma_robust_dn": _f(sigma_robust, 3),
        "read_noise_estimate_dn": _f(read_noise, 3),
        "read_noise_samples": read_noise_samples,
        "column_fpn_sigma_dn": _f(column_fpn, 3),
        "row_fpn_sigma_dn": _f(row_fpn, 3),
        "per_channel": per_channel,
        "masked_row_indices": [int(v) for v in row_indices],
        "masked_col_indices": [int(v) for v in col_indices],
        "method": (
            "median/robust sigma over masked border pixels; read noise is the "
            "median within-column/within-row-parity sigma corrected by c4(n); "
            "column FPN is the robust sigma of column means after removing the "
            "column-parity median"
        ),
        "limits": (
            "Masked rows are few and come from normal photographs. They measure "
            "read+fixed-pattern noise at that ISO, not temporal read noise from "
            "repeated dark frames, and they cannot separate dark current."
        ),
    }


def measure_cfa(raw: np.ndarray, crop: dict[str, int] | None, bits: int = 12) -> dict[str, Any]:
    """Report CFA block statistics and the model-constrained phase.

    A Bayer phase is a colour labelling, not a spatial frequency: every phase
    has the same sampling geometry.  Distinguishing R from B at the two
    diagonal sites needs a known neutral/colour target, so the pattern itself
    remains model-constrained.  The green-branch imbalance is measurable and
    is useful as a sanity check.
    """
    h, w = raw.shape
    if crop and crop.get("width", 0) > 8 and crop.get("height", 0) > 8:
        y0 = max(0, crop["top"] + 2)
        y1 = min(h, crop["top"] + crop["height"] - 2)
        x0 = max(0, crop["left"] + 2)
        x1 = min(w, crop["left"] + crop["width"] - 2)
    else:
        y0, y1, x0, x1 = 0, h, 0, w
    region = raw[y0:y1, x0:x1].astype(np.float64)
    if region.size == 0:
        return {"status": "unavailable", "pattern": CFA_PATTERN, "source": CFA_SOURCE}
    p00 = float(region[0::2, 0::2].mean())
    p01 = float(region[0::2, 1::2].mean())
    p10 = float(region[1::2, 0::2].mean())
    p11 = float(region[1::2, 1::2].mean())
    g_mean = (p01 + p10) / 2.0
    imbalance = abs(p01 - p10) / g_mean if g_mean else None
    clipped = bool(region.max() >= (2 ** bits) - 24)
    return {
        "status": "estimated",
        "pattern": CFA_PATTERN,
        "source": CFA_SOURCE,
        "block_means_rggb_dn": {
            "R_00": _f(p00, 3),
            "G1_01": _f(p01, 3),
            "G2_10": _f(p10, 3),
            "B_11": _f(p11, 3),
        },
        "green_branch_imbalance": _f(imbalance, 5),
        "region": {"left": x0, "top": y0, "width": x1 - x0, "height": y1 - y0},
        "scene_clipped": clipped,
        "method": (
            "2x2 block means in the active crop; phase is fixed by the 30D model "
            "convention, and green-branch agreement is the measurable check"
        ),
        "limits": (
            "The R/B diagonal assignment cannot be measured from an unknown scene; "
            "it needs a neutral grey card or colour target in a calibration capture."
        ),
    }


def measure_clipping(raw: np.ndarray) -> dict[str, Any]:
    """Find a hard top-code plateau (observed clip level)."""
    total = int(raw.size)
    max_val = int(raw.max())
    count = int(np.count_nonzero(raw == max_val))
    fraction = count / total if total else 0.0
    threshold = max(32, int(total * 1e-4))
    clipped = count >= threshold
    near = int(np.count_nonzero(raw >= max_val - 8))
    return {
        "observed_max_dn": max_val,
        "observed_clip_dn": max_val if clipped else None,
        "clipped_pixels": count,
        "clipped_fraction": _f(fraction, 6),
        "hard_plateau": clipped,
        "near_clip_pixels": near,
        "p999_dn": _f(float(np.percentile(raw, 99.9)), 2),
        "status": "measured" if clipped else "unavailable",
        "method": "hard top-code plateau with at least max(32, 0.01%) pixels",
        "limits": (
            "A per-frame clip code is not the sensor white level. Scene clipping "
            "can occur before the sensor saturates, and a frame without highlights "
            "cannot measure the top code."
        ),
    }


def measure_fpn_banding(raw: np.ndarray, crop: dict[str, int] | None) -> dict[str, Any]:
    """Provisional row/column fixed-pattern and banding metrics from scene data."""
    h, w = raw.shape
    if crop and crop.get("width", 0) > 64 and crop.get("height", 0) > 64:
        y0 = max(0, crop["top"])
        y1 = min(h, crop["top"] + crop["height"])
        x0 = max(0, crop["left"])
        x1 = min(w, crop["left"] + crop["width"])
    else:
        y0, y1, x0, x1 = 0, h, 0, w
    region = raw[y0:y1, x0:x1].astype(np.float32)
    if region.shape[0] < 32 or region.shape[1] < 32:
        return {"status": "unavailable"}

    row_med = np.median(region, axis=1, keepdims=True)
    col_profile = np.median(region - row_med, axis=0)
    window = min(31, (col_profile.size // 2) * 2 + 1)
    if window >= 3:
        kernel = np.ones(window, dtype=np.float64) / window
        smooth = np.convolve(col_profile, kernel, mode="same")
        col_high = col_profile - smooth
    else:
        col_high = col_profile - np.mean(col_profile)

    col_med = np.median(region, axis=0, keepdims=True)
    row_profile = np.median(region - col_med, axis=1)
    window = min(31, (row_profile.size // 2) * 2 + 1)
    if window >= 3:
        kernel = np.ones(window, dtype=np.float64) / window
        smooth = np.convolve(row_profile, kernel, mode="same")
        row_high = row_profile - smooth
    else:
        row_high = row_profile - np.mean(row_profile)

    def periodicity(profile: np.ndarray) -> tuple[int | None, float | None]:
        if profile.size < 32:
            return None, None
        spec = np.abs(np.fft.rfft(profile.astype(np.float64)))
        spec[0] = 0.0
        lo = max(1, int(profile.size / 64))
        # Periods below four pixels are the CFA pattern itself, not banding.
        hi = min(spec.size - 1, int(profile.size / 4))
        if hi <= lo:
            return None, None
        idx = int(np.argmax(spec[lo:hi + 1]) + lo)
        if idx <= 0:
            return None, None
        return int(round(profile.size / idx)), _f(float(spec[idx]), 4)

    col_period, col_amp = periodicity(col_high)
    row_period, row_amp = periodicity(row_high)
    return {
        "status": "provisional",
        "scene_column_profile_sigma_dn": _f(robust_sigma(col_high), 3),
        "scene_row_profile_sigma_dn": _f(robust_sigma(row_high), 3),
        "scene_column_dominant_period_px": col_period,
        "scene_column_peak_amplitude": col_amp,
        "scene_row_dominant_period_px": row_period,
        "scene_row_peak_amplitude": row_amp,
        "method": (
            "median row/column profile of the active crop, 31-pixel moving-average "
            "high-pass, robust sigma and FFT peak"
        ),
        "limits": (
            "Scene structure contaminates these profiles. They are useful only as "
            "a provisional screen; calibrated FPN/banding needs repeated dark frames "
            "and flat fields."
        ),
    }


def _median_shift(arr: np.ndarray, dy: int, dx: int) -> np.ndarray:
    """arr shifted by (dy, dx): out[y, x] = arr[y + dy, x + dx], NaN where that leaves the array."""
    h, w = arr.shape
    out = np.full((h, w), np.nan, dtype=np.float32)
    ys0, ys1 = max(0, -dy), min(h, h - dy)
    xs0, xs1 = max(0, -dx), min(w, w - dx)
    yd0, yd1 = ys0 + dy, ys1 + dy
    xd0, xd1 = xs0 + dx, xs1 + dx
    out[ys0:ys1, xs0:xs1] = arr[yd0:yd1, xd0:xd1]
    return out


def _median_neighbors(arr: np.ndarray, offsets: list[tuple[int, int]]) -> np.ndarray:
    stack = np.stack([_median_shift(arr, dy, dx) for dy, dx in offsets], axis=0)
    return np.nanmedian(stack, axis=0)


def defect_scan(
    raw: np.ndarray,
    crop: dict[str, int] | None,
    black_dn: float,
    sigma_dn: float,
    *,
    factor: float = 8.0,
    floor_dn: float = 64.0,
) -> dict[str, Any]:
    """Find hot/dead pixel candidates in one frame.

    A candidate must be an outlier on both its horizontal and vertical
    same-colour neighbours, which suppresses ordinary scene edges.  A single
    frame cannot confirm a defect; the caller intersects candidates across
    frames.
    """
    h, w = raw.shape
    if crop and crop.get("width", 0) > 16 and crop.get("height", 0) > 16:
        y0 = max(0, crop["top"])
        y1 = min(h, crop["top"] + crop["height"])
        x0 = max(0, crop["left"])
        x1 = min(w, crop["left"] + crop["width"])
    else:
        y0, y1, x0, x1 = 0, h, 0, w
    margin = 3
    y0, y1 = y0 + margin, y1 - margin
    x0, x1 = x0 + margin, x1 - margin
    if y1 - y0 < 8 or x1 - x0 < 8:
        return {"status": "unavailable"}
    region = raw[y0:y1, x0:x1].astype(np.float32)

    # Same-colour neighbours at +/-2 pixels for every Bayer site.  For R/B
    # these are the diagonal/axis neighbours; for G they are the axis and
    # diagonal green sites.  Intersecting horizontal and vertical outliers is
    # the edge rejection.
    h_neigh = _median_neighbors(region, [(0, -2), (0, 2)])
    v_neigh = _median_neighbors(region, [(-2, 0), (2, 0)])
    h_resid = region - h_neigh
    v_resid = region - v_neigh
    expected = (h_neigh + v_neigh) / 2.0

    threshold = max(floor_dn, factor * max(sigma_dn, 1.0))
    hot = (h_resid > threshold) & (v_resid > threshold) & np.isfinite(expected)
    dead = (
        (h_resid < -threshold)
        & (v_resid < -threshold)
        & (expected - black_dn > 4.0 * threshold)
        & np.isfinite(expected)
    )

    hot_y, hot_x = np.nonzero(hot)
    dead_y, dead_x = np.nonzero(dead)
    hot_scores = np.minimum(h_resid[hot], v_resid[hot]) if hot_y.size else np.array([], dtype=np.float32)
    dead_scores = np.maximum(h_resid[dead], v_resid[dead]) if dead_y.size else np.array([], dtype=np.float32)

    return {
        "status": "provisional",
        "threshold_dn": _f(threshold, 3),
        "hot_count": int(hot_y.size),
        "dead_count": int(dead_y.size),
        "hot_points": [
            [int(x0 + x), int(y0 + y), _f(float(score), 2)]
            for y, x, score in zip(hot_y, hot_x, hot_scores)
        ],
        "dead_points": [
            [int(x0 + x), int(y0 + y), _f(float(score), 2)]
            for y, x, score in zip(dead_y, dead_x, dead_scores)
        ],
        "region": {"left": x0, "top": y0, "width": x1 - x0, "height": y1 - y0},
        "method": (
            "pixel must exceed max(64 DN, 8 sigma) above both horizontal and "
            "vertical same-colour neighbour medians (dead pixels: below both, "
            "with signal present)"
        ),
        "limits": (
            "One frame of an unknown scene has false positives at fine texture. "
            "Candidates are intersected across frames, but a confirmed map needs "
            "dark frames and flat fields."
        ),
    }


def analyze_frame(
    meta: Any,
    samples: np.ndarray,
    *,
    backend: str,
    backend_version: str,
    source_sha256: str,
    slices: list[int] | None = None,
    reconstructed_slices: bool = False,
) -> dict[str, Any]:
    """Run the per-frame measurements and return a JSON-ready record."""
    h, w = samples.shape
    crop = None
    if meta.crop_left is not None:
        crop = {
            "left": meta.crop_left,
            "top": meta.crop_top,
            "width": meta.crop_width,
            "height": meta.crop_height,
        }
    borders = detect_masked_borders(samples)
    black = measure_black_level(samples, borders)
    cfa = measure_cfa(samples, crop, meta.bits_per_sample or 12)
    clipping = measure_clipping(samples)
    fpn = measure_fpn_banding(samples, crop)
    sigma = black.get("read_noise_estimate_dn") or black.get("sigma_total_dn") or 1.0
    defect = defect_scan(samples, crop, black.get("median_dn") or 0.0, float(sigma))

    return {
        "metadata": meta.as_dict(),
        "source_sha256": source_sha256,
        "decoded": {
            "width": int(w),
            "height": int(h),
            "samples": int(samples.size),
            "dtype": "uint16",
            "backend": backend,
            "backend_version": backend_version,
            "slices": list(slices or []),
            "slice_reconstruction_applied": bool(reconstructed_slices),
            "frame_matches_metadata": (
                meta.frame_width is None
                or (int(w) == int(meta.frame_width) and int(h) == int(meta.ljpeg_height))
            ),
        },
        "active_area": {
            "metadata_crop": crop,
            "metadata_crop_source": "Canon SensorInfo (maker note 0x00e0, indices 5..8)",
            "detected_masked_borders": borders,
            "stored_frame": {"width": int(w), "height": int(h)},
            "status": "measured (masked borders) + metadata crop",
            "limits": (
                "The SensorInfo crop is the active-area declaration. The stored "
                "frame also contains readout/dummy margins; the black rows found "
                "here are the ones with dark signal in these captures."
            ),
        },
        "black_level": black,
        "cfa": cfa,
        "white_level": {
            **clipping,
            "bit_depth": meta.bits_per_sample,
            "theoretical_full_scale_dn": (2 ** meta.bits_per_sample - 1) if meta.bits_per_sample else None,
            "sensor_white_level_dn": (2 ** meta.bits_per_sample - 1) if meta.bits_per_sample else None,
            "status": "estimated (bit depth); per-frame clip codes are measured",
            "limits": (
                "The sensor white level is not present in these files. The "
                "theoretical 12-bit full scale is reported, and observed clip "
                "codes are kept separate so they are not mistaken for it."
            ),
        },
        "fixed_pattern_noise": {
            **fpn,
            "masked_column_fpn_sigma_dn": black.get("column_fpn_sigma_dn"),
            "masked_row_fpn_sigma_dn": black.get("row_fpn_sigma_dn"),
            "read_noise_estimate_dn": black.get("read_noise_estimate_dn"),
            "measured_source": black.get("source"),
        },
        "defects": defect,
    }
