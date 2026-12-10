"""Unit tests for profile aggregation, deterministic outputs and reports."""

from __future__ import annotations

import contextlib
import io
import json
import tempfile
import unittest
from pathlib import Path

from tools.sensor_calibration import SCHEMA
from tools.sensor_calibration.analysis import analyze_frame
from tools.sensor_calibration.profile import (
    _white_level_summary,
    aggregate_defects,
    build_comparison,
    build_profile,
    render_report,
    scan_dataset,
    write_outputs,
)

from .test_analysis import FakeMeta, make_raw


def _frame(iso: int, seed: int, hot=(26, 20)):
    raw = make_raw(seed=seed, hot=hot, dead=(44, 40))
    meta = FakeMeta(raw.shape[1], raw.shape[0], crop_top=6, iso=iso)
    return analyze_frame(meta, raw, backend="test", backend_version="1", source_sha256=f"{seed:064x}")


class ProfileTests(unittest.TestCase):
    def test_aggregate_defects_requires_cross_frame_consistency(self) -> None:
        frames = [
            {"defects": {"hot_points": [[10, 20, 100]], "dead_points": []}},
            {"defects": {"hot_points": [[10, 20, 90]], "dead_points": []}},
        ]
        agg = aggregate_defects(frames)
        self.assertEqual(agg["candidate_count"], 1)
        self.assertEqual(agg["points"][0]["x"], 10)
        self.assertEqual(agg["points"][0]["frames"], 2)

        # Control: a point seen in only one of two frames is not a candidate.
        frames[1]["defects"]["hot_points"] = [[11, 21, 90]]
        control = aggregate_defects(frames)
        self.assertEqual(control["candidate_count"], 0)

    def test_white_level_stable_plateaus_become_measured(self) -> None:
        frames = [
            {"metadata": {"raw": {"bits_per_sample": 12}}, "white_level": {"observed_clip_dn": 4095}},
            {"metadata": {"raw": {"bits_per_sample": 12}}, "white_level": {"observed_clip_dn": 4095}},
        ]
        result = _white_level_summary(frames)
        self.assertEqual(result["sensor_white_level_dn"], 4095)
        self.assertTrue(result["clip_plateaus_stable"])

        frames[1]["white_level"]["observed_clip_dn"] = 3000
        control = _white_level_summary(frames)
        self.assertFalse(control["clip_plateaus_stable"])
        self.assertEqual(control["sensor_white_level_dn"], 4095)
        self.assertIn("estimated", control["status"])

    def test_black_level_status_follows_the_frames(self) -> None:
        frames = [_frame(100, 1), _frame(1600, 2)]
        status = build_profile(frames, {})["measurements"]["black_level"]["status"]
        self.assertEqual(status, "measured from masked rows")
        raw = make_raw(seed=3, top_black=0)           # control: no masked region at all
        frames.append(analyze_frame(FakeMeta(raw.shape[1], raw.shape[0], iso=400), raw,
                                    backend="test", backend_version="1", source_sha256="0" * 64))
        status = build_profile(frames, {})["measurements"]["black_level"]["status"]
        self.assertTrue(status.startswith("estimated from "), status)

    def test_build_profile_report_and_reproducible_outputs(self) -> None:
        frames = [_frame(100, 1), _frame(1600, 2)]
        dataset = {"roots": ["/explicit/dataset"], "files": [], "skipped": [], "frame_count": 2}
        profile = build_profile(frames, dataset)
        self.assertEqual(profile["schema"], SCHEMA)
        self.assertEqual(profile["camera"]["model"], "Canon EOS 30D")
        ids = {item["id"] for item in profile["required_captures"]}
        self.assertIn("dark-frames", ids)
        self.assertIn("flat-fields", ids)
        self.assertIn("saturation-frames", ids)
        self.assertIn("neutral-cfa-target", ids)
        # The synthetic set has no stable saturation plateau, so white level
        # must not be claimed as measured.
        self.assertIn("estimated", profile["measurements"]["white_level"]["status"])
        self.assertGreaterEqual(profile["measurements"]["defects"]["candidate_count"], 1)

        comparison = build_comparison(profile, frames)
        report = render_report(profile, comparison)
        self.assertIn("Measured vs estimated", report)
        self.assertIn("Required calibration captures", report)
        self.assertIn("No dark-frame or flat-field", report)

        with tempfile.TemporaryDirectory() as td:
            one = Path(td) / "one"
            two = Path(td) / "two"
            write_outputs(one, profile, comparison, report)
            write_outputs(two, profile, comparison, report)
            for name in ("profile.json", "comparison.json", "report.md", "defects.csv"):
                self.assertEqual((one / name).read_bytes(), (two / name).read_bytes(), name)
            loaded = json.loads((one / "profile.json").read_text())
            self.assertEqual(loaded["schema"], SCHEMA)
            self.assertEqual(loaded["provenance"]["evidence_tag"], "[HOST]")

    def test_dataset_camera_filter_is_not_silently_ignored(self) -> None:
        # build_profile records the camera it actually saw; a non-30D model must
        # remain visible in the profile instead of being normalized to 30D.
        frames = [_frame(100, 3)]
        frames[0]["metadata"]["model"] = "Canon EOS 5D"
        profile = build_profile(frames, {"roots": ["/explicit"]})
        self.assertEqual(profile["camera"]["model"], "Canon EOS 5D")


class ScanAndCliTests(unittest.TestCase):
    def test_max_files_zero_scans_nothing(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            (Path(td) / "a.CR2").write_bytes(b"x")
            files, _ = scan_dataset([td], max_files=0)
            self.assertEqual(files, [])
            files, _ = scan_dataset([td], max_files=1)
            self.assertEqual(len(files), 1)

    def test_one_frame_confirms_no_defect(self) -> None:
        self.assertEqual(aggregate_defects([_frame(100, 1)])["candidate_count"], 0)

    def test_cli_reports_a_missing_root_and_a_malformed_cr2(self) -> None:
        from tools.sensor_calibration.cli import main

        with tempfile.TemporaryDirectory() as td:
            data = Path(td) / "data"
            data.mkdir()
            (data / "bad.CR2").write_bytes(b"II*\x00not a cr2")
            args = ["calibrate", "--dataset-root", str(Path(td) / "missing"),
                    "--dataset-root", str(data), "--output", str(Path(td) / "out"), "--strict"]
            err = io.StringIO()
            with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
                rc = main(args)
            self.assertEqual(rc, 2)                       # nothing analyzable, no traceback
            self.assertIn("No EOS 30D frames", err.getvalue())


class StrictSkipReportTests(unittest.TestCase):
    def test_root_skip_is_reported_without_a_file_key(self) -> None:
        # Regression (N-003): --strict raised KeyError when a dataset root was skipped,
        # because scan records carry "root" and analysis records carry "file".
        from tools.sensor_calibration.cli import _report_skipped

        skipped = [{"root": "/missing", "reason": "not a directory"},
                   {"file": "/a.CR2", "reason": "decode: bad"}]
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            _report_skipped(skipped)
        self.assertIn("skipped: /missing: not a directory", err.getvalue())
        self.assertIn("skipped: /a.CR2: decode: bad", err.getvalue())


if __name__ == "__main__":
    unittest.main()
