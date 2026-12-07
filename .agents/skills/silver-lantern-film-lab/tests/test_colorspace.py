"""Tests for color-space conversions, CIEDE2000 reference pairs, gamut mapping, and transfer guards."""

from __future__ import annotations

import sys
from pathlib import Path
import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))

from film_lab.colorspace import (
    ColorSpaceSpec,
    SRGB_SPEC,
    LINEAR_SRGB_SPEC,
    srgb_to_linear,
    linear_to_srgb,
    srgb_to_lab,
    lab_to_srgb,
    linear_srgb_to_oklab,
    oklab_to_linear_srgb,
    srgb_to_oklch,
    oklch_to_srgb,
    delta_e_ciede2000,
    smooth_gamut_map_linear,
    validate_color_space_compatibility,
)


def test_srgb_linear_roundtrip_and_endpoints():
    vals = np.linspace(0.0, 1.0, 257)
    lin = srgb_to_linear(vals)
    rec = linear_to_srgb(lin)
    assert np.max(np.abs(rec - vals)) < 1e-12
    assert lin[0] == 0.0 and lin[-1] == pytest.approx(1.0, abs=1e-12)
    # IEC 61966-2-1 continuity check near 0.04045
    assert srgb_to_linear(np.array([0.04045]))[0] == pytest.approx(0.04045 / 12.92, abs=1e-5)


def test_lab_and_oklab_roundtrips():
    rng = np.random.default_rng(7)
    rgb = rng.uniform(0.0, 1.0, size=(500, 3))
    rec_lab = lab_to_srgb(srgb_to_lab(rgb))
    assert np.max(np.abs(rec_lab - rgb)) < 1e-6

    lin = srgb_to_linear(rgb)
    rec_ok = oklab_to_linear_srgb(linear_srgb_to_oklab(lin))
    assert np.max(np.abs(rec_ok - lin)) < 1e-6

    rec_lch = oklch_to_srgb(srgb_to_oklch(rgb))
    assert np.max(np.abs(rec_lch - rgb)) < 1e-6


def test_ciede2000_sharma_wu_dalal_2005_reference_pairs():
    """Verify CIEDE2000 against published reference pairs (Sharma, Wu, Dalal 2005 Table 1)."""
    pairs = [
        ((50.0, 2.6772, -79.7751), (50.0, 0.0, -82.7485), 2.0425),
        ((50.0, 3.1571, -77.2803), (50.0, 0.0, -82.7485), 2.8615),
        ((50.0, 2.8361, -74.0200), (50.0, 0.0, -82.7485), 3.4412),
        ((50.0, -1.3802, -84.2814), (50.0, 0.0, -82.7485), 1.0000),
        ((50.0, -1.1848, -84.8006), (50.0, 0.0, -82.7485), 1.0000),
        ((50.0, 0.0, 0.0), (50.0, 0.0, 0.0), 0.0000),
    ]
    for lab1, lab2, expected in pairs:
        de = float(delta_e_ciede2000(np.array(lab1), np.array(lab2)))
        assert de == pytest.approx(expected, abs=1e-4)


def test_smooth_gamut_mapping_bounds_and_continuity():
    # Sweep chroma continuously across the sRGB gamut boundary at mid-luminance
    t = np.linspace(0.0, 2.5, 200)
    base = np.array([0.4, 0.4, 0.4])
    direction = np.array([0.5, -0.25, -0.25])
    pts = base[None, :] + t[:, None] * direction[None, :]
    mapped = smooth_gamut_map_linear(pts, preserve_hue=True, knee=0.03)

    assert np.all(mapped >= 0.0) and np.all(mapped <= 1.0)
    # Check smooth first differences (no abrupt jump at the boundary)
    diffs = np.linalg.norm(np.diff(mapped, axis=0), axis=-1)
    assert float(np.max(diffs)) < 0.03


def test_cinema_log_srgb_mismatch_negative_control():
    logc = ColorSpaceSpec(
        name="ARRI LogC3",
        primaries="ARRI Wide Gamut 3",
        transfer="LogC3 EI800",
        is_log_encoded=True,
        is_scene_referred=True,
    )
    # Compatible pair succeeds
    validate_color_space_compatibility(SRGB_SPEC, SRGB_SPEC)
    # Negative controls: log LUT on sRGB image MUST raise
    with pytest.raises(ValueError, match="Color space transfer mismatch"):
        validate_color_space_compatibility(logc, SRGB_SPEC)
    with pytest.raises(ValueError, match="Color space transfer mismatch"):
        validate_color_space_compatibility("S-Log3 / S-Gamut3.Cine", "sRGB")
    with pytest.raises(ValueError, match="Transfer function mismatch"):
        validate_color_space_compatibility(LINEAR_SRGB_SPEC, SRGB_SPEC)
