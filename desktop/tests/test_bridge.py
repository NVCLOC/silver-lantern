from __future__ import annotations

import os
import struct
import tempfile
import unittest
from pathlib import Path

from desktop.darkroom import paths
from desktop.darkroom.engine import Bridge, EngineError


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
