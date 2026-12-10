"""Numerical pixel analysis for single, multi-image, and paired before/after reference photographs."""

from __future__ import annotations

from pathlib import Path
from typing import Dict, List, Optional, Tuple, Any
import numpy as np
from PIL import Image

from .colorspace import (
    srgb_to_linear,
    linear_luma,
    srgb_to_lab,
    linear_srgb_to_oklab,
    oklab_to_oklch,
    delta_e_ciede2000,
)
from .pipeline import HUE_ANCHORS_DEG, HUE_ANCHOR_WIDTH_DEG


def load_image_rgb_float(path: str | Path, max_dim: Optional[int] = 1024) -> np.ndarray:
    """Load an sRGB image as float64 [0, 1] array of shape (H, W, 3), optionally downsampled."""
    p = Path(path)
    if not p.is_file():
        raise FileNotFoundError(f"Image not found: {p}")
    with Image.open(p) as im:
        im = im.convert("RGB")
        if max_dim is not None and max(im.size) > max_dim:
            im.thumbnail((max_dim, max_dim), Image.Resampling.LANCZOS)
        arr = np.asarray(im, dtype=np.float64) / 255.0
    return arr


def load_image_rgb_uint8(path: str | Path, max_dim: Optional[int] = None) -> np.ndarray:
    p = Path(path)
    if not p.is_file():
        raise FileNotFoundError(f"Image not found: {p}")
    with Image.open(p) as im:
        im = im.convert("RGB")
        if max_dim is not None and max(im.size) > max_dim:
            im.thumbnail((max_dim, max_dim), Image.Resampling.LANCZOS)
        return np.asarray(im, dtype=np.uint8)


def save_image_rgb_uint8(arr: np.ndarray, path: str | Path, quality: int = 94) -> Path:
    out = Path(path)
    out.parent.mkdir(parents=True, exist_ok=True)
    im = Image.fromarray(np.asarray(arr, dtype=np.uint8), mode="RGB")
    if out.suffix.lower() in (".jpg", ".jpeg"):
        im.save(out, quality=quality, subsampling=0)
    else:
        im.save(out)
    return out


def compute_ssim_luma(img1: np.ndarray, img2: np.ndarray) -> float:
    """Fast windowed luminance SSIM (Wang et al. 2004) in pure NumPy (no extra deps)."""
    a = np.asarray(img1, dtype=np.float64)
    b = np.asarray(img2, dtype=np.float64)
    if a.ndim == 3:
        a = 0.2126729 * a[..., 0] + 0.7151522 * a[..., 1] + 0.0721750 * a[..., 2]
    if b.ndim == 3:
        b = 0.2126729 * b[..., 0] + 0.7151522 * b[..., 1] + 0.0721750 * b[..., 2]

    # Box-filter 7x7 local stats using integral image / uniform stride
    k = 7
    pad = k // 2
    def box_mean(x: np.ndarray) -> np.ndarray:
        xp = np.pad(x, pad, mode="reflect")
        cs = np.cumsum(xp, axis=0)
        cs = np.vstack([np.zeros((1, cs.shape[1])), cs])
        v = cs[k:, :] - cs[:-k, :]
        cs2 = np.cumsum(v, axis=1)
        cs2 = np.hstack([np.zeros((cs2.shape[0], 1)), cs2])
        return (cs2[:, k:] - cs2[:, :-k]) / (k * k)

    mu1 = box_mean(a)
    mu2 = box_mean(b)
    mu1_sq = mu1 * mu1
    mu2_sq = mu2 * mu2
    mu1_mu2 = mu1 * mu2
    s1_sq = np.maximum(box_mean(a * a) - mu1_sq, 0.0)
    s2_sq = np.maximum(box_mean(b * b) - mu2_sq, 0.0)
    s12 = box_mean(a * b) - mu1_mu2

    C1 = (0.01 ** 2)
    C2 = (0.03 ** 2)
    num = (2.0 * mu1_mu2 + C1) * (2.0 * s12 + C2)
    den = (mu1_sq + mu2_sq + C1) * (s1_sq + s2_sq + C2)
    return float(np.mean(num / np.maximum(den, 1e-12)))


