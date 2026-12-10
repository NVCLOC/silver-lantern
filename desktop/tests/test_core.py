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
from desktop.darkroom.exif import ExifInfo  # noqa: E402
from desktop.darkroom.model import (  # noqa: E402
    CAMERA_MAX_EXPOSURES, DESKTOP_MAX_EXPOSURES, FilmSettings, MODE_SEQUENCE, MODE_SINGLE,
    OUTPUT_CAMERA, OUTPUT_DEVELOP, OUTPUT_SLN, Project, SLN_MAX_EXPOSURES, allowed_outputs,
    desktop_outputs, fingerprint, required_output,
)
from desktop.darkroom.importers import (  # noqa: E402
    Cr2Importer, ImportedExposure, ImporterRegistry, IncompleteContainerError, SlnImporter,
    expand_input_paths,
)
from desktop.darkroom import calibration, paths, processing  # noqa: E402


def _make_tiff(path: Path) -> None:
    """Build a tiny little-endian TIFF with standard EXIF tags."""
    path.write_bytes(_tiff_bytes())


def _tiff_bytes() -> bytes:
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
    return bytes(out)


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

    def test_embedded_exif_is_read_in_place(self):
        # An SLN entry is a CR2 at an offset inside the container; its TIFF
        # offsets are relative to the entry, not to the container.
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "c.sln"
            prefix = b"SLNPREFIX" * 37
            body = _tiff_bytes()
            p.write_bytes(prefix + body + b"trailer")
            info = read_exif(p, base=len(prefix), size=len(body))
            self.assertEqual(info.model, "Synthetic Camera")
            self.assertEqual(info.iso, 400)
            # negative control: the container start is not a TIFF
            self.assertTrue(read_exif(p).error)
            # negative control: a window cut short cannot reach the Exif IFD
            short = read_exif(p, base=len(prefix), size=40)
            self.assertIsNone(short.iso)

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
        self.assertEqual(s.push_pull, 3.0)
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


def _imported(path: Path, entry: int | None = None, sha: str = "") -> ImportedExposure:
    return ImportedExposure(path=path, importer_id="sln" if entry is not None else "cr2",
                            exif=ExifInfo(), size=1, mtime_ns=path.stat().st_mtime_ns,
                            entry=entry, name=f"IMG_{entry}.CR2" if entry is not None else "",
                            sha256=sha or (f"{entry:02x}" * 32 if entry is not None else ""))


class PolicyTests(unittest.TestCase):
    """The Python mirror of sl_seq_policy (the bridge check is in test_bridge)."""

    def test_allowed_and_required_boundaries(self):
        self.assertEqual(allowed_outputs(0), ())
        self.assertEqual(allowed_outputs(1), (OUTPUT_CAMERA,))
        self.assertEqual(allowed_outputs(2), (OUTPUT_CAMERA, OUTPUT_SLN))
        self.assertEqual(allowed_outputs(CAMERA_MAX_EXPOSURES), (OUTPUT_CAMERA, OUTPUT_SLN))
        self.assertEqual(allowed_outputs(CAMERA_MAX_EXPOSURES + 1), (OUTPUT_SLN,))
        self.assertEqual(allowed_outputs(SLN_MAX_EXPOSURES), (OUTPUT_SLN,))
        self.assertEqual(allowed_outputs(SLN_MAX_EXPOSURES + 1), ())
        for n in range(0, CAMERA_MAX_EXPOSURES + 1):
            self.assertIsNone(required_output(n))
        for n in range(CAMERA_MAX_EXPOSURES + 1, SLN_MAX_EXPOSURES + 1):
            self.assertEqual(required_output(n), OUTPUT_SLN)
        self.assertIsNone(required_output(SLN_MAX_EXPOSURES + 1))


