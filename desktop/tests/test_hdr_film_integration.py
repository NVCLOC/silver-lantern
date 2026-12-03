"""HDR reconstruction + advanced film integration for the desktop darkroom.

The unit tests pin the non-destructive settings, validation rules and the exact
bridge arguments. The integration tests exercise the real native bridge on the
private EOS 30D CR2 fixture and check the 16-bit TIFF / linear DNG with
independent readers. The two CR2 inputs are the *same* capture duplicated:
there is no genuine same-scene bracketed capture in the repository, so this is
explicitly a pipeline/numerical test, not a genuine HDR bracket claim.
"""

from __future__ import annotations

import hashlib
import os
import struct
import tempfile
import unittest
from pathlib import Path

from desktop.darkroom import paths
from desktop.darkroom.engine import Bridge, EngineError
from desktop.darkroom.model import FilmSettings
from desktop.darkroom.profiles import NEUTRAL_VALUES

try:  # optional independent numeric reader
    import numpy as np
except ImportError:  # pragma: no cover
    np = None


def _fixture() -> Path | None:
    env = os.environ.get("SL_TEST_CR2")
    if env and Path(env).is_file():
        return Path(env)
    candidate = paths.repo_root() / "artifacts" / "fixtures" / "canonraw" / "IMG_8676.CR2"
    return candidate if candidate.is_file() else None


def _readers_available() -> bool:
    return bool(_fixture() and np is not None)


def _sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _read_tiff16(path: Path):
    """Minimal reader for the uncompressed 16-bit RGB TIFF/DNG we write."""
    data = path.read_bytes()
    endian = "<" if data[:2] == b"II" else ">"
    if struct.unpack_from(endian + "H", data, 2)[0] != 42:
        raise ValueError("not a TIFF")
    ifd = struct.unpack_from(endian + "I", data, 4)[0]
    count = struct.unpack_from(endian + "H", data, ifd)[0]
    tags: dict[int, tuple[int, int, int, int]] = {}
    for i in range(count):
        off = ifd + 2 + 12 * i
        tag, typ, n, val = struct.unpack_from(endian + "HHII", data, off)
        tags[tag] = (typ, n, val, off + 8)
    width = tags[256][2]
    height = tags[257][2]
    strip = tags[273][2]
    need = width * height * 3 * 2
    pixels = np.frombuffer(data[strip:strip + need], dtype=endian + "u2")
    return pixels.reshape(height, width, 3), tags


def _tag_rational(data: bytes, tags, tag: int):
    if tag not in tags:
        return None
    off = tags[tag][2]
    num, den = struct.unpack_from("<ii", data, off)
    return num / den if den else None


def _write_warm_cube(path: Path) -> None:
    with path.open("w", encoding="ascii") as f:
        f.write("# Input Color Space: sRGB\nLUT_3D_SIZE 2\n")
        for b in range(2):
            for g in range(2):
                for r in range(2):
                    f.write(f"{1.0 if r else 0.08:.6f} {0.92 if g else 0.0:.6f} "
                            f"{0.78 if b else 0.0:.6f}\n")


class HdrSettingsTests(unittest.TestCase):
    def test_hdr_and_advanced_settings_roundtrip(self):
        settings = FilmSettings(
            fusion="hdr", format="tiff16", film_engine="advanced", look="warm",
            hdr_tonemap="filmic", hdr_exposure=1.5, hdr_white=8.0, hdr_deghost=False,
            exposures="0.25,1,4", toe=0.2, shoulder=0.6, pivot=0.2, hue_shift=-0.1,
            grain_shadow_boost=0.7, grain_highlight_falloff=0.4,
            halation_threshold=0.9, halation_red_shift=0.5,
            bloom_radius=6.0, bloom_threshold=0.7, bloom_veil=0.3,
            bloom_veil_radius=14.0, bloom_veil_threshold=0.6,
            shadow_strength=0.4, highlight_strength=0.5,
            shadow_tint_r=1.02, shadow_tint_g=1.0, shadow_tint_b=0.98,
            highlight_tint_r=1.03, highlight_tint_g=1.01, highlight_tint_b=0.95,
        ).validate()
        restored = FilmSettings.from_dict(settings.to_dict())
        self.assertEqual(restored.fusion, "hdr")
        self.assertEqual(restored.hdr_tonemap, "filmic")
        self.assertEqual(restored.exposures, "0.25,1,4")
        self.assertAlmostEqual(restored.toe, 0.2)
        self.assertAlmostEqual(restored.bloom_veil_radius, 14.0)
        self.assertAlmostEqual(restored.shadow_tint_b, 0.98)
        self.assertFalse(restored.hdr_deghost)

    def test_high_precision_allows_hdr_but_not_denoise(self):
        hdr = FilmSettings(format="tiff16", fusion="hdr").validate()
        self.assertEqual(hdr.fusion, "hdr")
        dng = FilmSettings(format="dng", fusion="hdr").validate()
        self.assertEqual(dng.fusion, "hdr")
        denoise = FilmSettings(format="tiff16", fusion="denoise").validate()
        self.assertEqual(denoise.fusion, "blend")
        superres = FilmSettings(format="dng", fusion="superres").validate()
        self.assertEqual(superres.fusion, "blend")

    def test_invalid_values_are_clamped(self):
        settings = FilmSettings(
            hdr_tonemap="bogus", hdr_exposure=99.0, hdr_white=0.0,
            film_engine="bogus", look="bogus", toe=5.0, pivot=-1.0,
        ).validate()
        self.assertEqual(settings.hdr_tonemap, "reinhard")
        self.assertEqual(settings.hdr_exposure, 6.0)
        self.assertEqual(settings.hdr_white, 0.25)
        self.assertEqual(settings.film_engine, "advanced")
        self.assertEqual(settings.look, "neutral")
        self.assertEqual(settings.toe, 1.0)
        self.assertEqual(settings.pivot, 0.02)

    def test_profile_neutral_values_cover_advanced_controls(self):
        for key in ("toe", "shoulder", "pivot", "halation_threshold",
                    "bloom_veil_radius", "shadow_tint_r", "highlight_tint_b"):
            self.assertIn(key, NEUTRAL_VALUES)

    def test_overrides_only_include_explicit_advanced_values(self):
        settings = FilmSettings().validate()
        base = settings.overrides()
        self.assertNotIn("toe", base)
        settings.toe = 0.3
        settings.shadow_tint_r = 1.05
        settings.shadow_tint_g = 1.0
        settings.shadow_tint_b = 0.95
        overrides = settings.validate().overrides()
        self.assertEqual(overrides["toe"], 0.3)
        self.assertEqual(overrides["shadow_tint_b"], 0.95)