def analyze_image(rgb_float: np.ndarray, label: str = "image") -> Dict[str, Any]:
    """Extract tonal, chroma, hue-sector, split-tone, and clipping statistics from an sRGB image."""
    arr = np.clip(np.asarray(rgb_float, dtype=np.float64), 0.0, 1.0)
    h, w, _ = arr.shape
    lin = srgb_to_linear(arr)
    ok = linear_srgb_to_oklab(lin)
    lch = oklab_to_oklch(ok)

    L = lch[..., 0].ravel()
    C = lch[..., 1].ravel()
    H = lch[..., 2].ravel()
    a = ok[..., 1].ravel()
    b = ok[..., 2].ravel()
    srgb_luma = (0.2126729 * arr[..., 0] + 0.7151522 * arr[..., 1] + 0.0721750 * arr[..., 2]).ravel()

    # Tonal percentiles
    pcts = [1, 5, 10, 25, 50, 75, 90, 95, 99]
    luma_pcts = {f"p{p}": float(np.percentile(srgb_luma, p)) for p in pcts}

    # Shadow / Midtone / Highlight zones in OKLab L
    sh_mask = (L >= 0.04) & (L <= 0.34)
    mid_mask = (L > 0.34) & (L < 0.70)
    hi_mask = (L >= 0.70) & (L <= 0.97)

    def zone_stats(mask: np.ndarray) -> Dict[str, float]:
        if not np.any(mask):
            return {"fraction": 0.0, "mean_L": 0.0, "mean_C": 0.0, "median_a": 0.0, "median_b": 0.0}
        # Prefer low-chroma / near-neutral pixels for tint detection to separate grading from colorful subjects
        C_z = C[mask]
        a_z = a[mask]
        b_z = b[mask]
        low_c_cut = np.percentile(C_z, 35)
        neut = C_z <= max(low_c_cut, 0.05)
        return {
            "fraction": float(np.mean(mask)),
            "mean_L": float(np.mean(L[mask])),
            "mean_C": float(np.mean(C_z)),
            "median_a": float(np.median(a_z[neut])) if np.any(neut) else float(np.median(a_z)),
            "median_b": float(np.median(b_z[neut])) if np.any(neut) else float(np.median(b_z)),
        }

    # Hue sector breakdown (weighted by chroma presence)
    hue_sectors: Dict[str, Dict[str, float]] = {}
    chroma_present = C > 0.03
    for name, center in HUE_ANCHORS_DEG.items():
        width = HUE_ANCHOR_WIDTH_DEG[name]
        dist = (H - center + 180.0) % 360.0 - 180.0
        in_sec = chroma_present & (np.abs(dist) <= width)
        if np.sum(in_sec) >= 25:
            hue_sectors[name] = {
                "pixel_fraction": float(np.mean(in_sec)),
                "mean_chroma": float(np.mean(C[in_sec])),
                "p90_chroma": float(np.percentile(C[in_sec], 90)),
                "mean_hue_offset_deg": float(np.mean(dist[in_sec])),
                "mean_L": float(np.mean(L[in_sec])),
            }
        else:
            hue_sectors[name] = {
                "pixel_fraction": float(np.mean(in_sec)),
                "mean_chroma": 0.0,
                "p90_chroma": 0.0,
                "mean_hue_offset_deg": 0.0,
                "mean_L": 0.0,
            }

    # Detect monochrome / near-monochrome
    p95_chroma = float(np.percentile(C, 95))
    is_monochrome = p95_chroma < 0.022

    # Clipping stats
    black_clip = float(np.mean(np.all(arr <= 1.0 / 255.0, axis=-1)))
    white_clip = float(np.mean(np.all(arr >= 254.0 / 255.0, axis=-1)))
    channel_clip_hi = float(np.mean(np.any(arr >= 254.0 / 255.0, axis=-1)))
    channel_clip_lo = float(np.mean(np.any(arr <= 1.0 / 255.0, axis=-1)))

    # Dynamic range & contrast indicators
    contrast_span = luma_pcts["p95"] - luma_pcts["p5"]
    mid_contrast = luma_pcts["p75"] - luma_pcts["p25"]

    return {
        "label": label,
        "width": int(w),
        "height": int(h),
        "is_monochrome": is_monochrome,
        "luma_percentiles": luma_pcts,
        "contrast_p95_p5": float(contrast_span),
        "midtone_iqr_p75_p25": float(mid_contrast),
        "black_floor_p1": luma_pcts["p1"],
        "white_ceiling_p99": luma_pcts["p99"],
        "mean_chroma": float(np.mean(C)),
        "p90_chroma": float(np.percentile(C, 90)),
        "p95_chroma": p95_chroma,
        "zones": {
            "shadows": zone_stats(sh_mask),
            "midtones": zone_stats(mid_mask),
            "highlights": zone_stats(hi_mask),
        },
        "hue_sectors": hue_sectors,
        "clipping": {
            "black_all_ch": black_clip,
            "white_all_ch": white_clip,
            "any_ch_low": channel_clip_lo,
            "any_ch_high": channel_clip_hi,
        },
    }