class SessionSourceTests(unittest.TestCase):
    def setUp(self):
        self._old = os.environ.get("SL_DARKROOM_HOME")
        self._tmp = tempfile.TemporaryDirectory()
        os.environ["SL_DARKROOM_HOME"] = self._tmp.name
        self.dir = Path(self._tmp.name)

    def tearDown(self):
        if self._old is None:
            os.environ.pop("SL_DARKROOM_HOME", None)
        else:
            os.environ["SL_DARKROOM_HOME"] = self._old
        self._tmp.cleanup()

    def _cr2s(self, n: int) -> list[Path]:
        out = []
        for i in range(n):
            p = self.dir / f"IMG_{i:04d}.CR2"
            p.write_bytes(bytes([i]))
            out.append(p)
        return out

    def test_effective_output_is_exclusive_under_the_desktop_policy(self):
        # Desktop development takes 1..64 CR2 exposures; nothing forces SLN
        # export above the camera's eight (that limit is the camera's policy).
        for n in list(range(1, 12)) + [DESKTOP_MAX_EXPOSURES]:
            p = Project(settings=FilmSettings(mode=MODE_SEQUENCE))
            for path in self._cr2s(n):
                p.add(_imported(path))
            for choice in (OUTPUT_DEVELOP, OUTPUT_SLN):
                p.settings.output = choice
                out = p.effective_output()
                self.assertIn(out, (OUTPUT_DEVELOP, OUTPUT_SLN))   # exactly one output
                if n == 1:
                    self.assertEqual(out, OUTPUT_DEVELOP)          # a container needs two
                else:
                    self.assertEqual(out, choice, n)
        self.assertEqual(desktop_outputs(DESKTOP_MAX_EXPOSURES), (OUTPUT_DEVELOP, OUTPUT_SLN))
        self.assertEqual(desktop_outputs(DESKTOP_MAX_EXPOSURES + 1), ())
        self.assertEqual(desktop_outputs(0), ())
        self.assertEqual(DESKTOP_MAX_EXPOSURES, SLN_MAX_EXPOSURES)

    def test_legacy_camera_output_loads_as_desktop_development(self):
        self.assertEqual(FilmSettings.from_dict({"output": "camera"}).output, OUTPUT_DEVELOP)

    def test_sln_session_has_no_camera_output_and_refuses_mixing(self):
        c = self.dir / "seq.sln"
        c.write_bytes(b"x")
        p = Project(settings=FilmSettings(mode=MODE_SEQUENCE))
        for i in range(3):
            p.add(_imported(c, entry=i))
        self.assertEqual(p.source_kind, "sln")
        self.assertIsNone(p.effective_output())
        self.assertEqual(p.container, c.resolve())
        self.assertEqual(len({e.key for e in p.exposures}), 3)
        cr2 = self._cr2s(1)[0]
        with self.assertRaises(ValueError):
            p.add(_imported(cr2))
        other = self.dir / "other.sln"
        other.write_bytes(b"y")
        with self.assertRaises(ValueError):
            p.add(_imported(other, entry=0))
        q = Project()
        q.add(_imported(cr2))
        with self.assertRaises(ValueError):
            q.add(_imported(c, entry=0))

    def test_reimport_keeps_rejection_and_sidecar_roundtrip(self):
        c = self.dir / "seq.sln"
        c.write_bytes(b"x")
        p = Project(settings=FilmSettings(mode=MODE_SEQUENCE, fusion="superres", sr_scale="2x"))
        for i in range(2):
            p.add(_imported(c, entry=i))
        p.exposures[1].rejected = True
        p.add(_imported(c, entry=1))
        self.assertEqual(len(p.exposures), 2)
        self.assertTrue(p.exposures[1].rejected)
        p.save()
        q = Project.load(p.sidecar)
        self.assertEqual([(e.entry, e.rejected) for e in q.exposures], [(0, False), (1, True)])
        self.assertEqual(q.settings.fusion, "superres")
        self.assertEqual(q.settings.sr_scale, "2x")
        self.assertEqual(q.exposures[0].fingerprint, p.exposures[0].fingerprint)
        # a container replaced since import is not trusted on reload
        st = c.stat()
        os.utime(c, ns=(st.st_atime_ns, st.st_mtime_ns + 10_000_000_000))
        self.assertEqual(Project.load(p.sidecar).exposures, [])

    def test_bad_settings_are_clamped(self):
        s = FilmSettings(output="bogus", fusion="bogus", sr_scale="9x", ram_budget_mb=1).validate()
        self.assertEqual((s.output, s.fusion, s.sr_scale, s.ram_budget_mb),
                         (OUTPUT_DEVELOP, "blend", "native", 64))


