"""Super-resolution backend integration tests for the desktop bridge.

These tests exercise the real bridge: capability probing, CPU/GPU numerical
agreement at full EOS 30D resolution, explicit-device refusal and the
automatic CPU fallback. A genuine CR2 fixture is required; the suite skips
otherwise, like the other bridge integration tests.

[HOST] evidence only; no camera or photographic claim.
"""

from __future__ import annotations

import math
import os
import struct
import tempfile
import unittest
from pathlib import Path

from desktop.darkroom import paths
from desktop.darkroom.engine import Bridge


def _fixture() -> Path | None:
    env = os.environ.get("SL_TEST_CR2")
    if env and Path(env).is_file():
        return Path(env)
    candidate = paths.repo_root() / "artifacts" / "fixtures" / "canonraw" / "IMG_8676.CR2"
    return candidate if candidate.is_file() else None


def _tiff_rgb(path: Path) -> tuple[int, int, bytes]:
    """Read the bridge's uncompressed single-strip RGB TIFF."""
    data = path.read_bytes()
    if data[:4] != b"II*\x00":
        raise AssertionError("not a little-endian TIFF")
    ifd = struct.unpack("<I", data[4:8])[0]
    n = struct.unpack("<H", data[ifd:ifd + 2])[0]
    tags: dict[int, int] = {}
    for i in range(n):
        off = ifd + 2 + i * 12
        tag, typ, count = struct.unpack("<HHI", data[off:off + 8])
        value = (struct.unpack("<H", data[off + 8:off + 10])[0] if typ == 3 and count == 1
                 else struct.unpack("<I", data[off + 8:off + 12])[0])
        tags[tag] = value
    w, h, strip = tags[256], tags[257], tags[273]
    return w, h, data[strip:strip + w * h * 3]


def _compare(a: bytes, b: bytes) -> tuple[int, float]:
    """-> (worst absolute difference, mean squared error), both in 8-bit codes."""
    if len(a) != len(b):
        raise AssertionError("different image sizes")
    sq = 0
    worst = 0
    for x, y in zip(a, b):
        d = abs(x - y)
        sq += d * d
        if d > worst:
            worst = d
    mse = sq / len(a) if a else 0.0
    return worst, mse


class DevelopArgumentTests(unittest.TestCase):
    def test_super_resolution_backend_flags_are_explicit(self):
        bridge = Bridge()
        args = bridge.develop_args(
            ["a.CR2", "b.CR2"], "out.tif", "tiff", 90, None, "average", 1.0, 1,
            None, fusion="superres", sr_scale="3x", sr_backend="vulkan", sr_gpu=1,
            vram_budget_mb=64, work_root="jobs")
        self.assertIn("--sr-backend", args)
        self.assertEqual(args[args.index("--sr-backend") + 1], "vulkan")
        self.assertEqual(args[args.index("--sr-gpu") + 1], "1")
        self.assertEqual(args[args.index("--vram-budget-mb") + 1], "64")
        self.assertEqual(args[args.index("--allow-3x") + 1], "1")

    def test_cpu_backend_can_be_forced_and_blend_has_no_backend_flags(self):
        bridge = Bridge()
        sr = bridge.develop_args(
            ["a.CR2", "b.CR2"], "out.tif", "tiff", 90, None, "average", 1.0, 1,
            None, fusion="superres", sr_backend="cpu")
        self.assertEqual(sr[sr.index("--sr-backend") + 1], "cpu")
        blend = bridge.develop_args(
            ["a.CR2"], "out.tif", "tiff", 90, None, "single", 1.0, 1, None)
        self.assertNotIn("--sr-backend", blend)