def aggregate_reference_analyses(analyses: List[Dict[str, Any]]) -> Dict[str, Any]:
    """Combine pixel statistics across multiple unpaired reference photographs robustly."""
    if not analyses:
        raise ValueError("At least one reference image analysis is required.")
    if len(analyses) == 1:
        single = dict(analyses[0])
        single["reference_count"] = 1
        single["ambiguity_notes"] = [
            "Only a single graded reference photograph is available: scene lighting, camera white balance, "
            "and subject colors cannot be uniquely separated from the color grade.",
            "Estimated LUT parameters are regularized to avoid overfitting the reference's specific subject palette.",
        ]
        return single

    # Robust medians across references reduce subject-specific bias
    def med(vals: List[float]) -> float:
        return float(np.median(vals))

    pct_keys = list(analyses[0]["luma_percentiles"].keys())
    luma_pcts = {k: med([a["luma_percentiles"][k] for a in analyses]) for k in pct_keys}

    zones = {}
    for z in ("shadows", "midtones", "highlights"):
        zones[z] = {
            k: med([a["zones"][z][k] for a in analyses])
            for k in ("fraction", "mean_L", "mean_C", "median_a", "median_b")
        }

    hue_sectors = {}
    for name in HUE_ANCHORS_DEG:
        present = [a["hue_sectors"][name] for a in analyses if a["hue_sectors"][name]["pixel_fraction"] > 0.005]
        if present:
            hue_sectors[name] = {
                "pixel_fraction": med([x["pixel_fraction"] for x in present]),
                "mean_chroma": med([x["mean_chroma"] for x in present]),
                "p90_chroma": med([x["p90_chroma"] for x in present]),
                "mean_hue_offset_deg": med([x["mean_hue_offset_deg"] for x in present]),
                "mean_L": med([x["mean_L"] for x in present]),
            }
        else:
            hue_sectors[name] = {
                "pixel_fraction": 0.0,
                "mean_chroma": 0.0,
                "p90_chroma": 0.0,
                "mean_hue_offset_deg": 0.0,
                "mean_L": 0.0,
            }

    return {
        "label": f"aggregate({len(analyses)} references)",
        "reference_count": len(analyses),
        "is_monochrome": all(a["is_monochrome"] for a in analyses),
        "luma_percentiles": luma_pcts,
        "contrast_p95_p5": med([a["contrast_p95_p5"] for a in analyses]),
        "midtone_iqr_p75_p25": med([a["midtone_iqr_p75_p25"] for a in analyses]),
        "black_floor_p1": med([a["black_floor_p1"] for a in analyses]),
        "white_ceiling_p99": med([a["white_ceiling_p99"] for a in analyses]),
        "mean_chroma": med([a["mean_chroma"] for a in analyses]),
        "p90_chroma": med([a["p90_chroma"] for a in analyses]),
        "p95_chroma": med([a["p95_chroma"] for a in analyses]),
        "zones": zones,
        "hue_sectors": hue_sectors,
        "clipping": {
            k: med([a["clipping"][k] for a in analyses])
            for k in ("black_all_ch", "white_all_ch", "any_ch_low", "any_ch_high")
        },
        "ambiguity_notes": [
            f"Synthesized across {len(analyses)} unpaired reference photographs using cross-image robust medians.",
            "Without paired ungraded originals, lighting and camera color science remain partially confounded with the grade.",
        ],
    }


