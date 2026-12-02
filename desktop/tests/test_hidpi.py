"""Experimental 16-bit TIFF / linear DNG export, checked with independent readers.

The integration tests need a CR2 fixture (``SL_TEST_CR2`` or the repository's
private artifacts directory) and the optional third-party readers used to check
the files: ``tifffile`` + ``numpy`` for pixels and TIFF/DNG tags, ``exifread``
for the EXIF IFD, Pillow's ``ImageCms`` for the embedded ICC profile and
``dcraw`` for an independent DNG parse. Each check skips cleanly when its
reader is unavailable; the module's own host test (``desktop/native/test_hidpi``)
does not depend on them.
"""

from __future__ import annotations

import hashlib
import io
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from desktop.darkroom import paths
from desktop.darkroom.engine import Bridge, EngineError
from desktop.darkroom.model import FilmSettings

try:  # optional independent readers
    import numpy as np
    import tifffile
except ImportError:  # pragma: no cover - exercised by a machine without them
    np = None
    tifffile = None

try:
    import exifread
except ImportError:  # pragma: no cover
    exifread = None

try:
    from PIL import ImageCms
except ImportError:  # pragma: no cover
    ImageCms = None


def _fixture() -> Path | None:
    env = os.environ.get("SL_TEST_CR2")
    if env and Path(env).is_file():
        return Path(env)
    candidate = paths.repo_root() / "artifacts" / "fixtures" / "canonraw" / "IMG_8676.CR2"
    return candidate if candidate.is_file() else None


def _second_fixture() -> Path | None:
    env = os.environ.get("SL_TEST_CR2_2")
    if env and Path(env).is_file():
        return Path(env)
    first = _fixture()
    if first is None:
        return None
    for candidate in sorted(first.parent.glob("*.CR2")):
        if candidate != first:
            return candidate
    return None


def _readers_available() -> bool:
    return bool(_fixture() and np is not None and tifffile is not None)


def _sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _pairs(values) -> list[tuple[int, int]]:
    return [(int(values[i]), int(values[i + 1])) for i in range(0, len(values), 2)]


def _srgb_decode16(a):
    x = a.astype(np.float64) / 65535.0
    return np.where(x <= 0.04045, x / 12.92, ((x + 0.055) / 1.055) ** 2.4)


class Develop16ArgsTests(unittest.TestCase):
    def test_arguments_are_explicit_and_ordered(self):
        bridge = Bridge()
        args = bridge.develop16_args(
            [Path("a.CR2")], Path("out.tif"), "tiff16", "average", 0.5,
            push_pull=0.25, exposure_seconds=0.008, fnumber=8, iso=200,
            captured_at="2026:11:30 12:00:00", source_name="a.CR2")
        self.assertEqual(args[0], "develop16")
        self.assertIn("--format", args)
        self.assertEqual(args[args.index("--format") + 1], "tiff16")
        self.assertEqual(args[args.index("--push") + 1], "0.250000")
        self.assertEqual(args[args.index("--iso") + 1], "200")
        self.assertEqual(args[-2:], ["--", "a.CR2"])


