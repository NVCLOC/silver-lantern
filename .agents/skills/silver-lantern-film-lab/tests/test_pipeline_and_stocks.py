"""Tests for continuous pipeline multi-resolution consistency, stock catalog, NL looks, and refinement."""

from __future__ import annotations

import sys
from pathlib import Path
import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))

from film_lab.pipeline import LookSpec, apply_look, sample_lut3d
from film_lab.lut_io import CubeLUT, apply_lut_tetrahedral, inspect_lut
from film_lab.stocks import list_stocks, get_stock_look, look_from_description, refine_look_nl


def test_keywords_match_word_starts_not_substrings():
    base = get_stock_look("portra-400")
    _, changes = refine_look_nl(base, "more textured")      # "red" is inside "textured"
    assert not any("red saturation" in c for c in changes), changes
    _, changes = refine_look_nl(base, "more reds")
    assert any("red saturation" in c for c in changes), changes
from film_lab.versioning import next_version_dir, export_look_bundle, load_latest_look, diff_look_specs


def test_multi_resolution_consistency_from_same_continuous_transform():
    """17^3, 33^3, and 65^3 LUTs sampled from the same LookSpec converge monotonically to continuous apply_look."""
    look = get_stock_look("portra-400")
    rng = np.random.default_rng(17)
    pts = rng.uniform(0.0, 1.0, size=(1500, 3))
    exact = apply_look(pts, look)

    errs = {}
    for n in (17, 33, 65):
        lut = CubeLUT(table=sample_lut3d(look, n), title=f"Portra {n}")
        approx = apply_lut_tetrahedral(pts, lut)
        errs[n] = float(np.sqrt(np.mean((approx - exact) ** 2)))

    assert errs[65] < errs[33] < errs[17]
    assert errs[33] < 0.0025
    assert errs[65] < 0.0008


def test_all_builtin_stocks_are_healthy_and_distinct():
    stocks = list_stocks()
    assert len(stocks) >= 8
    for slug in stocks:
        look = get_stock_look(slug)
        lut17 = CubeLUT(table=sample_lut3d(look, 17), title=look.name)
        health = inspect_lut(lut17)
        assert health["is_finite"] is True
        assert health["out_of_gamut_low_count"] == 0
        assert health["out_of_gamut_high_count"] == 0
        assert health["monotonic_neutral_luma"] is True, f"{slug} neutral ramp not monotonic"

    # Tri-X 400 is monochrome (low chroma across all colors)
    trix = get_stock_look("trix-400")
    saturated = np.array([[0.9, 0.1, 0.1], [0.1, 0.85, 0.1], [0.1, 0.2, 0.9]])
    trix_out = apply_look(saturated, trix)
    assert float(np.max(np.ptp(trix_out, axis=-1))) < 0.04  # near-neutral with gentle silver toning

    # CineStill 800T separates spatial halation cleanly into SpatialFilmSpec
    cs = get_stock_look("cinestill-800t")
    assert cs.spatial.halation_intensity >= 0.35
    assert cs.recommended_wb_kelvin <= 3800


@pytest.mark.parametrize(
    "prompt",
    [
        "Warm nostalgic summer film",
        "Cold, desaturated industrial photography",
        "Muted greens, warm highlights and soft shadows",
        "High-contrast vintage black-and-white",
        "Cinematic tungsten-balanced night photography",
        "Subtle faded 1970s color prints",
    ],
)
def test_natural_language_look_archetypes(prompt: str):
    look = look_from_description(prompt)
    lut17 = CubeLUT(table=sample_lut3d(look, 17), title=look.name)
    health = inspect_lut(lut17)
    assert health["monotonic_neutral_luma"] is True
    assert health["out_of_gamut_low_count"] == 0
    assert health["out_of_gamut_high_count"] == 0
    assert health["identity_rms_diff"] > 0.01  # Actually produces a meaningful look

    if "black-and-white" in prompt:
        assert look.monochrome.enabled is True
    if "Muted greens" in prompt:
        assert look.selective.hue_saturation.get("green", 1.0) < 0.85


def test_shadow_only_refinement_preserves_highlights_and_versions(tmp_path: Path):
    """Refining 'make the shadows cooler without affecting the highlights' isolates shadow tint and keeps v1 intact."""
    v1_look = get_stock_look("portra-400")
    v1_dir, v1_num = next_version_dir(tmp_path, v1_look.slug)
    v1_look.version = v1_num
    export_look_bundle(v1_look, v1_dir, resolutions=(17,), export_sl3d_sizes=(17,))

    loaded_v1, _ = load_latest_look(tmp_path / v1_look.slug)
    v2_look, changes = refine_look_nl(loaded_v1, "make the shadows cooler without affecting the highlights")
    assert v2_look.version == 2
    assert v2_look.parent_version == 1
    assert len(changes) >= 1

    # Measure neutral shadow (0.14) vs bright highlight (0.88)
    shadow_pt = np.array([[0.14, 0.14, 0.14]])
    hi_pt = np.array([[0.88, 0.88, 0.88]])

    sh_v1 = apply_look(shadow_pt, loaded_v1)[0]
    sh_v2 = apply_look(shadow_pt, v2_look)[0]
    hi_v1 = apply_look(hi_pt, loaded_v1)[0]
    hi_v2 = apply_look(hi_pt, v2_look)[0]

    # Shadows should become measurably bluer (B - R increases)
    assert (sh_v2[2] - sh_v2[0]) > (sh_v1[2] - sh_v1[0]) + 0.008
    # Highlights must remain virtually unchanged
    assert float(np.max(np.abs(hi_v2 - hi_v1))) < 0.003

    v2_dir, v2_num = next_version_dir(tmp_path, v2_look.slug)
    v2_look.version = v2_num
    export_look_bundle(v2_look, v2_dir, resolutions=(17,), export_sl3d_sizes=(17,), previous_look=loaded_v1)

    # Both v1 and v2 remain preserved on disk
    assert (v1_dir / "metadata.json").is_file()
    assert (v2_dir / "metadata.json").is_file()
    diffs = diff_look_specs(loaded_v1, v2_look)
    assert "split_tone.shadow_ab" in diffs
