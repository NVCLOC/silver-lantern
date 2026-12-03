from __future__ import annotations

import hashlib
import os
import shutil
import struct
import tempfile
import unittest
from pathlib import Path

from desktop.darkroom import paths
from desktop.darkroom.engine import Bridge, EngineError
from desktop.darkroom.importers import IncompleteContainerError, SlnImporter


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


def _ppm_size(path: Path) -> tuple[int, int]:
    with path.open("rb") as f:
        magic = f.readline().strip()
        assert magic == b"P6", magic
        line = f.readline()
        while line.startswith(b"#"):
            line = f.readline()
        w, h = map(int, line.split())
        maxv = int(f.readline())
        assert maxv == 255
        return w, h


def _tiff_size(path: Path) -> tuple[int, int]:
    data = path.read_bytes()
    assert data[:2] == b"II"
    assert struct.unpack("<H", data[2:4])[0] == 42
    ifd = struct.unpack("<I", data[4:8])[0]
    n = struct.unpack("<H", data[ifd:ifd + 2])[0]
    tags = {}
    for i in range(n):
        off = ifd + 2 + i * 12
        tag, typ, count = struct.unpack("<HHI", data[off:off + 8])
        if typ == 4 and count == 1:
            tags[tag] = struct.unpack("<I", data[off + 8:off + 12])[0]
        elif typ == 3 and count == 1:
            tags[tag] = struct.unpack("<H", data[off + 8:off + 10])[0]
    return tags[256], tags[257]


