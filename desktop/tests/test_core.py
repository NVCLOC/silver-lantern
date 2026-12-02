"""Regression tests for the Silver Lantern desktop darkroom.

Run from the repository root:

    python -m unittest discover -s desktop/tests -v

Bridge integration tests use a real CR2 fixture when one is available via
``SL_TEST_CR2`` or the repository's private artifacts directory, and skip
otherwise. The frozen-alpha hash test always runs.
"""

from __future__ import annotations

import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from desktop.darkroom.exif import read_exif  # noqa: E402
from desktop.darkroom.model import (  # noqa: E402
    FilmSettings, MODE_SEQUENCE, MODE_SINGLE, Project, fingerprint,
)
from desktop.darkroom.importers import (  # noqa: E402
    Cr2Importer, ImporterRegistry, SlnImporter, expand_input_paths,
)
from desktop.darkroom.capabilities import UnavailableError  # noqa: E402
from desktop.darkroom import processing  # noqa: E402


def _make_tiff(path: Path) -> None:
    """Build a tiny little-endian TIFF with standard EXIF tags."""
    model = b"Synthetic Camera\x00"
    dt = b"2026:12:02 10:11:12\x00"
    # Layout: header 8, IFD0 at 8 (2 entries: Model, ExifIFD), next 4,
    # model bytes, then Exif IFD.
    ifd0 = 8
    ifd0_size = 2 + 2 * 12 + 4
    model_off = ifd0 + ifd0_size
    exif_ifd = model_off + len(model)
    exif_count = 7
    exif_size = 2 + exif_count * 12 + 4
    dt_off = exif_ifd + exif_size
    exp_off = dt_off + len(dt)
    fnum_off = exp_off + 8
    focal_off = fnum_off + 8
    rational = lambda n, d: struct.pack("<II", n, d)

    out = bytearray()
    out += b"II" + struct.pack("<H", 42) + struct.pack("<I", ifd0)
    out += struct.pack("<H", 2)
    out += struct.pack("<HHI", 272, 2, len(model)) + struct.pack("<I", model_off)
    out += struct.pack("<HHI", 34665, 4, 1) + struct.pack("<I", exif_ifd)
    out += struct.pack("<I", 0)
    out += model
    out += struct.pack("<H", exif_count)
    out += struct.pack("<HHI", 36867, 2, len(dt)) + struct.pack("<I", dt_off)
    out += struct.pack("<HHI", 33434, 5, 1) + struct.pack("<I", exp_off)
    out += struct.pack("<HHI", 33437, 5, 1) + struct.pack("<I", fnum_off)
    out += struct.pack("<HHI", 34855, 3, 1) + struct.pack("<H", 400) + b"\x00\x00"
    out += struct.pack("<HHI", 37386, 5, 1) + struct.pack("<I", focal_off)
    out += struct.pack("<HHI", 40962, 4, 1) + struct.pack("<I", 3504)
    out += struct.pack("<HHI", 40963, 4, 1) + struct.pack("<I", 2336)
    out += struct.pack("<I", 0)
    out += dt
    out += rational(1, 125)
    out += rational(56, 10)
    out += rational(55, 1)
    path.write_bytes(out)