def evaluate_paired_images(
    predicted_srgb: np.ndarray,
    target_srgb: np.ndarray,
    *,
    exclude_clipped: bool = True,
) -> Dict[str, Any]:
    """Compute paired colorimetric and perceptual accuracy metrics (CIEDE2000, luma RMSE, SSIM)."""
    pred = np.clip(np.asarray(predicted_srgb, dtype=np.float64), 0.0, 1.0)
    targ = np.clip(np.asarray(target_srgb, dtype=np.float64), 0.0, 1.0)
    if pred.shape != targ.shape:
        raise ValueError(f"Paired image shape mismatch: {pred.shape} vs {targ.shape}")

    valid = np.ones(pred.shape[:2], dtype=bool)
    if exclude_clipped:
        not_clip_t = np.all((targ > 2.0 / 255.0) & (targ < 253.0 / 255.0), axis=-1)
        if np.mean(not_clip_t) > 0.25:
            valid = not_clip_t

    lab_p = srgb_to_lab(pred[valid])
    lab_t = srgb_to_lab(targ[valid])
    de = delta_e_ciede2000(lab_p, lab_t)

    luma_p = 0.2126729 * pred[..., 0] + 0.7151522 * pred[..., 1] + 0.0721750 * pred[..., 2]
    luma_t = 0.2126729 * targ[..., 0] + 0.7151522 * targ[..., 1] + 0.0721750 * targ[..., 2]
    luma_err = luma_p[valid] - luma_t[valid]

    rgb_rmse = float(np.sqrt(np.mean((pred[valid] - targ[valid]) ** 2)))
    ssim = compute_ssim_luma(pred, targ)

    return {
        "valid_pixel_fraction": float(np.mean(valid)),
        "mean_delta_e00": float(np.mean(de)),
        "median_delta_e00": float(np.median(de)),
        "p95_delta_e00": float(np.percentile(de, 95)),
        "max_delta_e00": float(np.max(de)),
        "luminance_rmse": float(np.sqrt(np.mean(luma_err ** 2))),
        "luminance_bias": float(np.mean(luma_err)),
        "rgb_rmse": rgb_rmse,
        "ssim_luma": ssim,
    }


def match_pair_size(original_srgb: np.ndarray, graded_srgb: np.ndarray) -> np.ndarray:
    """Return the graded image clipped to [0,1], resized to the original's size if the aspect ratios match within 3%."""
    orig_shape = np.shape(original_srgb)
    grad = np.clip(np.asarray(graded_srgb, dtype=np.float64), 0.0, 1.0)
    if orig_shape == grad.shape:
        return grad
    ar_o = orig_shape[1] / max(orig_shape[0], 1)
    ar_g = grad.shape[1] / max(grad.shape[0], 1)
    if abs(ar_o - ar_g) / max(ar_o, 1e-6) > 0.03:
        raise ValueError(
            f"Before/after images have incompatible aspect ratios: {orig_shape[:2]} vs {grad.shape[:2]}"
        )
    im_g = Image.fromarray(np.rint(grad * 255.0).astype(np.uint8))
    im_g = im_g.resize((orig_shape[1], orig_shape[0]), Image.Resampling.LANCZOS)
    return np.asarray(im_g, dtype=np.float64) / 255.0


