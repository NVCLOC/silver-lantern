"""Unit tests for the sensor metrics, using synthetic mosaics only."""

from __future__ import annotations

import unittest

import numpy as np

from tools.sensor_calibration.analysis import (
    analyze_frame,
    defect_scan,
    detect_masked_borders,
    measure_black_level,
    measure_cfa,
    measure_clipping,
    measure_fpn_banding,
)


class FakeMeta:
    def __init__(self, width: int, height: int, *, crop_top: int = 0, iso: int = 100):
        self.model = "Canon EOS 30D"
        self.make = "Canon"
        self.iso = iso
        self.orientation = 1
        self.crop_left = 0
        self.crop_top = crop_top
        self.crop_width = width
        self.crop_height = height - crop_top
        self.bits_per_sample = 12
        self.ljpeg_height = height
        self.frame_width = width
        self.wb_rggb = [2208, 1024, 1024, 1502]
        self._width = width
        self._height = height

    def as_dict(self):
        return {
            "file": "synthetic.CR2",
            "model": self.model,
            "make": self.make,
            "iso": self.iso,
            "orientation": self.orientation,
            "crop": {
                "left": self.crop_left,
                "top": self.crop_top,
                "width": self.crop_width,
                "height": self.crop_height,
            },
            "raw": {"bits_per_sample": self.bits_per_sample},
            "sensor_width": self._width,
            "sensor_height": self._height,
        }


def make_raw(
    height: int = 160,
    width: int = 200,
    *,
    black: int = 128,
    top_black: int = 6,
    content: int = 1000,
    noise: float = 1.5,
    seed: int = 7,
    hot: tuple[int, int] | None = (26, 20),
    dead: tuple[int, int] | None = (44, 40),
) -> np.ndarray:
    rng = np.random.default_rng(seed)
    raw = np.full((height, width), float(content), dtype=np.float64)
    # A gentle gradient keeps the mosaic non-degenerate without creating edges.
    raw += np.linspace(0, 20, width)[None, :]
    raw += rng.normal(0, 1.0, size=raw.shape)
    if top_black:
        raw[:top_black, :] = black + rng.normal(0, noise, size=(top_black, width))
    if hot is not None:
        raw[hot] = 4000
    if dead is not None:
        raw[dead] = black
    return np.clip(np.rint(raw), 0, 4095).astype(np.uint16)


class MetricTests(unittest.TestCase):
    def test_masked_border_detection_and_negative_control(self) -> None:
        with_black = make_raw()
        borders = detect_masked_borders(with_black)
        self.assertGreaterEqual(borders["rows_top"], 5)
        self.assertEqual(borders["cols_left"], 0)

        no_black = make_raw(top_black=0)
        clean = detect_masked_borders(no_black)
        # Control: the same bright frame without masked rows must not invent one.
        self.assertEqual(clean["rows_top"], 0)

    def test_black_level_and_read_noise_are_measured(self) -> None:
        raw = make_raw()
        borders = detect_masked_borders(raw)
        black = measure_black_level(raw, borders)
        self.assertEqual(black["status"], "measured")
        self.assertAlmostEqual(black["median_dn"], 128, delta=2)
        self.assertGreater(black["read_noise_estimate_dn"] or 0, 0.5)
        self.assertIn("R", black["per_channel"])

    def test_masked_columns_are_a_measurement_too(self) -> None:
        raw = make_raw(top_black=0)
        raw[:, :6] = 128 + np.random.default_rng(3).normal(0, 1.5, size=(raw.shape[0], 6))
        black = measure_black_level(raw, detect_masked_borders(raw))
        self.assertEqual(black["source"], "masked columns")
        self.assertEqual(black["status"], "measured")

    def test_black_level_negative_control_is_estimated(self) -> None:
        raw = make_raw(top_black=0)
        borders = detect_masked_borders(raw)
        black = measure_black_level(raw, borders)
        # Control: no masked region must not yield a measured black level.
        self.assertEqual(black["status"], "estimated")
        self.assertIsNone(black["read_noise_estimate_dn"])

    def test_cfa_is_reported_as_an_estimate(self) -> None:
        raw = make_raw()
        cfa = measure_cfa(raw, {"left": 0, "top": 6, "width": raw.shape[1], "height": raw.shape[0] - 6})
        self.assertEqual(cfa["pattern"], "RGGB")
        self.assertEqual(cfa["status"], "estimated")
        self.assertIn("green_branch_imbalance", cfa)

    def test_clip_plateau_detected_and_control(self) -> None:
        clipped = make_raw()
        clipped[10:30, 10:40] = 4095
        result = measure_clipping(clipped)
        self.assertTrue(result["hard_plateau"])
        self.assertEqual(result["observed_clip_dn"], 4095)

        control = measure_clipping(make_raw())
        self.assertFalse(control["hard_plateau"])
        self.assertIsNone(control["observed_clip_dn"])

    def test_defect_scan_finds_injected_hot_and_dead_pixels(self) -> None:
        raw = make_raw(hot=(26, 20), dead=(44, 40))
        result = defect_scan(raw, None, 128, 1.5)
        hot = {(p[0], p[1]) for p in result["hot_points"]}
        dead = {(p[0], p[1]) for p in result["dead_points"]}
        self.assertIn((20, 26), hot)
        self.assertIn((40, 44), dead)

    def test_defect_scan_clean_control(self) -> None:
        raw = make_raw(hot=None, dead=None)
        result = defect_scan(raw, None, 128, 1.5)
        hot = {(p[0], p[1]) for p in result["hot_points"]}
        dead = {(p[0], p[1]) for p in result["dead_points"]}
        self.assertNotIn((20, 26), hot)
        self.assertNotIn((40, 44), dead)
        self.assertLess(result["hot_count"], 20)

    def test_column_fpn_increases_with_injected_offsets(self) -> None:
        base = make_raw(hot=None, dead=None, content=900)
        crop = {"left": 0, "top": 6, "width": base.shape[1], "height": base.shape[0] - 6}
        clean = measure_fpn_banding(base, crop)

        offsets = np.zeros(base.shape[1], dtype=np.float64)
        offsets[::9] = 18.0
        offsets[1::13] = -14.0
        dirty = base.astype(np.float64) + offsets[None, :]
        dirty = np.clip(np.rint(dirty), 0, 4095).astype(np.uint16)
        noisy = measure_fpn_banding(dirty, crop)
        self.assertGreater(
            noisy["scene_column_profile_sigma_dn"],
            (clean["scene_column_profile_sigma_dn"] or 0) * 1.2,
        )

    def test_analyze_frame_record_shape(self) -> None:
        raw = make_raw()
        meta = FakeMeta(raw.shape[1], raw.shape[0], crop_top=6, iso=400)
        record = analyze_frame(meta, raw, backend="test", backend_version="1", source_sha256="a" * 64)
        self.assertEqual(record["decoded"]["width"], raw.shape[1])
        self.assertEqual(record["white_level"]["bit_depth"], 12)
        self.assertIn("active_area", record)
        self.assertIn("defects", record)


if __name__ == "__main__":
    unittest.main()
