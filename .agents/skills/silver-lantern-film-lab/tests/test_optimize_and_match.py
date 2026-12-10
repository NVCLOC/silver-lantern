"""Tests for paired before/after optimization, unpaired reference generalization, and negative controls."""

from __future__ import annotations

import sys
from pathlib import Path
import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))

from film_lab.charts import generate_stress_sweep_image, generate_colorchecker_image
from film_lab.pipeline import LookSpec, ToneCurveSpec, SelectiveColorSpec, SplitToneSpec, apply_look
from film_lab.optimize import fit_paired_look, fit_unpaired_reference_look, iterative_evaluate_and_refine
from film_lab.analyze import evaluate_paired_images


def _make_rich_test_scene(h: int = 120, w: int = 160) -> np.ndarray:
    """Combine continuous hue/neutral/skin gradients for broad color-space coverage."""
    sweep = generate_stress_sweep_image(width=w, height=h).astype(np.float64) / 255.0
    return sweep


def test_paired_optimization_recovers_ground_truth_with_clipping_and_spatial_edit():
    """Fit a LookSpec from a paired before/after scene containing clipped corners and a localized vignette."""
    orig = _make_rich_test_scene(120, 160)

    # Known target photographic grade
    gt_look = LookSpec(
        name="Ground Truth Grade",
        slug="gt",
        wb_gains=(1.05, 1.0, 0.94),
        tone=ToneCurveSpec(
            exposure_ev=0.10,
            contrast=1.10,
            black_lift=0.022,
            shadow_toe=0.12,
            highlight_rolloff=0.55,
            white_ceiling=0.975,
        ),
        selective=SelectiveColorSpec(
            global_saturation=0.92,
            hue_saturation={"green": 0.72},
        ),
        split_tone=SplitToneSpec(
            shadow_ab=(-0.008, -0.010),
            highlight_ab=(0.004, 0.010),
        ),
    )

    graded_clean = apply_look(orig, gt_look)

    # Add realistic imperfections: a clipped white specular patch + small localized darkened corner
    graded_noisy = graded_clean.copy()
    graded_noisy[:8, :8, :] = 1.0               # hard specular clip
    graded_noisy[-10:, -10:, :] *= 0.45         # localized spatial burn/vignette outlier

    res = fit_paired_look(
        orig,
        graded_noisy,
        name="Recovered Grade",
        slug="recovered",
        max_rounds=2,
        max_samples=1400,
    )
    assert res.best_iteration >= 1
    assert len(res.iterations) <= 2

    # Evaluate recovered look against the CLEAN ground-truth grade (unseen outlier-free target)
    pred_clean = apply_look(orig, res.best_look)
    clean_metrics = evaluate_paired_images(pred_clean, graded_clean)
    assert clean_metrics["mean_delta_e00"] < 2.5, f"Mean dE00 too high: {clean_metrics['mean_delta_e00']}"
    assert clean_metrics["ssim_luma"] > 0.98


def test_paired_misaligned_negative_control():
    """Negative control: spatially scrambled after-image triggers low registration correlation warning."""
    orig = generate_colorchecker_image(patch_size=24, gutter=4).astype(np.float64) / 255.0
    # Rotate/flip so spatial registration is genuinely broken
    scrambled = np.flip(orig, axis=(0, 1)).copy()
    res = fit_paired_look(orig, scrambled, max_rounds=1, max_samples=600)
    assert res.metrics["registration"]["edge_registration_correlation"] < 0.70
    assert any("Low edge correlation" in w for w in res.warnings)


def test_paired_fit_accepts_after_image_at_another_resolution():
    """Regression: a same-aspect after-image at another size is resized for evaluation, not rejected."""
    orig = _make_rich_test_scene(60, 80)
    graded = apply_look(orig, LookSpec(name="g", slug="g", tone=ToneCurveSpec(contrast=1.10)))
    graded_2x = np.repeat(np.repeat(graded, 2, axis=0), 2, axis=1)
    res = fit_paired_look(orig, graded_2x, max_rounds=1, max_samples=400)
    assert res.metrics["mean_delta_e00"] < 5.0


def test_unpaired_reference_generalizes_without_naive_histogram_transfer():
    """Unpaired fitting extracts bounded look traits without turning unrelated photos monochromatic blue."""
    # Reference photo dominated by blue sky (subject bias) with soft matte blacks
    rng = np.random.default_rng(42)
    ref = np.zeros((100, 120, 3), dtype=np.float64)
    ref[:, :, 0] = rng.uniform(0.18, 0.35, size=(100, 120))
    ref[:, :, 1] = rng.uniform(0.32, 0.55, size=(100, 120))
    ref[:, :, 2] = rng.uniform(0.62, 0.88, size=(100, 120))
    # Add a small dark neutral foreground strip
    ref[80:, :, :] = 0.08

    # Unrelated neutral+warm validation scene
    val = _make_rich_test_scene(80, 100)
    res = fit_unpaired_reference_look([ref], validation_images=[val], max_rounds=2)

    # Must explicitly disclose unpaired ambiguity in known_limitations
    assert any("unpaired" in lim.lower() or "single graded reference" in lim.lower() for lim in res.best_look.known_limitations)
    assert "low-medium" in res.best_look.approximation_confidence

    # Applying the generalized look to a pure red patch must KEEP red dominant (proving no naive histogram transfer!)
    red_patch = np.array([[0.82, 0.18, 0.16]])
    out_red = apply_look(red_patch, res.best_look)[0]
    assert out_red[0] > out_red[2] + 0.35, f"Histogram leakage detected: red mapped to {out_red}"
