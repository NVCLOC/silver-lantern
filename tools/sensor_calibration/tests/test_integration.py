"""Integration test against genuine EOS 30D CR2 frames.

The test is skipped when no authorized dataset is supplied.  Set
``SL_CALIB_DATASET`` to the dataset directory (for example
``artifacts/fixtures/canonraw``).  It never copies, modifies or commits a frame.
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from tools.sensor_calibration.cr2 import parse_cr2_metadata
from tools.sensor_calibration.native import decode_raw
from tools.sensor_calibration.profile import sha256_file


def _dataset_root() -> Path | None:
    env = os.environ.get("SL_CALIB_DATASET")
    if env:
        path = Path(env)
        return path if path.is_dir() else None
    repo = Path(__file__).resolve().parents[3]
    candidate = repo / "artifacts" / "fixtures" / "canonraw"
    return candidate if candidate.is_dir() else None


DATASET = _dataset_root()


@unittest.skipIf(DATASET is None, "no SL_CALIB_DATASET / artifacts/fixtures/canonraw dataset")
class GenuineFrameTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.files = sorted(DATASET.rglob("*.CR2")) if DATASET else []
        if not cls.files:
            raise unittest.SkipTest(f"no CR2 files under {DATASET}")

    def test_metadata_and_native_decode_on_genuine_frames(self) -> None:
        models = set()
        isos = set()
        for path in self.files:
            meta = parse_cr2_metadata(path)
            models.add(meta.model)
            isos.add(meta.iso)
            self.assertEqual(meta.model, "Canon EOS 30D")
            self.assertEqual(meta.frame_width, 3596)
            self.assertEqual(meta.frame_height, 2360)
            self.assertEqual(meta.bits_per_sample, 12)
            self.assertEqual((meta.crop_left, meta.crop_top), (84, 19))
            self.assertEqual((meta.crop_width, meta.crop_height), (3504, 2336))
            decoded = decode_raw(path)
            self.assertEqual(decoded.samples.shape, (2360, 3596))
            self.assertEqual(decoded.slices, [1, 1798, 1798])
            if decoded.backend == "engine":
                self.assertTrue(decoded.reconstructed_slices)
            self.assertGreater(int(decoded.samples.max()), 1000)
        self.assertEqual(models, {"Canon EOS 30D"})
        self.assertIn(100, isos)
        self.assertIn(1600, isos)

    def test_native_and_dcraw_agree_when_both_exist(self) -> None:
        if shutil.which("dcraw") is None:
            self.skipTest("dcraw not installed")
        # Use the smallest fixture to keep the test quick.
        path = min(self.files, key=lambda p: p.stat().st_size)
        native = decode_raw(path, prefer="engine", allow_build=True)
        dcraw = decode_raw(path, prefer="dcraw", allow_build=False)
        self.assertEqual(native.samples.shape, dcraw.samples.shape)
        # Two independent decoders must reconstruct identical sensor values.
        self.assertTrue((native.samples == dcraw.samples).all())

    def test_cli_is_deterministic_and_does_not_touch_sources(self) -> None:
        before = {path: sha256_file(path) for path in self.files}
        repo = Path(__file__).resolve().parents[3]
        with tempfile.TemporaryDirectory() as td:
            out1 = Path(td) / "one"
            out2 = Path(td) / "two"
            cmd = [
                sys.executable,
                "-m",
                "tools.sensor_calibration",
                "calibrate",
                "--dataset-root",
                str(DATASET),
                "--output",
            ]
            for out in (out1, out2):
                proc = subprocess.run(
                    cmd + [str(out)],
                    cwd=str(repo),
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                )
                self.assertEqual(proc.returncode, 0, proc.stderr)
            for name in ("profile.json", "comparison.json", "report.md", "defects.csv", "per_frame.json"):
                self.assertEqual((out1 / name).read_bytes(), (out2 / name).read_bytes(), name)
            profile = json.loads((out1 / "profile.json").read_text())
            self.assertEqual(profile["schema"], "silver-lantern.sensor-calibration/1")
            self.assertEqual(profile["provenance"]["evidence_tag"], "[HOST]")
            self.assertIn("dark-frames", {item["id"] for item in profile["required_captures"]})
            # The report must carry aggregate numbers, not image payloads.
            self.assertLess((out1 / "report.md").stat().st_size, 200_000)
        after = {path: sha256_file(path) for path in self.files}
        self.assertEqual(before, after, "source CR2 frames were modified")


if __name__ == "__main__":
    unittest.main()