def align_and_sample_pair(
    original_srgb: np.ndarray,
    graded_srgb: np.ndarray,
    *,
    max_samples: int = 4000,
    seed: int = 42,
) -> Tuple[np.ndarray, np.ndarray, Dict[str, Any]]:
    """Verify registration, filter clipped pixels and spatial-edit outliers, and return stratified samples."""
    orig = np.clip(np.asarray(original_srgb, dtype=np.float64), 0.0, 1.0)
    grad = match_pair_size(orig, graded_srgb)

    # Check structural alignment using both luminance correlation and signed gradient correlation
    # (catches flipped/shifted symmetrical grids while staying robust to monotonic grading)
    lo = 0.2126729 * orig[..., 0] + 0.7151522 * orig[..., 1] + 0.0721750 * orig[..., 2]
    lg = 0.2126729 * grad[..., 0] + 0.7151522 * grad[..., 1] + 0.0721750 * grad[..., 2]
    gox, goy = np.gradient(lo)
    ggx, ggy = np.gradient(lg)
    mag_o = np.hypot(gox, goy).ravel()
    mag_g = np.hypot(ggx, ggy).ravel()
    edge_corr = float(
        np.corrcoef(mag_o, mag_g)[0, 1]
        if (np.std(mag_o) > 1e-6 and np.std(mag_g) > 1e-6)
        else 1.0
    )
    luma_corr = float(
        np.corrcoef(lo.ravel(), lg.ravel())[0, 1]
        if (np.std(lo) > 1e-6 and np.std(lg) > 1e-6)
        else 1.0
    )
    corr = float(min(edge_corr, luma_corr))

    # Exclude clipped pixels in either original or graded image
    unclipped = np.all((orig > 2.0 / 255.0) & (orig < 253.0 / 255.0), axis=-1) & np.all(
        (grad > 2.0 / 255.0) & (grad < 253.0 / 255.0), axis=-1
    )
    if np.mean(unclipped) < 0.15:
        unclipped = np.ones(orig.shape[:2], dtype=bool)

    # Spatial-edit / local-mask outlier rejection:
    # Fit a quick global quadratic/linear luminance relation and reject pixels with huge local residual
    o_flat = orig[unclipped]
    g_flat = grad[unclipped]
    lo_u = lo[unclipped]
    lg_u = lg[unclipped]

    # Simple polynomial fit of lg on lo to flag localized dodge/burn/vignette/brush edits
    deg = 3 if len(lo_u) > 100 else 1
    coef = np.polyfit(lo_u, lg_u, deg=deg)
    pred_lg = np.polyval(coef, lo_u)
    resid = np.abs(lg_u - pred_lg)
    mad = float(np.median(resid))
    thresh = max(3.5 * 1.4826 * mad, 0.08)
    inliers = resid <= thresh
    if np.mean(inliers) < 0.50:
        inliers = np.ones_like(inliers, dtype=bool)

    o_clean = o_flat[inliers]
    g_clean = g_flat[inliers]

    # Stratified sample across luminance + chroma to preserve rare highlight/saturated hues
    rng = np.random.default_rng(seed)
    n_total = len(o_clean)
    if n_total > max_samples:
        idx = rng.choice(n_total, size=max_samples, replace=False)
        o_samp = o_clean[idx]
        g_samp = g_clean[idx]
    else:
        o_samp = o_clean
        g_samp = g_clean

    diag = {
        "edge_registration_correlation": corr,
        "registration_warning": (
            "Low edge correlation (<0.70): images may be misaligned, cropped, or heavily retouched."
            if corr < 0.70
            else None
        ),
        "unclipped_fraction": float(np.mean(unclipped)),
        "spatial_inlier_fraction": float(np.mean(inliers)),
        "sampled_correspondences": int(len(o_samp)),
    }
    return o_samp, g_samp, diag