@unittest.skipUnless(_fixture(), "no CR2 fixture (set SL_TEST_CR2)")
class BridgeIntegrationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        paths.ensure_dirs()
        cls.bridge = Bridge()
        cls.bridge.ensure_built()
        cls.profile = paths.profiles_dir() / "portra400.film"
        cls.fixture = _fixture()

    def test_probe_cache_preview_develop(self):
        with tempfile.TemporaryDirectory() as td:
            td = Path(td)
            meta = self.bridge.probe(self.fixture)
            self.assertEqual(meta["model"], "Canon EOS 30D")
            self.assertGreater(meta["output_width"], 0)

            cache = td / "cache.ppm"
            result = self.bridge.collect(
                self.bridge.cache_args(self.fixture, cache, 640, 480))
            cw, ch = _ppm_size(cache)
            self.assertEqual((cw, ch), (result["width"], result["height"]))
            self.assertLessEqual(max(cw, ch), 640)

            preview = td / "preview.ppm"
            self.bridge.collect(self.bridge.preview_args(
                [cache], preview, self.profile, "single", 1.0, 7, 480, 360,
                {"push_pull": 0.2, "grain_intensity": 0.3}))
            pw, ph = _ppm_size(preview)
            self.assertGreater(pw, 0)
            self.assertGreater(ph, 0)

            jpeg = td / "out.jpg"
            pv = td / "out-preview.ppm"
            result = self.bridge.collect(self.bridge.develop_args(
                [self.fixture], jpeg, "jpeg", 90, self.profile, "single", 1.0, 7,
                pv, 400, 300, {"push_pull": 0.2}))
            self.assertTrue(jpeg.read_bytes().startswith(b"\xff\xd8"))
            self.assertEqual((result["width"], result["height"]),
                             (meta["output_width"], meta["output_height"]))
            self.assertTrue(pv.is_file())
            self.assertFalse(Path(str(jpeg) + ".part").exists())

            tiff = td / "out.tif"
            result = self.bridge.collect(self.bridge.develop_args(
                [self.fixture], tiff, "tiff", 90, self.profile, "single", 1.0, 7,
                None))
            tw, th = _tiff_size(tiff)
            self.assertEqual((tw, th), (result["width"], result["height"]))
            self.assertFalse(Path(str(tiff) + ".part").exists())

    def test_bad_cr2_fails(self):
        with tempfile.TemporaryDirectory() as td:
            bad = Path(td) / "bad.CR2"
            bad.write_bytes(b"not a cr2")
            with self.assertRaises(EngineError):
                self.bridge.probe(bad)

    @unittest.skipUnless(_second_fixture(), "second CR2 fixture unavailable")
    def test_two_exposure_composite(self):
        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "two.jpg"
            result = self.bridge.collect(self.bridge.develop_args(
                [self.fixture, _second_fixture()], out, "jpeg", 80,
                self.profile, "average", 1.0, 11, None))
            self.assertEqual(result["frames"], 2)
            self.assertTrue(out.read_bytes().startswith(b"\xff\xd8"))

    def test_sln_import_and_recovery_at_nine_exposures(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            archive = root / "nine.sln"
            raws = [self.fixture] * 9
            # The camera policy refuses nine CR2 exposures; the desktop develops them.
            args = self.bridge.develop_args(
                raws, root / "refused.tif", "tiff", 90, None, "average", 1, 1, None)
            cut = args.index("--")
            with self.assertRaisesRegex(EngineError, "more than 8 exposures"):
                self.bridge.collect(args[:cut] + ["--camera-policy", "1"] + args[cut:])
            self.assertFalse((root / "refused.tif").exists())
            nine = self.bridge.collect(self.bridge.develop_args(
                raws, root / "nine.tif", "tiff", 90, None, "average", 1, 1, None))
            self.assertEqual(nine["frames"], 9)
            with self.assertRaisesRegex(EngineError, "1..64 exposures"):
                self.bridge.collect(self.bridge.develop_args(
                    [self.fixture] * 65, root / "too-many.tif", "tiff", 90, None,
                    "average", 1, 1, None))

            expected_sha = hashlib.sha256(self.fixture.read_bytes()).hexdigest()
            self.assertEqual(self.bridge.collect(self.bridge.sln_export_args(raws, archive))["count"], 9)
            importer = SlnImporter(self.bridge)
            exposures = list(importer.iter_exposures(archive))
            self.assertEqual([e.entry for e in exposures], list(range(9)))
            self.assertEqual({e.sha256 for e in exposures}, {expected_sha})
            self.assertTrue(all(e.exif.model == "Canon EOS 30D" for e in exposures))

            cache = root / "cache.ppm"
            cache_meta = self.bridge.collect(self.bridge.cache_args(archive, cache, 320, 240, entry=8))
            self.assertEqual(_ppm_size(cache), (cache_meta["width"], cache_meta["height"]))
            self.assertFalse((root / "cache.ppm.part.cr2").exists())

            torn = root / "torn.sln"
            shutil.copyfile(archive, torn)
            with torn.open("r+b") as f:
                f.truncate(f.seek(0, os.SEEK_END) - 1)
            before = torn.stat().st_size
            with self.assertRaises(IncompleteContainerError) as info:
                list(importer.iter_exposures(torn))
            self.assertEqual(info.exception.recoverable, 9)
            recovered = root / "recovered.sln"
            self.assertEqual(self.bridge.collect(self.bridge.sln_recover_args(torn, recovered))["count"], 9)
            self.assertEqual([e.sha256 for e in importer.iter_exposures(recovered)], [expected_sha] * 9)
            self.assertEqual(torn.stat().st_size, before)
            self.assertFalse(list(root.glob("*.part")))

    def test_real_raw_denoise_budget_and_resume(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            work = root / "jobs"
            out = root / "result.tif"
            preview = root / "preview.ppm"
            budget = 96
            sources = [self.fixture] * 2

            def args(output, ram=budget, preview_out=preview):
                return self.bridge.develop_args(
                    sources, output, "tiff", 90, None, "average", 1, 1, preview_out, 320, 240,
                    fusion="denoise", work_root=work, ram_budget_mb=ram)

            with self.assertRaisesRegex(EngineError, "RAM budget"):
                self.bridge.collect(args(out, ram=16))
            self.assertFalse(out.exists())
            with self.assertRaisesRegex(EngineError, "cannot open TIFF output"):
                self.bridge.collect(args(root / "missing" / "out.tif"))
            self.assertFalse(list(root.rglob("*.part")))

            resumed = self.bridge.collect(args(out))
            self.assertGreater(resumed["bands"], 0)
            self.assertEqual(resumed["bands_resumed"], resumed["bands"])
            self.assertEqual(resumed["bands_rendered"], 0)
            fresh = root / "fresh.tif"
            proc = self.bridge.start(args(fresh))
            try:
                for line in proc.stdout:
                    if "denoise band 2/" in line:
                        break
                else:
                    self.fail("the running job never reached its second band")
                with self.assertRaisesRegex(EngineError, "work directory is busy"):
                    self.bridge.collect(args(root / "concurrent.tif"))
            finally:
                proc.kill()
                proc.wait(timeout=15)
                proc.stdout.close()
            self.assertFalse(fresh.exists())
            report = self.bridge.collect(args(fresh))
            self.assertEqual(report["frames_used"], 2)
            self.assertTrue(all(r["used"] for r in report["registration"]))
            self.assertGreater(report["bands_resumed"], 0)
            self.assertGreater(report["bands_rendered"], 0)
            self.assertEqual(report["bands_rendered"] + report["bands_resumed"], report["bands"])
            self.assertEqual(_tiff_size(out), (report["input_width"], report["input_height"]))
            self.assertEqual(hashlib.sha256(out.read_bytes()).digest(),
                             hashlib.sha256(fresh.read_bytes()).digest())
            self.assertLessEqual(max(_ppm_size(preview)), 320)
            self.assertGreater(report["memory"]["develop_peak"], 0)
            self.assertGreater(report["memory"]["peak_rss"], 0)
            self.assertLess(report["memory"]["peak_rss"], budget * (1 << 20))
            print(f" [96 MiB denoise: {report['memory']['peak_rss']} B peak RSS, "
                  f"{resumed['bands_resumed']} bands resumed]", end="", flush=True)

    def test_sln_superresolution_develops_actual_entries_at_150_percent(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            archive = root / "input.sln"
            self.bridge.collect(self.bridge.sln_export_args([self.fixture] * 2, archive))
            out = root / "sr.tif"
            report = self.bridge.collect(self.bridge.develop_args(
                [0, 1], out, "tiff", 90, None, "average", 1, 1, None,
                fusion="superres", sln=archive, sr_scale="1.5x",
                sr_backend="cpu", work_root=root / "jobs", ram_budget_mb=128))
            self.assertEqual(report["frames_used"], 2)
            self.assertEqual(_tiff_size(out), (report["input_width"] * 3 // 2,
                                              report["input_height"] * 3 // 2))
            self.assertGreater(report["memory"]["peak_rss"], 0)
            self.assertLess(report["memory"]["peak_rss"], 128 * (1 << 20))
            print(f" [128 MiB SR: {report['memory']['peak_rss']} B peak RSS, "
                  f"{report['width']}x{report['height']}]", end="", flush=True)
            self.assertFalse(list(root.rglob("*.part")))

    def test_develop_refuses_to_replace_its_raw_input(self):
        with tempfile.TemporaryDirectory() as td:
            source = Path(td) / "copy.CR2"
            shutil.copyfile(self.fixture, source)
            before = hashlib.sha256(source.read_bytes()).digest()
            with self.assertRaisesRegex(EngineError, "would replace one of its own sources"):
                self.bridge.collect(self.bridge.develop_args(
                    [source], source, "tiff", 90, None, "single", 1, 1, None))
            self.assertEqual(hashlib.sha256(source.read_bytes()).digest(), before)
