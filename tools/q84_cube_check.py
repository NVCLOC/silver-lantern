#!/usr/bin/env python3
"""Exercise full SL3D preview, fast/full exports and failure cleanup on ARM926."""
import argparse
from pathlib import Path
import struct
import tempfile
from time import perf_counter

import numpy as np
from PIL import Image

from q8_lab_check import make_card, ppm, run, sha


def test_cube(n):
    # Cross-channel, nonlinear synthetic control. Every lattice vertex is present.
    axis = np.rint(np.linspace(0, 255, n)).astype(np.uint32)
    r, g, b = np.meshgrid(axis, axis, axis, indexing="ij")
    rgb = np.stack((155 + g * b // 700, 8 + b * r // 1200, 38 + r * g // 750), axis=-1)
    return struct.pack("<4sHH", b"SL3D", n, 0) + rgb.astype(np.uint8).tobytes()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("build", type=Path)
    ap.add_argument("cr2", type=Path)
    ap.add_argument("--baseline", type=Path, help="Q8.3c build directory with ARM runner")
    ap.add_argument("--look", type=Path, help="additional prepared SL3D file to time in AUTO")
    ap.add_argument("--bayer-control", type=Path, help="Q8_MUTANT=SWAP_BAYER build with ARM runner")
    args = ap.parse_args()
    original_hash = sha(args.cr2)

    with tempfile.TemporaryDirectory(prefix="sl-q84-") as tmp:
        work = Path(tmp)

        def card(name, cube=None):
            root = work / name
            make_card(root, {"IMG_0002.CR2": args.cr2})
            if cube is not None:
                (root / "SL/LOOK.SL3").write_bytes(cube)
            return root

        def render(name, build, *, cube=None, script=None, extra=(), size, dump=None):
            root = card(name, cube)
            start = perf_counter()
            info = run(build, root, script, extra=extra, dump=dump, jobs="L" if script else "D")
            seconds = perf_counter() - start
            jpg = root / "SL/S0002_00.JPG"
            assert info["status"] == 0 and jpg.is_file(), info
            assert sha(root / "DCIM/100CANON/IMG_0001.JPG") == sha(jpg)
            assert sha(root / "DCIM/100CANON/IMG_0002.CR2") == original_hash
            if build == args.build:
                thumbnail = (root / "SL/S0002_00.THM").read_bytes()
                extension = struct.unpack_from("<I", thumbnail, 12)[0]
                assert extension == (0 if "--luma-only" in extra else 0x31565559)
            with Image.open(jpg) as im:
                assert im.size == size
                exif = im.getexif().get_ifd(34665)
                assert (exif[40962], exif[40963]) == size
                rgb = np.asarray(im)
            print(f"PASS {name}: {size[0]}x{size[1]}, {seconds:.2f} s ARM926 qemu wall, "
                  f"{info['high_water']} B arena, {info['stack_peak']} B stack", flush=True)
            return jpg.read_bytes(), rgb, seconds

        full = (3504, 2334)
        fast = (1752, 1167)
        standard, full_rgb, _ = render("standard-full", args.build, size=full)
        if args.baseline:
            baseline, _, _ = render("baseline-full", args.baseline, size=full)
            assert baseline == standard, "default full-resolution rendering changed"
        for n in (17, 33, 65):
            dump = work / f"preview-{n}"
            _, actual, _ = render(f"cube-{n}-auto", args.build, cube=test_cube(n),
                                  script="0ES", size=fast, dump=dump)
            expected = 0.99 * actual.shape[0] * actual.shape[1]
            assert (actual[:, :, 0] > actual[:, :, 1] + 45.0).sum() > expected
            for prefix in ("pv", "disp"):
                previews = sorted(dump.glob(f"{prefix}_*.ppm"))
                assert len(previews) == 2 and np.abs(
                    ppm(previews[0]).astype(float) - ppm(previews[1])
                ).mean() > 12, f"cube preview was ignored in {prefix}"
        render("cube-65-full", args.build, cube=test_cube(65), script="ES",
               extra=("--full",), size=full)
        box = np.asarray(Image.fromarray(full_rgb).resize(fast, Image.Resampling.BOX)).astype(float)
        _, fast_rgb, _ = render("standard-fast", args.build, extra=("--fast",), size=fast)
        mae = np.abs(fast_rgb - box).mean()
        assert mae < 8, f"Bayer binning mean absolute RGB error {mae:.2f}"
        print(f"PASS Bayer binning vs box-downsampled full developed JPEG: {mae:.2f} RGB codes")
        if args.bayer_control:
            _, wrong, _ = render("bayer-control", args.bayer_control, extra=("--fast",), size=fast)
            wrong_mae = np.abs(wrong - box).mean()
            assert wrong_mae > mae + 2 and wrong_mae > 2 * mae, f"Bayer control passed with {wrong_mae:.2f} error"
            print(f"PASS Bayer negative control rejected: {wrong_mae:.2f} RGB codes")
        if args.look:
            render("actual-look-auto", args.build, cube=args.look.read_bytes(), script="ES", size=fast)
        render("luma-fallback", args.build, extra=("--fast", "--luma-only"), size=fast)

        for label, cube in (
            ("wrong-magic", b"FAIL" + test_cube(17)[4:]),
            ("unknown-flags", struct.pack("<4sHH", b"SL3D", 17, 1) + test_cube(17)[8:]),
            ("out-of-range-size", struct.pack("<4sHH", b"SL3D", 66, 0) + test_cube(17)[8:]),
            ("short-table", test_cube(33)[:-1]),
            ("trailing-data", test_cube(65) + b"\x00"),
        ):
            root = card(label, cube)
            info = run(args.build, root, None, opts="E01200000", jobs="D")
            assert info["status"] == 0x114 and info["open_fds"] == info["open_dirs"] == 0, info
            assert [p.name for p in (root / "SL").iterdir()] == ["LOOK.SL3"]
            assert sha(root / "DCIM/100CANON/IMG_0002.CR2") == original_hash
            print(f"PASS rejected {label} without output", flush=True)
        root = card("lost-opening-cube", test_cube(65))
        info = run(args.build, root, None, opts="E01200000", jobs="D", extra=("--lose-cube-open",))
        assert info["status"] == 0x108 and info["after_loss"] == 0, info
        assert [p.name for p in (root / "SL").iterdir()] == ["LOOK.SL3"]
        print("PASS lost opening LOOK.SL3 with zero further CF calls", flush=True)
        root = card("second-preview-refused", test_cube(17))
        info = run(args.build, root, "0ES", extra=("--block-second-paint",))
        assert info["status"] == 0x113 and info["palette_restored"] == 1, info
        assert info["palette_calls"] == 2 and info["commit"] == 0, info
        assert [p.name for p in (root / "SL").iterdir()] == ["LOOK.SL3"]
        print("PASS failed second repaint restored the first palette and refused SET", flush=True)
        root = card("stock-palette-at-set")
        info = run(args.build, root, "0S", extra=("--replace-palette-before-set",))
        assert info["status"] == 0x113 and info["commit"] == 0, info
        assert info["palette_calls"] == 1 and not any((root / "SL").iterdir()), info
        print("PASS SET after Canon replaced the preview palette was refused", flush=True)


if __name__ == "__main__":
    main()