@unittest.skipUnless(_readers_available(), "no CR2 fixture or tifffile/numpy")
class HighPrecisionExportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        paths.ensure_dirs()
        cls.bridge = Bridge()
        cls.bridge.ensure_built()
        cls.fixture = _fixture()
        cls.settings = FilmSettings(format="tiff16").validate()

    def _export(self, root: Path, name: str, fmt: str, sources=None) -> tuple[dict, Path]:
        out = root / name
        report = self.bridge.collect(self.bridge.develop16_args(
            sources or [self.fixture], out, fmt,
            "single" if len(sources or [self.fixture]) == 1 else "average", 1.0,
            push_pull=0.0, exposure_seconds=0.008, fnumber=8.0, iso=200,
            captured_at="2026:11:30 12:00:00", source_name=self.fixture.name))
        return report, out

    def test_tiff16_and_dng_structure_and_metadata(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            before = _sha(self.fixture)
            report, tif_path = self._export(root, "out.tif", "tiff16")
            self.assertEqual(report["bits"], 16)
            self.assertEqual(report["encoding"], "srgb")
            self.assertEqual(report["source_bits"], 12)
            self.assertEqual(report["white_balance"]["applied"], 1)
            self.assertEqual(_sha(self.fixture), before)
            self.assertFalse(list(root.glob("*.part")))

            with tifffile.TiffFile(tif_path) as tf:
                page = tf.pages[0]
                self.assertEqual(page.shape, (report["height"], report["width"], 3))
                self.assertEqual(page.dtype, np.uint16)
                self.assertEqual(int(page.photometric), 2)
                self.assertEqual(page.bitspersample, 16)
                self.assertEqual(page.samplesperpixel, 3)
                self.assertEqual(int(page.compression), 1)
                self.assertTrue(all(int(v) == 1 for v in page.tags[339].value))
                self.assertIn(34675, page.tags)
                self.assertIn(700, page.tags)
                description = page.tags[270].value
                self.assertIn("16-bit TIFF", description)
                self.assertIn("sRGB IEC61966-2.1", description)
                self.assertIn(f"WB applied R={report['white_balance']['r']:.6f}", description)
                tif = page.asarray()
                self.assertFalse(np.array_equal(tif, np.round(tif / 257.0) * 257.0))
                icc = page.tags[34675].value

            self.assertGreater(len(icc), 1000)
            if ImageCms is not None:
                profile = ImageCms.ImageCmsProfile(io.BytesIO(icc))
                self.assertIn("sRGB", ImageCms.getProfileDescription(profile))
                transform = ImageCms.buildTransform(
                    profile, ImageCms.createProfile("sRGB"), "RGB", "RGB")
                self.assertIsNotNone(transform)

            report_dng, dng_path = self._export(root, "out.dng", "dng")
            self.assertEqual(report_dng["encoding"], "linear")
            self.assertEqual(report_dng["white_balance"]["applied"], 0)
            with tifffile.TiffFile(dng_path) as tf:
                page = tf.pages[0]
                self.assertEqual(page.shape, (report_dng["height"], report_dng["width"], 3))
                self.assertEqual(page.dtype, np.uint16)
                self.assertEqual(int(page.photometric), 34892)   # LinearRaw
                self.assertEqual(page.bitspersample, 16)
                self.assertEqual(page.tags[50706].value, b"\x01\x04\x00\x00")
                self.assertEqual(page.tags[50707].value, b"\x01\x01\x00\x00")
                self.assertEqual(int(page.tags[50778].value), 21)  # D65
                self.assertEqual(tuple(int(v) for v in page.tags[50717].value),
                                 (65535, 65535, 65535))
                self.assertEqual(len(page.tags[50721].value), 18)  # 9 SRATIONALs
                neutral = _pairs(page.tags[50728].value)
                self.assertEqual(len(neutral), 3)
                gains = np.array([1.0 / (n / d) for n, d in neutral])
                self.assertAlmostEqual(gains[0], report_dng["white_balance"]["r"], places=4)
                self.assertAlmostEqual(gains[1], 1.0, places=6)
                self.assertAlmostEqual(gains[2], report_dng["white_balance"]["b"], places=4)
                self.assertIn("linear camera RGB", page.tags[270].value)
                dng = page.asarray()
                self.assertEqual(int(dng.max()) < 65535, True)
                self.assertGreater(len(np.unique(dng)), 256)
            self.assertFalse(list(root.glob("*.part")))

            if exifread is not None:
                for path in (tif_path, dng_path):
                    with path.open("rb") as f:
                        tags = exifread.process_file(f, details=False)
                    self.assertEqual(str(tags["EXIF ExposureTime"]), "1/125")
                    self.assertEqual(str(tags["EXIF FNumber"]), "8")
                    self.assertEqual(str(tags["EXIF ISOSpeedRatings"]), "200")
                    self.assertEqual(str(tags["EXIF DateTimeOriginal"]),
                                     "2026:11:30 12:00:00")
                    self.assertEqual(str(tags["Image Make"]), "Canon")
                    self.assertEqual(str(tags["Image Model"]), "Canon EOS 30D")

    def test_numerical_accuracy_against_engine_8bit(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            _, tif16_path = self._export(root, "precise.tif", "tiff16")
            tif8_path = root / "engine8.tif"
            self.bridge.collect(self.bridge.develop_args(
                [self.fixture], tif8_path, "tiff", 95, None, "single", 1.0, 1, None))
            tif16 = tifffile.imread(tif16_path)
            tif8 = tifffile.imread(tif8_path).astype(np.int32)
            rounded = np.rint(tif16.astype(np.float64) / 257.0).astype(np.int32)
            diff = np.abs(rounded - tif8)
            # The 16-bit path reproduces the engine's bilinear reconstruction;
            # the <=1 level difference is the engine's 12-bit sRGB table index.
            self.assertLessEqual(int(diff.max()), 1)
            self.assertLess(float(diff.mean()), 0.1)
            self.assertGreater(float(np.mean(diff == 0)), 0.9)

            interior = tif16[(tif16 > 0) & (tif16 < 65535)]
            divisible = float(np.mean(interior % 257 == 0))
            self.assertLess(divisible, 0.02, "output looks like an expanded 8-bit image")
            self.assertGreater(len(np.unique(tif16)), 1000)

    def test_dng_and_tiff_agree_through_the_metadata(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            _, tif_path = self._export(root, "agree.tif", "tiff16")
            _, dng_path = self._export(root, "agree.dng", "dng")
            tif = tifffile.imread(tif_path)
            with tifffile.TiffFile(dng_path) as tf:
                page = tf.pages[0]
                dng = page.asarray()
                gains = np.array([1.0 / (n / d)
                                  for n, d in _pairs(page.tags[50728].value)])
            linear = _srgb_decode16(tif) * 65535.0
            dng_wb = dng.astype(np.float64) * gains[None, None, :]
            mask = (tif < 65535) & (dng_wb < 65535)
            self.assertGreater(int(mask.sum()), tif.size * 0.9)
            diff = np.abs((linear - dng_wb)[mask])
            # Both files carry the same quantised linear data; the TIFF samples
            # go through the 16-bit sRGB transfer. 4/65535 allows the two
            # independent encodings and readers to round differently.
            self.assertLessEqual(float(diff.max()), 4.0)
            self.assertLess(float(diff.mean()), 1.0)
            self.assertLess(float(np.mean(diff > 2.0)), 0.01)

    def test_memory_report_and_streaming(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            report, _ = self._export(root, "mem.tif", "tiff16")
            self.assertEqual(report["memory"]["linear_frame"], 0)  # streamed
            self.assertGreater(report["memory"]["peak_rss"], 0)
            self.assertLess(report["memory"]["peak_rss"], 64 << 20)
            single_rss = report["memory"]["peak_rss"]

            second = _second_fixture()
            if second is None:
                return
            report2, _ = self._export(root, "mem2.tif", "tiff16",
                                      sources=[self.fixture, second])
            expected = 3 * report2["width"] * report2["height"] * 4
            self.assertEqual(report2["memory"]["linear_frame"], expected)
            self.assertGreater(report2["memory"]["peak_rss"], single_rss)
            self.assertLess(report2["memory"]["peak_rss"], 512 << 20)
            self.assertGreater(report2["memory"]["peak_rss"], expected)

    def test_deterministic_and_source_read_only(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            before = _sha(self.fixture)
            _, a = self._export(root, "a.tif", "tiff16")
            _, b = self._export(root, "b.tif", "tiff16")
            self.assertEqual(_sha(a), _sha(b))
            _, c = self._export(root, "a.dng", "dng")
            _, d = self._export(root, "b.dng", "dng")
            self.assertEqual(_sha(c), _sha(d))
            self.assertEqual(_sha(self.fixture), before)

    def test_refuses_unsafe_or_unsupported_requests(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            before = _sha(self.fixture)
            bad = root / "not.cr2"
            bad.write_bytes(b"not a CR2")
            with self.assertRaisesRegex(EngineError, "tiff16 or dng"):
                self.bridge.collect(self.bridge.develop16_args(
                    [self.fixture], root / "x.jpg", "jpeg", "single", 1.0))
            with self.assertRaisesRegex(EngineError, "would replace"):
                self.bridge.collect(self.bridge.develop16_args(
                    [self.fixture], self.fixture, "tiff16", "single", 1.0))
            with self.assertRaisesRegex(EngineError, "must be CR2"):
                self.bridge.collect(self.bridge.develop16_args(
                    [bad], root / "x.tif", "tiff16", "single", 1.0))
            with self.assertRaisesRegex(EngineError, "more than 8 exposures"):
                self.bridge.collect(self.bridge.develop16_args(
                    [self.fixture] * 9, root / "x.tif", "tiff16", "average", 1.0))
            self.assertEqual(_sha(self.fixture), before)
            self.assertFalse((root / "x.tif").exists())

    @unittest.skipUnless(shutil.which("dcraw"), "dcraw not installed")
    def test_dng_is_parsed_by_dcraw(self):
        with tempfile.TemporaryDirectory() as td:
            _, dng_path = self._export(Path(td), "dcraw.dng", "dng")
            proc = subprocess.run(["dcraw", "-i", "-v", str(dng_path)],
                                  capture_output=True, text=True, timeout=60)
            output = proc.stdout + proc.stderr
            self.assertEqual(proc.returncode, 0, output)
            self.assertIn("Canon EOS 30D", output)
            self.assertIn("DNG Version", output)
            self.assertIn("Number of raw images: 1", output)
            self.assertIn("Raw colors: 3", output)


class HighPrecisionSettingsTests(unittest.TestCase):
    def test_high_precision_formats_survive_validation(self):
        for fmt in ("tiff16", "dng"):
            settings = FilmSettings(format=fmt, fusion="denoise").validate()
            self.assertEqual(settings.format, fmt)
            self.assertEqual(settings.fusion, "blend")
        self.assertEqual(FilmSettings(format="bogus").validate().format, "jpeg")
        self.assertEqual(FilmSettings(format="tiff", fusion="denoise").validate().fusion,
                         "denoise")

    def test_capture_time_is_converted_for_exif(self):
        from desktop.darkroom.ui import _exif_datetime
        self.assertEqual(_exif_datetime("2026-11-30 12:00:00"), "2026:11:30 12:00:00")
        self.assertEqual(_exif_datetime(""), "")


if __name__ == "__main__":
    unittest.main()