class ExifTests(unittest.TestCase):
    def test_synthetic_exif(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "shot.CR2"
            _make_tiff(p)
            info = read_exif(p)
            self.assertEqual(info.model, "Synthetic Camera")
            self.assertEqual(info.iso, 400)
            self.assertAlmostEqual(info.exposure_seconds, 1 / 125)
            self.assertAlmostEqual(info.fnumber, 5.6)
            self.assertAlmostEqual(info.focal_mm, 55.0)
            self.assertEqual(info.pixel_width, 3504)
            self.assertIsNotNone(info.captured_at)

    def test_non_tiff_is_safe(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "x.CR2"
            p.write_bytes(b"not a tiff")
            info = read_exif(p)
            self.assertTrue(info.error)
            self.assertIsNone(info.captured_at)


class ModelTests(unittest.TestCase):
    def setUp(self):
        self._old = os.environ.get("SL_DARKROOM_HOME")
        self._tmp = tempfile.TemporaryDirectory()
        os.environ["SL_DARKROOM_HOME"] = self._tmp.name

    def tearDown(self):
        if self._old is None:
            os.environ.pop("SL_DARKROOM_HOME", None)
        else:
            os.environ["SL_DARKROOM_HOME"] = self._old
        self._tmp.cleanup()

    def _exposure(self, name: str, rejected: bool = False):
        p = Path(self._tmp.name) / name
        p.write_bytes(b"x")
        from desktop.darkroom.model import Exposure
        e = Exposure(path=p, fingerprint=fingerprint(p), rejected=rejected, cache_path=str(p))
        e.status = "ready"
        return e

    def test_settings_clamp_and_roundtrip(self):
        s = FilmSettings(push_pull=99, quality=999, grain_intensity=-4, mode="bogus",
                         blend="bogus", weight=2)
        s = s.validate()
        self.assertLessEqual(s.push_pull, 3.0)
        self.assertEqual(s.quality, 100)
        self.assertEqual(s.grain_intensity, 0.0)
        self.assertEqual(s.mode, MODE_SEQUENCE)
        self.assertEqual(s.blend, "average")
        self.assertEqual(s.weight, 1.0)
        self.assertEqual(FilmSettings.from_dict(s.to_dict()).to_dict(), s.to_dict())

    def test_rejection_and_active_modes(self):
        p = Project(settings=FilmSettings(mode=MODE_SEQUENCE))
        a = self._exposure("a.CR2")
        b = self._exposure("b.CR2", rejected=True)
        p.exposures = [a, b]
        p.selected = a.fingerprint
        self.assertEqual([e.filename for e in p.accepted()], ["a.CR2"])
        self.assertEqual([e.filename for e in p.active()], ["a.CR2"])
        p.settings.mode = MODE_SINGLE
        self.assertEqual([e.filename for e in p.active()], ["a.CR2"])
        p.selected = b.fingerprint
        self.assertEqual(p.active(), [])

    def test_sidecar_roundtrip(self):
        p = Project(settings=FilmSettings(profile="velvia50.film", grain_intensity=0.4))
        e = self._exposure("a.CR2", rejected=True)
        p.exposures = [e]
        p.selected = e.fingerprint
        p.save()
        q = Project.load(p.sidecar)
        self.assertEqual(len(q.exposures), 1)
        self.assertTrue(q.exposures[0].rejected)
        self.assertEqual(q.settings.profile, "velvia50.film")
        self.assertAlmostEqual(q.settings.grain_intensity, 0.4)


class ImporterTests(unittest.TestCase):
    class FakeBridge:
        def probe(self, path):
            return {"valid": 1, "output_width": 10, "output_height": 20}

    def test_sln_is_explicitly_unavailable(self):
        sln = SlnImporter()
        self.assertFalse(sln.availability.available)
        with self.assertRaises(UnavailableError):
            sln.probe(Path("x.sln"))
        with self.assertRaises(UnavailableError):
            sln.iter_exposures(Path("x.sln"))

    def test_registry_routes_and_describes(self):
        reg = ImporterRegistry([Cr2Importer(self.FakeBridge()), SlnImporter()])
        self.assertEqual(reg.for_path(Path("a.CR2")).id, "cr2")
        self.assertEqual(reg.for_path(Path("a.sln")).id, "sln")
        self.assertEqual([i.id for i in reg.available()], ["cr2"])
        desc = reg.describe()
        self.assertFalse(next(x for x in desc if x["id"] == "sln")["available"])

    def test_cr2_importer_uses_engine_probe(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "a.CR2"
            p.write_bytes(b"x")
            imported = Cr2Importer(self.FakeBridge()).probe(p)
            self.assertEqual(imported.importer_id, "cr2")
            self.assertEqual(imported.engine["output_width"], 10)

    def test_expand_paths_filters_and_dedupes(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            (d / "a.CR2").write_bytes(b"a")
            (d / "b.cr2").write_bytes(b"b")
            (d / "c.txt").write_text("c")
            got = expand_input_paths([d, d / "a.CR2"], [".cr2"])
            self.assertEqual([p.name for p in got], ["a.CR2", "b.cr2"])


class ProcessingTests(unittest.TestCase):
    def test_all_new_stages_are_unavailable(self):
        mods = processing.modules()
        self.assertEqual({m.stage.value for m in mods}, {"align", "denoise", "fuse"})
        self.assertEqual(processing.available_modules(), ())
        req = processing.ProcessingRequest(exposures=())
        for m in mods:
            with self.assertRaises(UnavailableError):
                m.plan(req)


class FrozenAlphaTests(unittest.TestCase):
    def test_frozen_surface_hashes(self):
        manifest = ROOT / "docs" / "PHOTOGRAPHY_FREEZE.sha256"
        self.assertTrue(manifest.is_file())
        import hashlib
        checked = 0
        for line in manifest.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            digest, rel = line.split(None, 1)
            path = ROOT / rel.strip()
            self.assertTrue(path.is_file(), rel)
            actual = hashlib.sha256(path.read_bytes()).hexdigest()
            self.assertEqual(actual, digest, f"frozen file changed: {rel}")
            checked += 1
        self.assertEqual(checked, 37)
