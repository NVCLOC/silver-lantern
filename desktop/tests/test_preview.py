"""Registered preview regression tests.

The synthetic proxies exercise known translation, a local moving patch and the
transform cache without needing a camera or a RAW fixture. The integration
class uses a genuine EOS 30D CR2 from the private artifacts directory (or
``SL_TEST_CR2``), builds a real reduced-resolution proxy through the engine,
and compares the recipe preview numerically with the final rendered preview.
"""

from __future__ import annotations

import math
import os
import tempfile
import unittest
from pathlib import Path

from desktop.darkroom import paths
from desktop.darkroom import preview as preview_mod
from desktop.darkroom.engine import Bridge

W, H = 640, 480


def _fixture() -> Path | None:
    env = os.environ.get("SL_TEST_CR2")
    if env and Path(env).is_file():
        return Path(env)
    candidate = paths.repo_root() / "artifacts" / "fixtures" / "canonraw" / "IMG_8676.CR2"
    return candidate if candidate.is_file() else None


def _write_ppm(path: Path, w: int, h: int, data: bytes) -> None:
    path.write_bytes(b"P6\n%d %d\n255\n" % (w, h) + data)


def _read_ppm(path: Path) -> tuple[int, int, bytes]:
    raw = path.read_bytes()
    magic, rest = raw.split(b"\n", 1)
    assert magic.strip() == b"P6"
    dims, rest = rest.split(b"\n", 1)
    while dims.startswith(b"#"):
        dims, rest = rest.split(b"\n", 1)
    w, h = map(int, dims.split())
    maxv, data = rest.split(b"\n", 1)
    assert int(maxv) == 255
    assert len(data) == w * h * 3
    return w, h, data