class HdrArgumentsTests(unittest.TestCase):
    def test_preview_arguments_carry_hdr_and_film_controls(self):
        args = Bridge().preview_args(
            ["a.ppm", "b.ppm"], "out.ppm", Path("p.film"), "average", 1.0, 7, 640, 480,
            {"toe": 0.2, "shadow_tint_r": 1.01, "shadow_tint_g": 1.0, "shadow_tint_b": 0.99},
            fusion="hdr", reference=1, film_engine="advanced", look="warm",
            hdr_tonemap="filmic", hdr_exposure=1.5, hdr_white=8.0, hdr_deghost=False,
            exposures="0.5,1,2",
        )
        self.assertEqual(args[0], "preview")
        self.assertEqual(args[args.index("--fusion") + 1], "hdr")
        self.assertEqual(args[args.index("--hdr-tonemap") + 1], "filmic")
        self.assertEqual(args[args.index("--hdr-exposure") + 1], "1.500000")
        self.assertEqual(args[args.index("--hdr-white") + 1], "8.000000")
        self.assertEqual(args[args.index("--hdr-deghost") + 1], "0")
        self.assertEqual(args[args.index("--exposures") + 1], "0.5,1,2")
        self.assertEqual(args[args.index("--film-engine") + 1], "advanced")
        self.assertEqual(args[args.index("--look") + 1], "warm")
        self.assertEqual(args[args.index("--toe") + 1], "0.200000")
        self.assertEqual(args[args.index("--shadow-tint") + 1],
                         "1.010000,1.000000,0.990000")

    def test_develop16_hdr_arguments(self):
        args = Bridge().develop16_args(
            ["a.CR2", "b.CR2"], "out.tif", "tiff16", "average", 1.0,
            profile=Path("p.film"), fusion="hdr", reference=1, ram_budget_mb=256,
            work_root=Path("work"), preview_out="p.ppm", preview_w=80, preview_h=60,
            seed=42, overrides={"bloom_veil": 0.25}, film_engine="advanced", look="slide",
            hdr_tonemap="reinhard", hdr_exposure=0.5, hdr_white=4.0, hdr_deghost=True,
            exposures="0.25,1,4",
        )
        self.assertEqual(args[0], "develop16")
        self.assertEqual(args[args.index("--fusion") + 1], "hdr")
        self.assertEqual(args[args.index("--profile") + 1], "p.film")
        self.assertEqual(args[args.index("--work-root") + 1], "work")
        self.assertEqual(args[args.index("--preview") + 1], "p.ppm")
        self.assertEqual(args[args.index("--exposures") + 1], "0.25,1,4")
        self.assertEqual(args[args.index("--bloom-veil") + 1], "0.250000")
        self.assertEqual(args[args.index("--film-engine") + 1], "advanced")
        self.assertEqual(args[args.index("--look") + 1], "slide")
        self.assertEqual(args[-3:], ["--", "a.CR2", "b.CR2"])

    def test_develop16_dng_arguments_have_no_lut_or_film(self):
        args = Bridge().develop16_args(
            ["a.CR2", "b.CR2"], "out.dng", "dng", "average", 1.0,
            profile=None, fusion="hdr", work_root=Path("work"), hdr_tonemap="linear",
        )
        self.assertNotIn("--lut", args)
        self.assertNotIn("--profile", args)
        self.assertEqual(args[args.index("--fusion") + 1], "hdr")