class ImporterTests(unittest.TestCase):
    class FakeBridge:
        def probe(self, path):
            return {"valid": 1, "output_width": 10, "output_height": 20}

    class FakeSlnBridge:
        def __init__(self, info):
            self.info = info

        def sln_info(self, path):
            return self.info

    def test_sln_importer_lists_verified_entries_with_embedded_exif(self):
        with tempfile.TemporaryDirectory() as td:
            c = Path(td) / "seq.sln"
            body = _tiff_bytes()
            c.write_bytes(b"H" * 100 + body + b"M" * 10 + body)
            entries = [
                {"index": 0, "offset": 100, "size": len(body), "sha256": "ab" * 32,
                 "name": "IMG_0001.CR2", "model": "Canon EOS 30D"},
                {"index": 1, "offset": 110 + len(body), "size": len(body), "sha256": "cd" * 32,
                 "name": "", "model": ""},
            ]
            imp = SlnImporter(self.FakeSlnBridge({"status": "complete", "entries": entries}))
            got = list(imp.iter_exposures(c))
            self.assertEqual([g.entry for g in got], [0, 1])
            self.assertEqual([g.name for g in got], ["IMG_0001.CR2", "exposure-2.CR2"])
            self.assertEqual(got[1].sha256, "cd" * 32)
            self.assertTrue(all(g.exif.model == "Synthetic Camera" for g in got))
            self.assertEqual(imp.probe(c).entry, 0)

    def test_sln_importer_refuses_incomplete_and_invalid(self):
        with tempfile.TemporaryDirectory() as td:
            c = Path(td) / "torn.sln"
            c.write_bytes(b"x")
            imp = SlnImporter(self.FakeSlnBridge({"status": "incomplete", "recoverable": 3}))
            with self.assertRaises(IncompleteContainerError) as cm:
                list(imp.iter_exposures(c))
            self.assertEqual(cm.exception.recoverable, 3)
            for status in ("corrupt", "bad-format", None):
                imp = SlnImporter(self.FakeSlnBridge({"status": status}))
                with self.assertRaises(ValueError):
                    list(imp.iter_exposures(c))
            with self.assertRaises(FileNotFoundError):
                list(imp.iter_exposures(Path(td) / "missing.sln"))

    def test_registry_routes_and_describes(self):
        reg = ImporterRegistry([Cr2Importer(self.FakeBridge()), SlnImporter(self.FakeSlnBridge({}))])
        self.assertEqual(reg.for_path(Path("a.CR2")).id, "cr2")
        self.assertEqual(reg.for_path(Path("a.sln")).id, "sln")
        self.assertEqual([i.id for i in reg.available()], ["cr2", "sln"])
        desc = reg.describe()
        self.assertTrue(next(x for x in desc if x["id"] == "sln")["available"])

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
    @staticmethod
    def _req(n: int, source: str, fusion: str):
        return processing.ProcessingRequest(
            exposures=tuple(Path(f"e{i}") for i in range(n)),
            settings={"source": source, "fusion": fusion})

    def test_stages_are_available_and_described(self):
        mods = processing.modules()
        self.assertEqual({m.stage.value for m in mods}, {"align", "denoise", "fuse"})
        self.assertEqual(len(processing.available_modules()), 4)
        self.assertTrue(all(d["available"] and d["reason"] for d in processing.describe()))

    def test_plan_rules_match_the_bridge(self):
        self.assertEqual(processing.plan_for(self._req(1, "cr2", "blend")).steps, ())
        steps = processing.plan_for(self._req(2, "cr2", "denoise")).steps
        self.assertEqual([s.stage.value for s in steps], ["align", "denoise"])
        steps = processing.plan_for(self._req(CAMERA_MAX_EXPOSURES + 1, "cr2", "denoise")).steps
        self.assertEqual([s.stage.value for s in steps], ["align", "denoise"])   # no 8 cap
        steps = processing.plan_for(self._req(DESKTOP_MAX_EXPOSURES, "cr2", "superres")).steps
        self.assertEqual([s.stage.value for s in steps], ["align", "fuse"])
        steps = processing.plan_for(self._req(SLN_MAX_EXPOSURES, "sln", "superres")).steps
        self.assertEqual([s.stage.value for s in steps], ["align", "fuse"])
        for source in ("cr2", "sln"):
            steps = processing.plan_for(self._req(2, source, "hdr")).steps
            self.assertEqual([s.stage.value for s in steps], ["align", "fuse"])
        refused = [
            self._req(1, "cr2", "denoise"),                          # registration needs two
            self._req(1, "cr2", "hdr"),                              # HDR needs two
            self._req(DESKTOP_MAX_EXPOSURES + 1, "cr2", "denoise"),  # desktop/module limit
            self._req(SLN_MAX_EXPOSURES + 1, "sln", "denoise"),      # container limit
            self._req(3, "sln", "bogus"),
        ]
        for req in refused:
            with self.assertRaises(ValueError):
                processing.plan_for(req)


