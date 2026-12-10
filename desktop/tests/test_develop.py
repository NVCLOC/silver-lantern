from __future__ import annotations

import tempfile
import unittest
from dataclasses import replace
from pathlib import Path

from desktop.darkroom import develop, paths
from desktop.darkroom.engine import Bridge
from desktop.darkroom.model import (
    DESKTOP_MAX_EXPOSURES, MODE_SEQUENCE, MODE_SINGLE, FilmSettings,
)


class DevelopTests(unittest.TestCase):
    def setUp(self):
        self.td = tempfile.TemporaryDirectory()
        self.root = Path(self.td.name)
        self.out = self.root / "out"
        self.out.mkdir()
        self.profile = paths.profiles_dir() / "portra400.film"
        self.bridge = Bridge(self.root / "unused-bridge")
        self.inputs = tuple(
            develop.DevelopInput(path=self.root / f"IMG_{i:04d}.CR2",
                                 fingerprint=f"fp{i}", name=f"IMG_{i:04d}.CR2")
            for i in range(DESKTOP_MAX_EXPOSURES)
        )

    def tearDown(self):
        self.td.cleanup()

    def _spec(self, n, *, fmt="jpeg", fusion="blend", mode=MODE_SEQUENCE,
              source=develop.SOURCE_CR2):
        settings = FilmSettings(profile="portra400.film", format=fmt, fusion=fusion,
                                mode=mode)
        return develop.DevelopSpec(
            inputs=self.inputs[:n], source_kind=source, settings=settings,
            output=self.out / f"test-{n}.jpg", project_seed=7,
            profile_path=self.profile, work_root=self.root / "work",
        )

    def test_desktop_accepts_64_independently_of_the_camera_eight(self):
        spec = self._spec(DESKTOP_MAX_EXPOSURES)
        develop.validate(spec, batch=True)
        args = develop.build_args(self.bridge, spec)
        self.assertIn("--", args)
        sources = args[args.index("--") + 1:]
        self.assertEqual(len(sources), DESKTOP_MAX_EXPOSURES)
        extra = develop.DevelopInput(path=self.root / "IMG_0064.CR2", fingerprint="extra")
        too_many = develop.DevelopSpec(
            inputs=self.inputs + (extra,), source_kind=develop.SOURCE_CR2,
            settings=FilmSettings(), output=self.out / "too-many.jpg",
            profile_path=self.profile)
        with self.assertRaises(develop.DevelopError):
            develop.validate(too_many, batch=True)

    def test_single_frame_denoise_falls_back_to_blend(self):
        spec = self._spec(1, fusion="denoise", mode=MODE_SINGLE)
        self.assertEqual(spec.fusion, "blend")
        develop.validate(spec, batch=True)

    def test_sequence_denoise_needs_two_and_accepts_nine(self):
        with self.assertRaises(develop.DevelopError):
            develop.validate(self._spec(1, fusion="denoise"))
        develop.validate(self._spec(9, fusion="denoise"), batch=True)

    def test_high_precision_refuses_sln_entries_and_registered_fusion(self):
        with self.assertRaises(develop.DevelopError):
            develop.validate(self._spec(2, fmt="tiff16", fusion="denoise"))
        sln_spec = develop.DevelopSpec(
            inputs=tuple(develop.DevelopInput(path=self.root / "a.sln", entry=i)
                         for i in range(2)),
            source_kind=develop.SOURCE_SLN,
            settings=FilmSettings(format="tiff16"),
            output=self.out / "a.tif", profile_path=self.profile,
            container=self.root / "a.sln",
        )
        with self.assertRaises(develop.DevelopError):
            develop.validate(sln_spec, batch=True)

    def test_high_precision_plans_are_checked_too(self):
        for fmt in ("tiff16", "dng"):
            with self.subTest(format=fmt), self.assertRaises(develop.DevelopError):
                develop.validate(self._spec(1, fmt=fmt, fusion="hdr"))

    def test_output_cannot_alias_a_source(self):
        source = self.inputs[0].path
        spec = develop.DevelopSpec(
            inputs=self.inputs[:1], source_kind=develop.SOURCE_CR2,
            settings=FilmSettings(), output=source, profile_path=self.profile)
        with self.assertRaises(develop.DevelopError):
            develop.validate(spec, batch=True)

    def test_a_missing_lut_and_a_lut_on_linear_dng_are_refused(self):
        missing = replace(self._spec(1), settings=replace(
            self._spec(1).settings, lut=str(self.root / "missing.cube")))
        with self.assertRaises(develop.DevelopError):
            develop.validate(missing, batch=True)
        cube = self.root / "identity.cube"
        cube.write_text("LUT_3D_SIZE 2\n" + "\n".join("0 0 0" for _ in range(8)) + "\n",
                        encoding="utf-8")
        dng = self._spec(1, fmt="dng")
        dng = replace(dng, settings=replace(dng.settings, lut=str(cube)))
        with self.assertRaises(develop.DevelopError):
            develop.validate(dng, batch=True)

    def test_args_carry_the_job_settings_and_work_root(self):
        spec = develop.DevelopSpec(
            inputs=self.inputs[:2], source_kind=develop.SOURCE_CR2,
            settings=FilmSettings(profile="portra400.film", format="jpeg",
                                  fusion="denoise", quality=88),
            output=self.out / "a.jpg", profile_path=self.profile,
            project_seed=99, work_root=self.root / "work", reference=1,
            calibration_args=("--cal-black", "128"),
        )
        args = develop.build_args(self.bridge, spec)
        self.assertEqual(args[0], "develop")
        self.assertEqual(args[args.index("--quality") + 1], "88")
        self.assertEqual(args[args.index("--fusion") + 1], "denoise")
        self.assertEqual(args[args.index("--reference") + 1], "1")
        self.assertEqual(args[args.index("--work-root") + 1], str(self.root / "work"))
        self.assertEqual(args[args.index("--cal-black") + 1], "128")

    def test_hdr_exposure_override_needs_one_positive_number_per_exposure(self):
        spec = self._spec(2, fusion="hdr")
        valid = replace(spec, settings=replace(spec.settings, exposures=" 1 , 2.5e-1 "))
        develop.validate(valid, batch=True)
        self.assertEqual(develop.exposures_error("", 2), "")
        for bad in ("1", "1,2,3", "1,nan", "1,inf", "1,-2", "1,1_0", "1,,2"):
            with self.subTest(override=bad):
                self.assertNotEqual(develop.exposures_error(bad, 2), "")
                refused = replace(spec, settings=replace(spec.settings, exposures=bad))
                with self.assertRaises(develop.DevelopError):
                    develop.build_args(self.bridge, refused)

    def test_output_folder_write_probe(self):
        target = self.root / "new" / "folder"
        develop.prepare_output_dir(target)
        self.assertTrue(target.is_dir())
        self.assertEqual(list(target.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