@unittest.skipUnless(_readers_available(), "no CR2 fixture or tifffile/numpy")
class HdrExportIntegrationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        paths.ensure_dirs()
        cls.bridge = Bridge()
        cls.bridge.ensure_built()
        cls.fixture = _fixture()
        cls.profile = paths.profiles_dir() / "portra400.film"
        if not cls.profile.is_file():
            cls.profile = next(paths.profiles_dir().glob("*.film"))

    def _run(self, root: Path, name: str, fmt: str, **kwargs) -> tuple[dict, Path]:
        out = root / name
        work = root / f"work-{name}"
        args = self.bridge.develop16_args(
            [self.fixture, self.fixture], out, fmt, "average", 1.0,
            profile=kwargs.pop("profile", None),
            fusion="hdr", reference=0, ram_budget_mb=256, work_root=work,
            hdr_tonemap=kwargs.pop("hdr_tonemap", "reinhard"),
            hdr_white=kwargs.pop("hdr_white", 4.0),
            hdr_exposure=kwargs.pop("hdr_exposure", 0.0),
            hdr_deghost=True, seed=7, **kwargs,
        )
        report = self.bridge.collect(args)
        return report, out

    def test_tiff16_hdr_with_lut_and_advanced_film(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            lut = root / "warm.cube"
            _write_warm_cube(lut)
            before = _sha(self.fixture)
            report, out = self._run(
                root, "hdr.tif", "tiff16", profile=self.profile, lut=lut,
                overrides={"halation_intensity": 0.2, "bloom_veil": 0.15, "toe": 0.1},
                film_engine="advanced", look="warm")
            self.assertEqual(report["bits"], 16)
            self.assertEqual(report["encoding"], "srgb")
            self.assertEqual(report["fusion"], "hdr")
            self.assertEqual(report["film_engine"], "advanced")
            self.assertEqual(report["lut_applied"], 1)
            self.assertEqual(report["film_applied"], 1)
            self.assertEqual(report["frames_used"], 2)
            self.assertEqual(report["width"], 3504)
            self.assertEqual(report["height"], 2334)
            self.assertEqual(report["hdr"]["tonemap"], "reinhard")
            self.assertEqual(_sha(self.fixture), before)
            self.assertFalse(list(root.glob("*.part")))

            pixels, tags = _read_tiff16(out)
            self.assertEqual(pixels.shape, (2334, 3504, 3))
            self.assertEqual(pixels.dtype, np.uint16)
            bits = struct.unpack_from("<HHH", out.read_bytes(), tags[258][2])
            self.assertEqual(bits, (16, 16, 16))  # BitsPerSample
            self.assertEqual(tags[259][2], 1)    # uncompressed
            self.assertEqual(tags[262][2], 2)    # RGB
            self.assertEqual(tags[277][2], 3)    # SamplesPerPixel
            interior = pixels[(pixels > 0) & (pixels < 65535)]
            self.assertGreater(len(np.unique(pixels)), 1000)
            self.assertGreater(float(np.mean(interior % 257 != 0)), 0.90)

    def test_dng_hdr_is_scene_linear_and_refuses_lut_or_film(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            report, out = self._run(root, "hdr.dng", "dng", hdr_tonemap="linear")
            self.assertEqual(report["bits"], 16)
            self.assertEqual(report["encoding"], "linear")
            self.assertEqual(report["fusion"], "hdr")
            self.assertEqual(report["white_balance"]["applied"], 0)
            self.assertEqual(report["film_applied"], 0)
            self.assertEqual(report["lut_applied"], 0)
            self.assertAlmostEqual(report["hdr"]["dng_baseline_ev"], 0.0, places=4)
            pixels, tags = _read_tiff16(out)
            self.assertEqual(pixels.shape, (2334, 3504, 3))
            self.assertEqual(pixels.dtype, np.uint16)
            self.assertIn(50728, tags)   # AsShotNeutral
            self.assertIn(50730, tags)   # BaselineExposure
            self.assertAlmostEqual(
                _tag_rational(out.read_bytes(), tags, 50730) or 0.0, 0.0, places=4)
            self.assertGreater(len(np.unique(pixels)), 1000)

            lut = root / "warm.cube"
            _write_warm_cube(lut)
            with self.assertRaises(EngineError):
                self._run(root, "bad.dng", "dng", profile=self.profile, lut=lut)

    def test_hdr_requires_two_exposures(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            with self.assertRaises(EngineError):
                self.bridge.collect(self.bridge.develop16_args(
                    [self.fixture], root / "one.tif", "tiff16", "average", 1.0,
                    fusion="hdr", work_root=root / "work"))