class CalibrationTests(unittest.TestCase):
    PROFILE = {
        "schema": "silver-lantern.sensor-calibration/1",
        "measurements": {
            "black_level": {"per_iso": [
                {"iso": 100, "black_level_dn": {"median": 128.0}},
                {"iso": 1600, "black_level_dn": {"median": 129.4}},
            ]},
            "defects": {"points": [{"type": "hot", "x": 100, "y": 200},
                                   {"type": "dead", "x": 7, "y": 9},
                                   {"type": "hot", "x": -1, "y": 3}]},
        },
    }

    def test_profile_to_bridge_arguments(self):
        args = calibration.bridge_options(self.PROFILE, [1600, 1600])
        self.assertEqual(args, ["--cal-black", "129", "--cal-defects", "100,200;7,9"])
        # mixed or unmeasured ISO: no black override, defects still apply
        self.assertEqual(calibration.bridge_options(self.PROFILE, [100, 1600]),
                         ["--cal-defects", "100,200;7,9"])
        self.assertEqual(calibration.bridge_options(self.PROFILE, [400])[0], "--cal-defects")
        self.assertEqual(calibration.bridge_options(None, [100]), [])
        self.assertEqual(calibration.identity([]), "")
        self.assertNotEqual(calibration.identity(args), calibration.identity(args[:2]))

    def test_untrusted_profiles_are_refused(self):
        import json
        with tempfile.TemporaryDirectory() as td:
            bad = Path(td) / "bad.json"
            bad.write_text("{not json")
            with self.assertRaises(calibration.CalibrationError):
                calibration.load(bad)
            bad.write_text(json.dumps({"schema": "something-else"}))
            with self.assertRaises(calibration.CalibrationError):
                calibration.load(bad)
            many = dict(self.PROFILE, measurements={"defects": {"points": [
                {"x": i, "y": 0} for i in range(calibration.MAX_DEFECTS + 1)]}})
            with self.assertRaises(calibration.CalibrationError):
                calibration.bridge_options(many, [100])
            good = Path(td) / "profile.json"
            good.write_text(json.dumps(self.PROFILE))
            self.assertEqual(calibration.load(good)["schema"], self.PROFILE["schema"])

    def test_proxy_cache_names_carry_decode_version_and_calibration(self):
        with tempfile.TemporaryDirectory() as td:
            f = Path(td) / "a.CR2"
            f.write_bytes(b"x")
            plain = paths.cache_key(f)
            self.assertNotEqual(plain, paths.cache_key(f, variant="abc"))
            self.assertIn("v2", paths.CACHE_VERSION)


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