@unittest.skipUnless(_fixture(), "no CR2 fixture (set SL_TEST_CR2)")
class SrGpuIntegrationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        paths.ensure_dirs()
        cls.bridge = Bridge()
        cls.bridge.ensure_built()
        cls.fixture = _fixture()
        cls.tmp = tempfile.TemporaryDirectory()
        cls.root = Path(cls.tmp.name)
        cls.archive = cls.root / "frames.sln"
        cls.bridge.collect(cls.bridge.sln_export_args([cls.fixture] * 2, cls.archive))

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def _develop(self, name: str, backend: str, gpu: int = -1,
                 scale: str = "1.5x", vram: int = 256) -> dict:
        work = self.root / f"jobs-{name}"
        out = self.root / f"{name}.tif"
        args = self.bridge.develop_args(
            [0, 1], out, "tiff", 90, None, "average", 1.0, 1, None,
            fusion="superres", sln=self.archive, sr_scale=scale,
            sr_backend=backend, sr_gpu=gpu, vram_budget_mb=vram, reference=0,
            ram_budget_mb=512, work_root=work)
        result = self.bridge.collect(args)
        num, den = {"1x": (1, 1), "1.5x": (3, 2), "2x": (2, 1), "3x": (3, 1)}[scale]
        self.assertEqual((result["width"], result["height"]),
                         ((result["input_width"] * num + den - 1) // den,
                          (result["input_height"] * num + den - 1) // den))
        return result

    def test_probe_reports_compiled_backend_and_support_reasons(self):
        probe = self.bridge.gpu_probe()
        self.assertTrue(probe["compiled"])
        self.assertIsInstance(probe["devices"], list)
        if probe["available"]:
            for device in probe["devices"]:
                self.assertTrue(device["name"])
                self.assertTrue(device["type"])
                if not device["supported"]:
                    self.assertTrue(device["reason"])
        else:
            self.assertTrue(probe["loader_reason"])

    def test_cpu_vulkan_agreement_and_refusal_fallback(self):
        probe = self.bridge.gpu_probe()
        supported = any(d["supported"] for d in probe["devices"])
        cpu = self._develop("cpu", "cpu")
        self.assertEqual(cpu["sr_backend"]["used"], "cpu")
        self.assertEqual(cpu["sr_backend"]["requested"], "cpu")
        self.assertEqual(cpu["sr_backend"]["fallback_reason"], "")

        auto = self._develop("auto", "auto")
        self.assertEqual(auto["sr_backend"]["requested"], "auto")
        self.assertIn(auto["sr_backend"]["used"], ("cpu", "vulkan"))
        if auto["sr_backend"]["used"] == "cpu":
            self.assertTrue(auto["sr_backend"]["fallback_reason"])
        if supported and auto["sr_backend"]["used"] == "vulkan":
            self.assertTrue(auto["sr_backend"]["device"])
            self.assertGreater(auto["sr_backend"]["device_peak_bytes"], 0)

        budget = self._develop("budget", "auto", scale="1x", vram=1)
        self.assertEqual(budget["sr_backend"]["used"], "cpu")
        if supported:
            self.assertIn("budget", budget["sr_backend"]["fallback_reason"].lower())

        refused = self._develop("refused", "vulkan", gpu=9999)
        self.assertEqual(refused["sr_backend"]["used"], "cpu")
        self.assertIn("does not exist", refused["sr_backend"]["fallback_reason"])

        cw, ch, cpu_px = _tiff_rgb(self.root / "cpu.tif")
        rw, rh, refused_px = _tiff_rgb(self.root / "refused.tif")
        self.assertEqual((cw, ch), (rw, rh))
        self.assertEqual(cpu_px, refused_px,
                         "an impossible device must produce the byte-identical CPU image")

        aw, ah, auto_px = _tiff_rgb(self.root / "auto.tif")
        self.assertEqual((cw, ch), (aw, ah))
        if auto["sr_backend"]["used"] == "vulkan":
            worst, mse = _compare(cpu_px, auto_px)
            psnr = 999.0 if mse == 0 else 10.0 * math.log10(255.0 * 255.0 / mse)
            self.assertLessEqual(worst, 2, f"CPU/GPU max difference {worst} codes")
            self.assertGreaterEqual(psnr, 40.0, f"CPU/GPU agreement {psnr:.2f} dB")


if __name__ == "__main__":
    unittest.main()