def _synth(w: int = W, h: int = H) -> bytes:
    out = bytearray(w * h * 3)
    for y in range(h):
        for x in range(w):
            r = int(70 + 80 * math.sin(x * 0.061) + 45 * math.sin(y * 0.037))
            g = int(80 + 65 * math.sin((x + y) * 0.045) + 40 * math.cos(x * 0.021))
            b = int(60 + 75 * math.cos((x - y) * 0.032) + 35 * math.sin(y * 0.073))
            # hard edges make local-motion tiles measurable
            if (x // 37 + y // 29) % 3 == 0:
                r, g, b = r + 45, g - 25, b + 35
            # Aperiodic per-pixel detail: the sinusoidal fields alone have
            # several equally good matches for a small shift.
            n = (x * 1103515245 + y * 12345 + (x * y) * 2654435761) & 0xFFFF
            r += (n >> 8) % 23 - 11
            g += (n >> 4) % 23 - 11
            b += n % 23 - 11
            i = (y * w + x) * 3
            out[i] = max(0, min(255, r))
            out[i + 1] = max(0, min(255, g))
            out[i + 2] = max(0, min(255, b))
    return bytes(out)


def _shift(data: bytes, w: int, h: int, dx: int, dy: int) -> bytes:
    out = bytearray(len(data))
    for y in range(h):
        sy = max(0, min(h - 1, y - dy))
        for x in range(w):
            sx = max(0, min(w - 1, x - dx))
            si = (sy * w + sx) * 3
            di = (y * w + x) * 3
            out[di:di + 3] = data[si:si + 3]
    return bytes(out)


def _crop(data: bytes, w: int, h: int, left: int, top: int,
          right: int, bottom: int) -> tuple[int, int, bytes]:
    out = bytearray()
    for y in range(top, bottom):
        start = (y * w + left) * 3
        out += data[start:start + (right - left) * 3]
    return right - left, bottom - top, bytes(out)


def _mae(a: bytes, b: bytes, w: int, h: int, border: int = 0,
         mask: bytes | None = None) -> float:
    total = 0
    count = 0
    for y in range(border, h - border):
        for x in range(border, w - border):
            if mask is not None:
                mi = (y * w + x) * 3
                if mask[mi] < 128:
                    continue
            i = (y * w + x) * 3
            total += abs(a[i] - b[i]) + abs(a[i + 1] - b[i + 1]) + abs(a[i + 2] - b[i + 2])
            count += 3
    return total / max(1, count)


def _gradient(data: bytes, w: int, h: int, border: int = 8) -> float:
    total = 0
    count = 0
    for y in range(border, h - border):
        for x in range(border, w - border):
            i = (y * w + x) * 3
            j = (y * w + x + 1) * 3
            total += abs(data[i] - data[j]) + abs(data[i + 1] - data[j + 1]) + abs(data[i + 2] - data[j + 2])
            count += 1
    return total / max(1, count)


class PreviewKeyTests(unittest.TestCase):
    def test_cache_key_tracks_proxy_identity_and_reference(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            a = root / "a.ppm"
            b = root / "b.ppm"
            a.write_bytes(b"a")
            b.write_bytes(b"b")
            first = preview_mod.registration_key([a, b], 0)
            self.assertNotEqual(first, preview_mod.registration_key([a, b], 1))
            self.assertNotEqual(first, preview_mod.registration_key([a, b], 0, 320))
            a.write_bytes(b"a2")
            self.assertNotEqual(first, preview_mod.registration_key([a, b], 0))
            self.assertEqual(preview_mod.registration_cache_path(root, [a, b], 0).suffix, ".txt")

    def test_preview_names_are_distinct_per_recipe_and_inspection(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            recipe = preview_mod.preview_files(root, 0x1234, "sequence")
            inspect = preview_mod.preview_files(root, 0x1234, "sequence",
                                                inspect="7488795:175000:abcdef")
            self.assertEqual(len({recipe.after, recipe.before, recipe.mask,
                                  inspect.after, inspect.before, inspect.mask}), 6)
            # CR2 fingerprints contain ':' and must not leak into a file name.
            self.assertNotIn(":", inspect.after.name)


class SyntheticRegistrationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.bridge = Bridge()
        cls.bridge.ensure_built()

    def test_known_shift_is_registered_and_cache_is_reused(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            ref_data = _synth()
            src_data = _shift(ref_data, W, H, 6, -4)
            ref = root / "ref.ppm"
            src = root / "src.ppm"
            _write_ppm(ref, W, H, ref_data)
            _write_ppm(src, W, H, src_data)
            out = root / "preview.ppm"
            before = root / "before.ppm"
            mask = root / "mask.ppm"
            cache = root / "reg.txt"

            args = self.bridge.preview_args(
                [ref, src], out, None, "average", 1.0, 7, W, H,
                fusion="denoise", before_out=before, mask_out=mask, reg_cache=cache)
            result = self.bridge.collect(args)
            self.assertEqual(result["registered"], 1)
            self.assertEqual(result["frames_used"], 2)
            self.assertEqual(result["cached"], 0)
            first_before = before.read_bytes()
            regs = result["registration"]
            self.assertAlmostEqual(regs[1]["dx"], 6.0, delta=0.5)
            self.assertAlmostEqual(regs[1]["dy"], -4.0, delta=0.5)
            self.assertTrue(cache.is_file())

            _, _, reg_pixels = _read_ppm(before)
            registered_err = _mae(reg_pixels, ref_data, W, H, border=32)
            self.assertLess(registered_err, 2.0)
            self.assertGreater(_gradient(reg_pixels, W, H),
                               _gradient(_shift(src_data, W, H, -6, 4), W, H))

            blend_out = root / "blend.ppm"
            blend_before = root / "blend-before.ppm"
            blend = self.bridge.collect(self.bridge.preview_args(
                [ref, src], blend_out, None, "average", 1.0, 7, W, H,
                fusion="blend", before_out=blend_before))
            self.assertEqual(blend["registered"], 0)
            _, _, unaligned = _read_ppm(blend_before)
            self.assertGreater(_mae(unaligned, ref_data, W, H, border=32),
                               registered_err + 5.0)

            cached = self.bridge.collect(args)
            self.assertEqual(cached["cached"], 1)
            self.assertEqual(cached["registration"], regs)
            self.assertEqual(before.read_bytes(), first_before)

            # Display bounds change the output size, not the proxy registration.
            resized = self.bridge.collect(self.bridge.preview_args(
                [ref, src], root / "small.ppm", None, "average", 1.0, 7, 480, 360,
                fusion="denoise", before_out=root / "small-before.ppm",
                reg_cache=cache))
            self.assertEqual(resized["cached"], 1)
            self.assertEqual(resized["registration"], regs)
            self.assertEqual((resized["width"], resized["height"]), (480, 360))
            self.assertEqual((resized["work_width"], resized["work_height"]), (W, H))

            cache.write_text("not a registration cache\n", encoding="utf-8")
            recomputed = self.bridge.collect(args)
            self.assertEqual(recomputed["cached"], 0)
            self.assertEqual(recomputed["frames_used"], 2)

    def test_film_overrides_reuse_transforms_and_never_touch_the_before_image(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            ref = root / "ref.ppm"
            src = root / "src.ppm"
            ref_data = _synth()
            _write_ppm(ref, W, H, ref_data)
            _write_ppm(src, W, H, _shift(ref_data, W, H, 4, 3))
            cache = root / "reg.txt"
            profile = paths.profiles_dir() / "portra400.film"
            out1 = root / "a.ppm"
            before1 = root / "a-before.ppm"
            out2 = root / "b.ppm"
            before2 = root / "b-before.ppm"

            base = {"grain_intensity": 0.0, "grain_size": 1.0, "halation_intensity": 0.0,
                    "bloom": 0.0, "push_pull": 0.0, "saturation": 1.0, "contrast": 1.0}
            first = self.bridge.collect(self.bridge.preview_args(
                [ref, src], out1, profile, "average", 1.0, 3, W, H, base,
                fusion="denoise", before_out=before1, mask_out=root / "m.ppm",
                reg_cache=cache))
            self.assertEqual(first["cached"], 0)
            hotter = dict(base, push_pull=1.4, saturation=1.3, contrast=1.2)
            second = self.bridge.collect(self.bridge.preview_args(
                [ref, src], out2, profile, "average", 1.0, 3, W, H, hotter,
                fusion="denoise", before_out=before2, mask_out=root / "m2.ppm",
                reg_cache=cache))
            self.assertEqual(second["cached"], 1)
            self.assertEqual(second["registration"], first["registration"])
            self.assertEqual(before1.read_bytes(), before2.read_bytes())
            self.assertNotEqual(out1.read_bytes(), out2.read_bytes())

    def test_local_motion_mask_excludes_the_moving_patch(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            ref_data = _synth()
            global_shift = _shift(ref_data, W, H, 3, 2)
            moving = _shift(ref_data, W, H, 16, -10)
            patch = bytearray(global_shift)
            for y in range(190, 290):
                for x in range(270, 370):
                    i = (y * W + x) * 3
                    patch[i:i + 3] = moving[i:i + 3]
            ref = root / "ref.ppm"
            src = root / "src.ppm"
            _write_ppm(ref, W, H, ref_data)
            _write_ppm(src, W, H, bytes(patch))
            out = root / "preview.ppm"
            before = root / "before.ppm"
            mask = root / "mask.ppm"
            result = self.bridge.collect(self.bridge.preview_args(
                [ref, src], out, None, "average", 1.0, 7, W, H,
                fusion="denoise", before_out=before, mask_out=mask,
                reg_cache=root / "reg.txt"))
            self.assertEqual(result["frames_used"], 2)
            self.assertGreater(sum(x["moving_tiles"] for x in result["registration"]), 0)
            _, _, mask_data = _read_ppm(mask)
            masked = sum(1 for v in mask_data[0::3] if v > 128)
            self.assertGreater(masked, 0)
            _, _, reg_pixels = _read_ppm(before)
            self.assertLess(_mae(reg_pixels, ref_data, W, H, mask=mask_data), 0.5)

            blend_before = root / "blend-before.ppm"
            self.bridge.collect(self.bridge.preview_args(
                [ref, src], root / "blend.ppm", None, "average", 1.0, 7, W, H,
                fusion="blend", before_out=blend_before))
            _, _, blend_pixels = _read_ppm(blend_before)
            self.assertGreater(_mae(blend_pixels, ref_data, W, H, mask=mask_data), 5.0)


@unittest.skipUnless(_fixture(), "no CR2 fixture (set SL_TEST_CR2)")
class RealRawPreviewTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.bridge = Bridge()
        cls.bridge.ensure_built()
        cls.fixture = _fixture()
        cls.profile = paths.profiles_dir() / "portra400.film"

    def test_real_proxy_registers_and_recipe_preview_matches_final_render(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            cache = root / "proxy.ppm"
            meta = self.bridge.collect(self.bridge.cache_args(self.fixture, cache, 800, 600))
            cw, ch = meta["width"], meta["height"]
            _, _, proxy = _read_ppm(cache)

            # Crop a shared interior after shifting: the clamped border of a
            # synthetic shift is scene content that no handheld frame would
            # share, and would legitimately register as local motion.
            shifted_data = _shift(proxy, cw, ch, 5, -3)
            rw, rh, ref_crop = _crop(proxy, cw, ch, 12, 12, cw - 12, ch - 12)
            _, _, src_crop = _crop(shifted_data, cw, ch, 12, 12, cw - 12, ch - 12)
            ref = root / "ref-crop.ppm"
            shifted = root / "shifted.ppm"
            _write_ppm(ref, rw, rh, ref_crop)
            _write_ppm(shifted, rw, rh, src_crop)
            reg = self.bridge.collect(self.bridge.preview_args(
                [ref, shifted], root / "reg.ppm", None, "average", 1.0, 11,
                rw, rh, fusion="denoise", before_out=root / "reg-before.ppm",
                mask_out=root / "reg-mask.ppm", reg_cache=root / "reg.txt"))
            self.assertEqual(reg["frames_used"], 2)
            self.assertAlmostEqual(reg["registration"][1]["dx"], 5.0, delta=0.6)
            self.assertAlmostEqual(reg["registration"][1]["dy"], -3.0, delta=0.6)
            _, _, reg_pixels = _read_ppm(root / "reg-before.ppm")
            self.assertLess(_mae(reg_pixels, ref_crop, rw, rh, border=24), 2.5)

            overrides = {"grain_intensity": 0.0, "grain_size": 1.0,
                         "halation_intensity": 0.0, "bloom": 0.0,
                         "push_pull": 0.3, "saturation": 1.1, "contrast": 1.05}
            preview_out = root / "recipe.ppm"
            preview_before = root / "recipe-before.ppm"
            self.bridge.collect(self.bridge.preview_args(
                [cache], preview_out, self.profile, "single", 1.0, 5, 480, 360,
                overrides, fusion="blend", before_out=preview_before))

            final = root / "final.tif"
            final_preview = root / "final-preview.ppm"
            developed = self.bridge.collect(self.bridge.develop_args(
                [self.fixture], final, "tiff", 90, self.profile, "single", 1.0, 5,
                final_preview, 480, 360, overrides))
            self.assertGreater(developed["width"], 0)
            pw, ph, preview_pixels = _read_ppm(preview_out)
            fw, fh, final_pixels = _read_ppm(final_preview)
            self.assertEqual((pw, ph), (fw, fh))
            mean = _mae(preview_pixels, final_pixels, pw, ph, border=2)
            p99 = _percentile_abs(preview_pixels, final_pixels, 99.0)
            worst = _percentile_abs(preview_pixels, final_pixels, 99.5)
            print(f" [real CR2 preview/final: mean {mean:.3f}, p99 {p99}, "
                  f"p99.5 {worst} sRGB codes]", end="", flush=True)
            self.assertLess(mean, 2.5)
            self.assertLess(p99, 28)
            # The proxy averages before the nonlinear film curve, so a few
            # high-contrast edge codes can differ more than the tail gate.
            self.assertLess(worst, 48)
            _, _, before_pixels = _read_ppm(preview_before)
            self.assertGreater(_mae(before_pixels, preview_pixels, pw, ph), 1.0)

    def test_hdr_preview_matches_the_hdr_export(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            p1 = root / "p1.ppm"
            p2 = root / "p2.ppm"
            self.bridge.collect(self.bridge.cache_args(self.fixture, p1, 800, 600))
            self.bridge.collect(self.bridge.cache_args(self.fixture, p2, 800, 600))
            overrides = {"grain_intensity": 0.0, "halation_intensity": 0.0, "bloom": 0.0,
                         "push_pull": 0.2, "contrast": 1.05}
            preview_out = root / "hdr-preview.ppm"
            self.bridge.collect(self.bridge.preview_args(
                [p1, p2], preview_out, self.profile, "average", 1.0, 13, 480, 360,
                overrides, fusion="hdr", before_out=root / "hdr-before.ppm",
                mask_out=root / "hdr-mask.ppm", reg_cache=root / "hdr-reg.txt",
                reference=0, film_engine="advanced", look="neutral",
                hdr_tonemap="reinhard", hdr_white=4.0, hdr_deghost=True))
            final_preview = root / "hdr-final-preview.ppm"
            developed = self.bridge.collect(self.bridge.develop_args(
                [self.fixture, self.fixture], root / "hdr-final.tif", "tiff", 90,
                self.profile, "average", 1.0, 13, final_preview, 480, 360, overrides,
                fusion="hdr", reference=0, ram_budget_mb=256, work_root=root / "work",
                film_engine="advanced", look="neutral",
                hdr_tonemap="reinhard", hdr_white=4.0, hdr_deghost=True))
            self.assertEqual(developed["fusion"], "hdr")
            self.assertEqual(developed["frames_used"], 2)
            pw, ph, a = _read_ppm(preview_out)
            fw, fh, b = _read_ppm(final_preview)
            self.assertEqual((pw, ph), (fw, fh))
            mean = _mae(a, b, pw, ph, border=2)
            p99 = _percentile_abs(a, b, 99.0)
            print(f" [real CR2 HDR preview/final: mean {mean:.3f}, p99 {p99} sRGB codes]",
                  end="", flush=True)
            self.assertLess(mean, 4.0)
            self.assertLess(p99, 40)

    def test_unaligned_preview_still_matches_the_blend_export(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            cache = root / "proxy.ppm"
            self.bridge.collect(self.bridge.cache_args(self.fixture, cache, 640, 480))
            preview_out = root / "preview.ppm"
            overrides = {"grain_intensity": 0.0, "halation_intensity": 0.0, "bloom": 0.0}
            self.bridge.collect(self.bridge.preview_args(
                [cache], preview_out, self.profile, "single", 1.0, 9, 320, 240,
                overrides, fusion="blend"))
            final_preview = root / "final-preview.ppm"
            self.bridge.collect(self.bridge.develop_args(
                [self.fixture], root / "final.tif", "tiff", 90, self.profile,
                "single", 1.0, 9, final_preview, 320, 240, overrides))
            pw, ph, a = _read_ppm(preview_out)
            fw, fh, b = _read_ppm(final_preview)
            self.assertEqual((pw, ph), (fw, fh))
            self.assertLess(_mae(a, b, pw, ph, border=2), 2.5)


def _percentile_abs(a: bytes, b: bytes, percentile: float) -> int:
    diffs = sorted(abs(x - y) for x, y in zip(a[::3], b[::3]))
    if not diffs:
        return 0
    index = min(len(diffs) - 1, int(len(diffs) * percentile / 100.0))
    return diffs[index]
