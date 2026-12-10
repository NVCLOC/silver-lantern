"""Constrained numerical optimization & bounded iterative refinement for Film Lab.

Supports:
1. Paired before/after fitting: regularized nonlinear least squares (SciPy `least_squares`
   with `soft_l1` loss and box bounds, or deterministic pure-NumPy coordinate/Levenberg-Marquardt
   fallback when SciPy is unavailable) over registered unclipped correspondences.
2. Unpaired reference look estimation: fits a *generalized* photographic LookSpec from
   statistical tonal/split-tone/chroma tendencies without performing naive histogram transfer.
3. Bounded iterative evaluation & refinement loop retaining the best validated candidate.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Dict, List, Optional, Tuple, Any
import numpy as np

from .colorspace import (
    srgb_to_lab,
    delta_e_ciede2000,
    srgb_to_linear,
    linear_srgb_to_oklab,
)
from .pipeline import (
    LookSpec,
    ToneCurveSpec,
    SelectiveColorSpec,
    SplitToneSpec,
    MonochromeSpec,
    SpatialFilmSpec,
    HUE_ANCHORS_DEG,
    apply_look,
    sample_lut3d,
)
from .lut_io import CubeLUT, inspect_lut
from .analyze import (
    analyze_image,
    aggregate_reference_analyses,
    align_and_sample_pair,
    evaluate_paired_images,
    match_pair_size,
)

try:
    from scipy.optimize import least_squares as _scipy_least_squares

    HAS_SCIPY = True
except ImportError:  # pragma: no cover
    _scipy_least_squares = None
    HAS_SCIPY = False


@dataclass
class IterationRecord:
    iteration: int
    objective: float
    mean_delta_e00: Optional[float]
    p95_delta_e00: Optional[float]
    luminance_rmse: Optional[float]
    lut_healthy: bool
    max_local_slope: float
    max_second_diff: float
    notes: str


@dataclass
class OptimizationResult:
    best_look: LookSpec
    best_iteration: int
    iterations: List[IterationRecord] = field(default_factory=list)
    metrics: Dict[str, Any] = field(default_factory=dict)
    solver_backend: str = "scipy" if HAS_SCIPY else "numpy_fallback"
    warnings: List[str] = field(default_factory=list)


# ---------------------------------------------------------------------------
# Parameter Vector Encoding / Decoding (Regularized Smooth Photographic Space)
# ---------------------------------------------------------------------------

_HUE_ORDER = ("red", "orange", "yellow", "green", "cyan", "blue", "magenta")

# Parameter layout (34 bounded, physically interpretable parameters):
#  0: exposure_ev           [-1.5, +1.5]
#  1: contrast              [0.65, 1.55]
#  2: black_lift            [0.00, 0.10]
#  3: shadow_toe            [-0.28, 0.45]
#  4: highlight_rolloff     [0.00, 0.95]
#  5: white_ceiling         [0.88, 1.00]
#  6: wb_r                  [0.75, 1.30]
#  7: wb_b                  [0.75, 1.30]
#  8: ch_gamma_r            [0.85, 1.18]
#  9: ch_gamma_b            [0.85, 1.18]
# 10: global_saturation     [0.25, 1.55]
# 11: vibrance              [-0.35, 0.45]
# 12: shadow_saturation     [0.55, 1.25]
# 13: highlight_saturation  [0.55, 1.20]
# 14..19: split_tone (sh_a, sh_b, mid_a, mid_b, hi_a, hi_b)  [-0.04, +0.04]
# 20..26: hue_shift_deg for 7 anchors                         [-25.0, +25.0]
# 27..33: hue_saturation for 7 anchors                        [0.50, 1.50]

_BOUNDS_LO = np.array(
    [
        -1.5, 0.65, 0.00, -0.28, 0.00, 0.88,
        0.75, 0.75, 0.85, 0.85,
        0.25, -0.35, 0.55, 0.55,
        -0.04, -0.04, -0.04, -0.04, -0.04, -0.04,
        -25.0, -25.0, -25.0, -25.0, -25.0, -25.0, -25.0,
        0.50, 0.50, 0.50, 0.50, 0.50, 0.50, 0.50,
    ],
    dtype=np.float64,
)

_BOUNDS_HI = np.array(
    [
        1.5, 1.55, 0.10, 0.45, 0.95, 1.00,
        1.30, 1.30, 1.18, 1.18,
        1.55, 0.45, 1.25, 1.20,
        0.04, 0.04, 0.04, 0.04, 0.04, 0.04,
        25.0, 25.0, 25.0, 25.0, 25.0, 25.0, 25.0,
        1.50, 1.50, 1.50, 1.50, 1.50, 1.50, 1.50,
    ],
    dtype=np.float64,
)

_NEUTRAL_VEC = np.array(
    [
        0.0, 1.0, 0.0, 0.0, 0.0, 1.0,
        1.0, 1.0, 1.0, 1.0,
        1.0, 0.0, 1.0, 1.0,
        0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
        0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0,
        1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0,
    ],
    dtype=np.float64,
)

# Regularization scales (prevents wild overfitting of poorly represented hues)
_REG_SCALES = np.array(
    [
        1.0, 0.40, 0.05, 0.30, 0.50, 0.08,
        0.20, 0.20, 0.12, 0.12,
        0.45, 0.35, 0.35, 0.35,
        0.025, 0.025, 0.025, 0.025, 0.025, 0.025,
        15.0, 15.0, 15.0, 15.0, 15.0, 15.0, 15.0,
        0.35, 0.35, 0.35, 0.35, 0.35, 0.35, 0.35,
    ],
    dtype=np.float64,
)


def look_to_vector(look: LookSpec) -> np.ndarray:
    v = np.empty(34, dtype=np.float64)
    v[0] = look.tone.exposure_ev
    v[1] = look.tone.contrast
    v[2] = look.tone.black_lift
    v[3] = look.tone.shadow_toe
    v[4] = look.tone.highlight_rolloff
    v[5] = look.tone.white_ceiling
    v[6] = look.wb_gains[0] / max(look.wb_gains[1], 1e-6)
    v[7] = look.wb_gains[2] / max(look.wb_gains[1], 1e-6)
    v[8] = look.tone.channel_gamma[0]
    v[9] = look.tone.channel_gamma[2]
    v[10] = look.selective.global_saturation
    v[11] = look.selective.vibrance
    v[12] = look.selective.shadow_saturation
    v[13] = look.selective.highlight_saturation
    v[14:16] = look.split_tone.shadow_ab
    v[16:18] = look.split_tone.midtone_ab
    v[18:20] = look.split_tone.highlight_ab
    for i, h in enumerate(_HUE_ORDER):
        v[20 + i] = look.selective.hue_shift_deg.get(h, 0.0)
        v[27 + i] = look.selective.hue_saturation.get(h, 1.0)
    return np.clip(v, _BOUNDS_LO, _BOUNDS_HI)


def vector_to_look(v: np.ndarray, template: LookSpec) -> LookSpec:
    vc = np.clip(np.asarray(v, dtype=np.float64), _BOUNDS_LO, _BOUNDS_HI)
    look = template.clone()
    look.tone.exposure_ev = float(vc[0])
    look.tone.contrast = float(vc[1])
    look.tone.black_lift = float(vc[2])
    look.tone.shadow_toe = float(vc[3])
    look.tone.highlight_rolloff = float(vc[4])
    look.tone.white_ceiling = float(vc[5])
    look.wb_gains = (float(vc[6]), 1.0, float(vc[7]))
    look.tone.channel_gamma = (float(vc[8]), 1.0, float(vc[9]))
    look.selective.global_saturation = float(vc[10])
    look.selective.vibrance = float(vc[11])
    look.selective.shadow_saturation = float(vc[12])
    look.selective.highlight_saturation = float(vc[13])
    look.split_tone.shadow_ab = (float(vc[14]), float(vc[15]))
    look.split_tone.midtone_ab = (float(vc[16]), float(vc[17]))
    look.split_tone.highlight_ab = (float(vc[18]), float(vc[19]))
    look.selective.hue_shift_deg = {
        h: float(vc[20 + i]) for i, h in enumerate(_HUE_ORDER)
    }
    look.selective.hue_saturation = {
        h: float(vc[27 + i]) for i, h in enumerate(_HUE_ORDER)
    }
    return look


def _numpy_damped_gn(
    residual_fn,
    x0: np.ndarray,
    lo: np.ndarray,
    hi: np.ndarray,
    *,
    max_iter: int = 25,
    h_eps: float = 1e-3,
) -> np.ndarray:
    """Deterministic pure-NumPy bounded Levenberg-Marquardt / Gauss-Newton fallback."""
    x = np.clip(x0.copy(), lo, hi)
    r = residual_fn(x)
    cost = 0.5 * float(np.dot(r, r))
    lam = 1e-2
    n = len(x)
    span = np.maximum(hi - lo, 1e-3)

    for _ in range(max_iter):
        # Finite-difference Jacobian
        J = np.empty((len(r), n), dtype=np.float64)
        for j in range(n):
            step = max(h_eps * span[j], 1e-5)
            xp = x.copy()
            xp[j] = min(hi[j], x[j] + step)
            actual_step = xp[j] - x[j]
            if actual_step < 1e-7:
                xp[j] = max(lo[j], x[j] - step)
                actual_step = xp[j] - x[j]
            rp = residual_fn(xp)
            J[:, j] = (rp - r) / actual_step

        JTJ = J.T @ J
        g = J.T @ r
        diag = np.maximum(np.diag(JTJ), 1e-6)
        improved = False
        for _try in range(5):
            A = JTJ + lam * np.diag(diag)
            try:
                dx = -np.linalg.solve(A, g)
            except np.linalg.LinAlgError:
                lam *= 10.0
                continue
            cand = np.clip(x + dx, lo, hi)
            r_cand = residual_fn(cand)
            c_cand = 0.5 * float(np.dot(r_cand, r_cand))
            if c_cand < cost - 1e-9:
                x = cand
                r = r_cand
                cost = c_cand
                lam = max(lam * 0.4, 1e-5)
                improved = True
                break
            lam *= 4.0
        if not improved:
            break
    return x


# ---------------------------------------------------------------------------
# 1. Paired Before / After Optimization
# ---------------------------------------------------------------------------

def fit_paired_look(
    original_srgb: np.ndarray,
    graded_srgb: np.ndarray,
    *,
    name: str = "Matched Reference Look",
    slug: str = "matched-reference",
    max_rounds: int = 3,
    target_mean_delta_e: float = 1.8,
    reg_weight: float = 0.012,
    max_samples: int = 2400,
    seed: int = 42,
) -> OptimizationResult:
    """Fit a regularized continuous photographic LookSpec from a paired before/after image."""
    graded_srgb = match_pair_size(original_srgb, graded_srgb)
    orig_samp, grad_samp, reg_diag = align_and_sample_pair(
        original_srgb, graded_srgb, max_samples=max_samples, seed=seed
    )

    grad_analysis = analyze_image(graded_srgb, label="graded_target")
    template = LookSpec(
        name=name,
        slug=slug,
        category="reference_match",
        intended_stock_or_look="Paired original-to-graded photograph transformation",
        description="Constrained parametric color and tone transformation fitted to paired before/after photographs.",
        mood="Faithful photographic reproduction of the graded reference's tone curve, color balance, and selective palette.",
        processing_assumptions=[
            "Input and output are display-referred sRGB (IEC 61966-2-1, D65, [0.0, 1.0]).",
            "Fitted exclusively on unclipped, spatially consistent pixel correspondences.",
            "Spatial/local edits (vignetting, local dodge/burn, grain, halation) are excluded from the global 3D LUT.",
        ],
        research_sources=["Direct pixel correspondence fit from user-supplied before/after image pair."],
        approximation_confidence="high (paired correspondence calibration within global 3D LUT representability)",
        known_limitations=[
            "Global 3D LUTs cannot reproduce spatially varying edits (local masks, vignettes, radial gradients, grain, or halation).",
            "Hues absent from the reference pair are smoothly regularized toward neutral to prevent out-of-sample artifacts.",
        ],
    )

    if grad_analysis["is_monochrome"]:
        template.monochrome = MonochromeSpec(enabled=True, channel_weights=(0.28, 0.60, 0.12))

    # Precompute target OKLab for perceptual residual speed & smoothness
    targ_ok = linear_srgb_to_oklab(srgb_to_linear(grad_samp))
    n_pts = len(orig_samp)

    # Smart initialization from global luminance ratio and black/white endpoints
    x_init = _NEUTRAL_VEC.copy()
    lo_orig = 0.2126729 * orig_samp[:, 0] + 0.7151522 * orig_samp[:, 1] + 0.0721750 * orig_samp[:, 2]
    lo_grad = 0.2126729 * grad_samp[:, 0] + 0.7151522 * grad_samp[:, 1] + 0.0721750 * grad_samp[:, 2]
    med_ratio = float(np.median(lo_grad) / max(np.median(lo_orig), 1e-3))
    x_init[0] = float(np.clip(np.log2(max(med_ratio, 0.25)) * 0.7, -1.2, 1.2))
    x_init[2] = float(np.clip(np.percentile(lo_grad, 1) - 0.005, 0.0, 0.08))
    x_init[5] = float(np.clip(max(np.percentile(lo_grad, 99), 0.90), 0.90, 1.0))

    best_look = vector_to_look(x_init, template)
    best_score = float("inf")
    best_iter = 0
    history: List[IterationRecord] = []
    warnings: List[str] = []
    if reg_diag["registration_warning"]:
        warnings.append(reg_diag["registration_warning"])

    # Bounded iterative refinement schedule (increasing expressiveness / tuning regularization)
    round_configs = [
        # Round 1: coarse tone + WB + global sat + split tone (20 active params)
        ("Global tone, white balance, contrast, and split-tone fit", reg_weight * 1.5, 160, False),
        # Round 2: full 34-param regularized fit including selective hue & saturation
        ("Full perceptual selective-hue and luminance-saturation refinement", reg_weight, 340, True),
        # Round 3: fine polish with stronger smoothness check if target not yet met
        ("Fine colorimetric polish with gamut smoothness guard", reg_weight * 0.5, 340, True),
    ][: max(1, min(max_rounds, 3))]

    cur_x = x_init.copy()

    for round_idx, (desc, rw, max_nfev, enable_selective) in enumerate(round_configs, start=1):
        # Active indices mask
        active = np.arange(34) if enable_selective else np.arange(20)

        def residuals(x_sub: np.ndarray) -> np.ndarray:
            x_full = cur_x.copy()
            x_full[active] = x_sub
            cand_look = vector_to_look(x_full, template)
            pred = apply_look(orig_samp, cand_look)
            pred_ok = linear_srgb_to_oklab(srgb_to_linear(pred))
            # Perceptual OKLab residual (weighted L, a, b) + sRGB fidelity
            diff_ok = (pred_ok - targ_ok) * np.array([1.2, 1.6, 1.6])
            diff_rgb = (pred - grad_samp) * 0.6
            reg = (x_full - _NEUTRAL_VEC) / _REG_SCALES * (rw * np.sqrt(n_pts))
            return np.concatenate([diff_ok.ravel(), diff_rgb.ravel(), reg])

        if HAS_SCIPY and _scipy_least_squares is not None:
            res = _scipy_least_squares(
                residuals,
                cur_x[active],
                bounds=(_BOUNDS_LO[active], _BOUNDS_HI[active]),
                loss="soft_l1",
                f_scale=0.04,
                ftol=1e-4,
                xtol=1e-4,
                max_nfev=max_nfev,
            )
            cur_x[active] = res.x
        else:
            cur_x[active] = _numpy_damped_gn(
                residuals,
                cur_x[active],
                _BOUNDS_LO[active],
                _BOUNDS_HI[active],
                max_iter=min(14, max(8, max_nfev // 25)),
            )

        cand_look = vector_to_look(cur_x, template)
        # Evaluate on full paired image + check 17^3 LUT health
        pred_full = apply_look(original_srgb, cand_look)
        p_metrics = evaluate_paired_images(pred_full, graded_srgb)
        lut17 = CubeLUT(table=sample_lut3d(cand_look, 17), title=cand_look.name)
        health = inspect_lut(lut17)

        # Composite objective penalizes unhealthy LUT curvature/non-monotonicity
        penalty = 0.0 if health["healthy"] else 2.5
        obj = p_metrics["mean_delta_e00"] + 0.25 * p_metrics["p95_delta_e00"] + penalty

        rec = IterationRecord(
            iteration=round_idx,
            objective=float(obj),
            mean_delta_e00=p_metrics["mean_delta_e00"],
            p95_delta_e00=p_metrics["p95_delta_e00"],
            luminance_rmse=p_metrics["luminance_rmse"],
            lut_healthy=health["healthy"],
            max_local_slope=health["max_local_slope_ratio"],
            max_second_diff=health["max_second_diff"],
            notes=desc,
        )
        history.append(rec)

        if obj < best_score:
            best_score = obj
            best_look = cand_look
            best_iter = round_idx

        if p_metrics["mean_delta_e00"] <= target_mean_delta_e and health["healthy"]:
            break

    # Final full evaluation of retained best candidate
    final_pred = apply_look(original_srgb, best_look)
    final_metrics = evaluate_paired_images(final_pred, graded_srgb)
    final_metrics["registration"] = reg_diag

    return OptimizationResult(
        best_look=best_look,
        best_iteration=best_iter,
        iterations=history,
        metrics=final_metrics,
        warnings=warnings,
    )


# ---------------------------------------------------------------------------
# 2. Unpaired Reference Photograph Look Extraction (Generalized, Non-Histogram)
# ---------------------------------------------------------------------------

def fit_unpaired_reference_look(
    reference_images: List[np.ndarray],
    *,
    validation_images: Optional[List[np.ndarray]] = None,
    name: str = "Reference-Inspired Look",
    slug: str = "reference-inspired",
    max_rounds: int = 3,
) -> OptimizationResult:
    """Extract a generalized photographic look from one or more unpaired reference photos.

    Explicitly avoids copying the reference's raw scene histogram onto unrelated images.
    Instead extracts smooth photographic parameters: black floor, white ceiling, contrast
    energy, highlight roll-off, neutral-zone shadow/midtone/highlight tinting, and bounded
    chroma tendencies, then iteratively validates smoothness and generalization on neutral
    test fixtures.
    """
    if not reference_images:
        raise ValueError("Provide at least one reference image.")

    analyses = [analyze_image(img, label=f"ref_{i+1}") for i, img in enumerate(reference_images)]
    agg = aggregate_reference_analyses(analyses)

    # Estimate photographic look traits with strong conservative damping (avoid subject leakage!)
    is_mono = bool(agg["is_monochrome"])
    black_floor = float(np.clip(agg["black_floor_p1"], 0.0, 0.10))
    white_ceil = float(np.clip(agg["white_ceiling_p99"], 0.90, 1.0))
    span = float(agg["contrast_p95_p5"])
    iqr = float(agg["midtone_iqr_p75_p25"])

    # Typical natural neutral photo has contrast_p95_p5 ~ 0.72 and iqr ~ 0.34
    est_contrast = float(np.clip(0.88 + 0.55 * (iqr - 0.32) + 0.25 * (span - 0.72), 0.84, 1.32))
    est_black_lift = float(np.clip(max(0.0, black_floor - 0.015) * 0.75, 0.0, 0.065))
    est_white_ceil = float(np.clip(white_ceil if white_ceil < 0.97 else 0.99, 0.92, 1.0))
    est_rolloff = float(np.clip(0.35 + (1.0 - est_white_ceil) * 4.5 + (0.95 - est_contrast) * 0.4, 0.25, 0.82))
    est_shadow_toe = float(np.clip(est_black_lift * 4.0 + (1.02 - est_contrast) * 0.25, -0.14, 0.28))

    # Extract split-tone gently from the low-chroma (near-neutral) pixels of each tonal zone
    # Damped by 0.55 so scene color bias doesn't overwhelm unrelated photos
    damp = 0.55 if len(reference_images) == 1 else 0.72
    sh_z = agg["zones"]["shadows"]
    mid_z = agg["zones"]["midtones"]
    hi_z = agg["zones"]["highlights"]

    sh_ab = (
        float(np.clip(sh_z["median_a"] * damp, -0.022, 0.022)),
        float(np.clip(sh_z["median_b"] * damp, -0.024, 0.024)),
    )
    mid_ab = (
        float(np.clip(mid_z["median_a"] * damp * 0.5, -0.012, 0.012)),
        float(np.clip(mid_z["median_b"] * damp * 0.5, -0.015, 0.015)),
    )
    hi_ab = (
        float(np.clip(hi_z["median_a"] * damp * 0.75, -0.016, 0.016)),
        float(np.clip(hi_z["median_b"] * damp * 0.75, -0.020, 0.020)),
    )

    # Global saturation tendency compared against neutral photographic mean chroma (~0.075)
    est_sat = float(np.clip(0.65 + (agg["mean_chroma"] / 0.078) * 0.35, 0.62, 1.24))

    # Gentle selective hue saturation / hue nudges only for well-represented hue sectors
    hue_sat: Dict[str, float] = {}
    hue_shift: Dict[str, float] = {}
    if not is_mono:
        for hname, hdata in agg["hue_sectors"].items():
            if hdata["pixel_fraction"] >= 0.025:
                # Relative chroma strength vs image average
                rel = hdata["mean_chroma"] / max(agg["p90_chroma"], 0.05)
                hs_val = float(np.clip(0.85 + 0.30 * rel, 0.78, 1.18))
                if abs(hs_val - 1.0) > 0.03:
                    hue_sat[hname] = hs_val
                shift_est = float(np.clip(hdata["mean_hue_offset_deg"] * 0.25, -8.0, 8.0))
                if abs(shift_est) > 1.5:
                    hue_shift[hname] = shift_est

    look = LookSpec(
        name=name,
        slug=slug,
        category="reference_match",
        intended_stock_or_look=f"Generalized photographic look extracted from {len(reference_images)} unpaired reference photograph(s)",
        description=(
            "Generalized tonal curve, split-tone balance, and restrained chroma palette derived "
            "from pixel statistics of the reference photograph(s) without raw histogram transfer."
        ),
        mood=(
            "Monochrome tonal interpretation inspired by the reference's contrast and print density."
            if is_mono
            else "Generalized filmic palette reflecting the reference's shadow/highlight tinting, contrast, and saturation restraint."
        ),
        tone=ToneCurveSpec(
            contrast=est_contrast,
            black_lift=est_black_lift,
            shadow_toe=est_shadow_toe,
            highlight_rolloff=est_rolloff,
            white_ceiling=est_white_ceil,
        ),
        selective=SelectiveColorSpec(
            global_saturation=1.0 if is_mono else est_sat,
            hue_shift_deg={} if is_mono else hue_shift,
            hue_saturation={} if is_mono else hue_sat,
            shadow_saturation=0.90,
            midtone_saturation=1.0,
            highlight_saturation=0.86,
        ),
        split_tone=SplitToneSpec(
            shadow_ab=(0.0, 0.0) if is_mono else sh_ab,
            midtone_ab=(0.0, 0.0) if is_mono else mid_ab,
            highlight_ab=(0.0, 0.0) if is_mono else hi_ab,
        ),
        monochrome=MonochromeSpec(
            enabled=is_mono,
            channel_weights=(0.28, 0.60, 0.12),
            toning_strength=0.25 if is_mono else 0.0,
            shadow_tone_ab=sh_ab if is_mono else (0.0, 0.0),
            highlight_tone_ab=hi_ab if is_mono else (0.0, 0.0),
        ),
        spatial=SpatialFilmSpec(
            grain_intensity=0.16,
            grain_size=1.10,
            halation_intensity=0.08,
            halation_radius=2.8,
            bloom=0.04,
            chroma_nr=0.10,
            luma_nr=0.06,
        ),
        processing_assumptions=[
            "Input and output are display-referred sRGB (IEC 61966-2-1, D65, [0.0, 1.0]).",
            "Extracted from unpaired graded reference(s); scene lighting and subject colors are separated conservatively via low-chroma tonal zone medians.",
            "Does NOT apply raw histogram transfer—safe to apply across unrelated lighting and subjects.",
        ],
        research_sources=[f"Numerical pixel analysis of {len(reference_images)} user-supplied reference photograph(s)."],
        approximation_confidence=(
            "low-medium (unpaired reference only; lighting/subject/grade ambiguity exists and cannot prove exact film reproduction)"
        ),
        known_limitations=list(agg.get("ambiguity_notes", [])) + [
            "Statistical consistency with an unpaired reference is an editorial guide, NOT calibration proof of exact film emulation."
        ],
    )

    # Bounded iterative refinement: refine tone & tint so neutral test photos/chart move cleanly
    # toward the target tonal/split-tone statistics without introducing LUT discontinuities.
    return iterative_evaluate_and_refine(
        look,
        target_stats=agg,
        validation_images=validation_images,
        max_iterations=max_rounds,
    )


# ---------------------------------------------------------------------------
# 3. General Bounded Iterative Evaluation & Refinement Loop
# ---------------------------------------------------------------------------

def iterative_evaluate_and_refine(
    initial_look: LookSpec,
    *,
    target_stats: Optional[Dict[str, Any]] = None,
    validation_images: Optional[List[np.ndarray]] = None,
    max_iterations: int = 3,
) -> OptimizationResult:
    """Evaluate a candidate LookSpec across LUT lattice + charts/photos and refine if measurable gain exists.

    Checks:
    - LUT health (monotonic neutral ramp, zero out-of-gamut excursions, smooth gradients/curvature).
    - If `target_stats` is provided (unpaired reference), gently aligns tone floor/ceiling/contrast
      and split-tone consistency on validation images without harming smoothness.
    - Always retains the best validated candidate across bounded iterations.
    """
    best_look = initial_look.clone()
    best_obj = float("inf")
    best_iter = 0
    history: List[IterationRecord] = []
    warnings: List[str] = []

    cand = initial_look.clone()

    for it in range(1, max(1, max_iterations) + 1):
        lut17 = CubeLUT(table=sample_lut3d(cand, 17), title=cand.name)
        health = inspect_lut(lut17)

        # Compute objective: smoothness/health + optional unpaired consistency distance
        smooth_cost = (
            max(0.0, health["max_local_slope_ratio"] - 2.6) * 2.0
            + max(0.0, health["max_second_diff"] - 0.08) * 15.0
            + (0.0 if health["monotonic_neutral_luma"] else 5.0)
            + (health["out_of_gamut_low_count"] + health["out_of_gamut_high_count"]) * 0.05
        )

        stat_cost = 0.0
        val_summaries: List[Dict[str, Any]] = []
        if validation_images:
            for vi, vimg in enumerate(validation_images):
                graded = apply_look(vimg, cand)
                val_summaries.append(analyze_image(graded, label=f"val_{vi+1}"))

        if target_stats is not None and val_summaries:
            med_bf = float(np.median([v["black_floor_p1"] for v in val_summaries]))
            med_wc = float(np.median([v["white_ceiling_p99"] for v in val_summaries]))
            med_iqr = float(np.median([v["midtone_iqr_p75_p25"] for v in val_summaries]))
            med_c = float(np.median([v["mean_chroma"] for v in val_summaries]))
            stat_cost = (
                abs(med_bf - target_stats["black_floor_p1"]) * 6.0
                + abs(med_wc - target_stats["white_ceiling_p99"]) * 6.0
                + abs(med_iqr - target_stats["midtone_iqr_p75_p25"]) * 4.0
                + abs(med_c - target_stats["mean_chroma"]) * 5.0
            )

        obj = float(smooth_cost + stat_cost)
        note_parts = []
        if health["healthy"]:
            note_parts.append("LUT lattice smooth and monotonic")
        else:
            note_parts.append("; ".join(health["warnings"]))
        if target_stats is not None and val_summaries:
            note_parts.append(f"unpaired consistency cost={stat_cost:.3f}")

        history.append(
            IterationRecord(
                iteration=it,
                objective=obj,
                mean_delta_e00=None,
                p95_delta_e00=None,
                luminance_rmse=None,
                lut_healthy=health["healthy"],
                max_local_slope=health["max_local_slope_ratio"],
                max_second_diff=health["max_second_diff"],
                notes=" | ".join(note_parts),
            )
        )

        if obj < best_obj - 1e-6:
            best_obj = obj
            best_look = cand.clone()
            best_iter = it

        # Stop if healthy and either no statistical target or statistical cost is already small
        if health["healthy"] and (target_stats is None or stat_cost < 0.35):
            break

        # Otherwise propose a disciplined bounded refinement step for the next iteration
        next_cand = cand.clone()
        if not health["healthy"]:
            # Damp excessive local slope / contrast / extreme saturation to eliminate banding risk
            if health["max_local_slope_ratio"] > 3.5:
                next_cand.tone.contrast = 1.0 + (next_cand.tone.contrast - 1.0) * 0.85
                next_cand.selective.global_saturation = 1.0 + (next_cand.selective.global_saturation - 1.0) * 0.85
            if health["max_second_diff"] > 0.12:
                next_cand.gamut_knee = min(0.06, next_cand.gamut_knee + 0.015)
        elif target_stats is not None and val_summaries:
            med_bf = float(np.median([v["black_floor_p1"] for v in val_summaries]))
            med_wc = float(np.median([v["white_ceiling_p99"] for v in val_summaries]))
            med_iqr = float(np.median([v["midtone_iqr_p75_p25"] for v in val_summaries]))
            med_c = float(np.median([v["mean_chroma"] for v in val_summaries]))

            # Gentle damped corrective nudges (never aggressive histogram forcing)
            bf_err = target_stats["black_floor_p1"] - med_bf
            next_cand.tone.black_lift = float(np.clip(next_cand.tone.black_lift + 0.35 * bf_err, 0.0, 0.08))
            wc_err = target_stats["white_ceiling_p99"] - med_wc
            next_cand.tone.white_ceiling = float(np.clip(next_cand.tone.white_ceiling + 0.35 * wc_err, 0.90, 1.0))
            iqr_err = target_stats["midtone_iqr_p75_p25"] - med_iqr
            next_cand.tone.contrast = float(np.clip(next_cand.tone.contrast + 0.45 * iqr_err, 0.80, 1.38))
            if not next_cand.monochrome.enabled:
                c_ratio = target_stats["mean_chroma"] / max(med_c, 0.02)
                c_step = float(np.clip(1.0 + 0.30 * (c_ratio - 1.0), 0.88, 1.12))
                next_cand.selective.global_saturation = float(
                    np.clip(next_cand.selective.global_saturation * c_step, 0.55, 1.35)
                )
        cand = next_cand

    final_lut17 = CubeLUT(table=sample_lut3d(best_look, 17), title=best_look.name)
    final_health = inspect_lut(final_lut17)
    if not final_health["healthy"]:
        warnings.extend(final_health["warnings"])

    return OptimizationResult(
        best_look=best_look,
        best_iteration=best_iter,
        iterations=history,
        metrics={
            "lut_17_health": final_health,
            "target_reference_summary": target_stats,
        },
        warnings=warnings,
    )
