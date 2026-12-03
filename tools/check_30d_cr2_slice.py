#!/usr/bin/env python3
"""Offline EOS 30D slice proposal checks. Requires dcraw, numpy, rawpy and cc.

Use --arm for the arm-none-eabi-gcc / qemu-arm comparison. The work directory is
outside release and contains private derivatives. Use a fresh directory per run.
"""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import struct
import subprocess as sp

import numpy as np
import rawpy

ROOT = Path(__file__).resolve().parents[1]
ENGINE = ROOT / "engine" / "src"
STORED = (2360, 3596)
ACTIVE = (2334, 3504, 3)
CROP = (20, 84)
DESKTOP = "e25c033"


def run(cmd, **kwargs):
    return sp.run([str(p) for p in cmd], cwd=ROOT, timeout=180, check=True, **kwargs)


def build(path, *, source=None, desktop=False, arm=False):
    defines = ["-DSL_ENGINE_NO_HOST_IO"]
    inputs = [ROOT / "runtime/test_cr2_slice.c"]
    inputs += [ENGINE / f"{name}.c" for name in ("raw_dev", "cr2_meta", "lj92", "color", "image")]
    if desktop:
        # Native Windows worktrees store a Windows path in their .git pointer.
        windows_worktree = (ROOT / ".git").is_file() and re.match(
            r"gitdir: [A-Za-z]:", (ROOT / ".git").read_text(encoding="utf-8"))
        git = "git.exe" if windows_worktree else "git"
        for name in ("cr2_frame.c", "cr2_frame.h"):
            data = run([git, "show", f"{DESKTOP}:desktop/native/{name}"], stdout=sp.PIPE).stdout
            (path.parent / name).write_bytes(data)
        defines = ["-DSL_DESKTOP_REFERENCE", "-I", path.parent]
        inputs += [ENGINE / "cr2_decode.c", path.parent / "cr2_frame.c"]
    else:
        inputs += [source or ROOT / "runtime/sl_cr2src.c", ROOT / "runtime/sl_runtime.c"]
    cc = "arm-none-eabi-gcc" if arm else "cc"
    arch = ["-march=armv5te", "-marm", "-mfloat-abi=soft", "--specs=rdimon.specs",
            "-fno-pie", "-no-pie", "-Wl,--build-id=none"] if arm else []
    run([cc, *arch, "-O2", "-std=c99", "-ffunction-sections", "-fdata-sections",
         "-Wl,--gc-sections", "-I", ENGINE, "-I", ROOT / "runtime", "-I", ROOT / "gui",
         *defines, *inputs, "-lm", "-o", path])


def emit(cmd, path):
    with path.open("wb") as out:
        p = run(cmd, stdout=out, stderr=sp.PIPE, text=True)
    return p.stderr.strip()


def netpbm(path, magic, shape):
    with path.open("rb") as f:
        assert f.readline().strip() == magic
        w, h = map(int, f.readline().split())
        assert (h, w) == shape[:2]
        assert int(f.readline()) == 65535
        return np.frombuffer(f.read(), dtype=">u2").reshape(shape)


def same_bytes(a, b):
    with a.open("rb") as fa, b.open("rb") as fb:
        for block in iter(lambda: fa.read(65536), b""):
            if fb.read(len(block)) != block:
                return False
        return not fb.read(1)


def crop_ref(rgb, top, left):
    return rgb[CROP[0] - top:CROP[0] - top + ACTIVE[0],
               CROP[1] - left:CROP[1] - left + ACTIVE[1]]


def structure(rgb, srgb=False):
    h, w = (n // 8 * 8 for n in rgb.shape[:2])
    patch = rgb[:h, :w].astype(np.float32)
    if srgb:
        patch /= 255.0
        patch = np.where(patch <= 0.04045, patch / 12.92, ((patch + 0.055) / 1.055) ** 2.4)
    luma = patch @ np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)
    return np.log1p(luma.reshape(h // 8, 8, w // 8, 8).mean((1, 3)) *
                    (1024 if srgb else 1024 / 65535)).ravel()


def corr(a, b):
    return float(np.corrcoef(a, b)[0, 1])


def check_fixture(host, desktop, arm, fixture, out):
    out.mkdir()
    raw, rgb, ref = (out / n for n in ("sensor.u16", "portable.rgb", "desktop.rgb"))
    pgm, ppm = (out / n for n in ("dcraw.pgm", "dcraw.ppm"))
    raw_log = emit([host, "raw", fixture], raw)
    rgb_log = emit([host, "rgb", fixture], rgb)
    assert "3504x2334 crop=84,20" in rgb_log and "rows=2334 steps=4720" in rgb_log, rgb_log
    assert "rows=2360 steps=4720" in raw_log, raw_log
    emit([desktop, fixture], ref)
    emit(["dcraw", "-E", "-4", "-t", "0", "-c", fixture], pgm)
    emitted = np.memmap(raw, dtype="<u2", mode="r", shape=STORED)
    dcraw_raw = netpbm(pgm, b"P5", STORED)
    legacy = np.concatenate((dcraw_raw[:, :1798].ravel(), dcraw_raw[:, 1798:].ravel())).reshape(STORED)
    dc_delta = int(np.count_nonzero(emitted != dcraw_raw))
    legacy_delta = int(np.count_nonzero(legacy != dcraw_raw))
    assert dc_delta == 0 and legacy_delta > 0
    assert same_bytes(rgb, ref), "desktop developed RGB differs"
    with rawpy.imread(str(fixture)) as libraw:
        lib_delta = int(np.count_nonzero(libraw.raw_image != emitted))
        assert lib_delta == 0
        assert libraw.raw_pattern.tolist() == [[0, 1], [3, 2]]
        margins = (libraw.sizes.top_margin, libraw.sizes.left_margin)
        lib_rgb = libraw.postprocess(demosaic_algorithm=rawpy.DemosaicAlgorithm.LINEAR,
                                     use_camera_wb=True, no_auto_bright=True, output_bps=16,
                                     output_color=rawpy.ColorSpace.raw, gamma=(1, 1), user_flip=0)
    image = np.memmap(rgb, dtype=np.uint8, mode="r", shape=ACTIVE)
    level = structure(image, srgb=True)
    with fixture.open("rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    print(f"{fixture.name} RAW different dcraw={dc_delta} LibRaw={lib_delta} legacy={legacy_delta}, "
          f"RGB delta desktop=0, fixture sha256={digest}")
    if np.ptp(crop_ref(emitted, 0, 0)) > 0:
        emit(["dcraw", "-w", "-o", "0", "-q", "0", "-4", "-t", "0", "-c", fixture], ppm)
        dc_rgb = netpbm(ppm, b"P6", (2348, 3522, 3))
        # Deliberately move the two image halves to test the structure metric.
        swapped = structure(np.roll(image, ACTIVE[1] // 2, axis=1), srgb=True)
        for name, other in (("dcraw", dc_rgb), ("LibRaw", lib_rgb)):
            reference = structure(crop_ref(other, *margins))
            value, control = corr(level, reference), corr(swapped, reference)
            print(f"  {name} log-luma r={value:.5f}; half-swap r={control:.5f}")
            assert value > 0.97 and value - control > 0.2
    else:
        print("  Constant active RAW; RGB equality checked, structure correlation undefined")
    print("  RAW", raw_log)
    print("  RGB", rgb_log)
    if arm:
        # Keep emulated positional reads on the native filesystem of the run directory.
        arm_input = out / "arm-input.CR2"
        shutil.copyfile(fixture, arm_input)
        for mode, expected in (("raw", raw), ("rgb", rgb)):
            target = out / f"arm-{mode}"
            print("  ARM", mode, emit(["qemu-arm", "-cpu", "arm926", arm, mode, arm_input], target))
            assert same_bytes(target, expected), f"ARM differs from host in {mode}"
        arm_input.unlink()


def controls(host, fixture, out):
    data = fixture.read_bytes()

    def ifd(offset):
        return {struct.unpack_from("<H", data, p)[0]: p for p in
                range(offset + 2, offset + 2 + 12 * struct.unpack_from("<H", data, offset)[0], 12)}

    def pointer(entry):
        return struct.unpack_from("<I", data, entry + 8)[0]

    raw_ifd = ifd(struct.unpack_from("<I", data, 12)[0])
    tiff = ifd(struct.unpack_from("<I", data, 4)[0])
    maker = ifd(pointer(ifd(pointer(tiff[0x8769]))[0x927C]))
    strip = pointer(raw_ifd[0x111])
    length = pointer(raw_ifd[0x117])
    slices = pointer(raw_ifd[0xC640])
    sensor = pointer(maker[0xE0])

    def reject(label, content, want):
        mutant = out / f"{label}.CR2"
        mutant.write_bytes(content)
        p = sp.run([host, "rgb", mutant], stdout=sp.DEVNULL, stderr=sp.PIPE, text=True, timeout=30)
        assert p.returncode == 1 and want in p.stderr, (label, p.returncode, p.stderr)
        print(f"  rejected {label}: {p.stderr.strip()}")

    def replace(offset, value, n=2):
        return data[:offset] + value.to_bytes(n, "little") + data[offset + n:]

    reject("bad-slice-width", replace(slices + 2, 1796), "probe=-7")
    reject("short-slice-tag", replace(raw_ifd[0xC640] + 4, 2, 4), "probe=-7")
    reject("wrong-slice-type", replace(raw_ifd[0xC640] + 2, 4), "probe=-7")
    reject("extra-slice", replace(slices, 2), "probe=-7")
    reject("bad-active-area", replace(sensor + 14, 4000), "probe=-7")
    sos = data.index(b"\xff\xda", strip)
    reject("wrong-scan-table", replace(sos + 8, 0, 1), "probe=-1")
    reject("truncated-strip", data[:strip + length // 2], "status=-7")
    reject("missing-eoi", replace(strip + length - 1, 0, 1), "rows=2333")
    # EOI is still in the file, outside the declared RAW strip.
    reject("short-strip-bound", replace(raw_ifd[0x117] + 8, length - 1, 4), "status=-7")
    p = sp.run([host, "rgb", fixture, "io"], stdout=sp.DEVNULL, stderr=sp.PIPE, text=True, timeout=30)
    assert p.returncode == 1 and "status=-4" in p.stderr
    print("  propagated positional-read I/O failure")
    short = out / "short-read.u16"
    print("  7-byte reads", emit([host, "raw", fixture, "7"], short))
    assert same_bytes(short, out / "sensor.u16")

    source = (ROOT / "runtime/sl_cr2src.c").read_text(encoding="utf-8")
    controls = (
        ("predictor-reset", "if (st == SL_OK) s->primed++;",
         "if (st == SL_OK && ++s->primed == stored_h) right->vpred[0] = 2048;", "raw", "sensor.u16"),
        ("phase-shift", "s->slice_width = h->width;",
         "s->crop_y++; s->slice_width = h->width;", "rgb", "desktop.rgb"),
        ("split-placement", "row ? row + s->slice_width : NULL", "row", "raw", "sensor.u16"),
    )
    for name, old, new, mode, expected in controls:
        assert source.count(old) == 1
        c_file, exe = out / f"{name}.c", out / name
        c_file.write_text(source.replace(old, new), encoding="utf-8")
        build(exe, source=c_file)
        result = out / f"{name}.bin"
        with result.open("wb") as f:
            p = sp.run([exe, mode, fixture], stdout=f, stderr=sp.PIPE, timeout=30)
        assert p.returncode in (0, 1)
        assert p.returncode == 1 or not same_bytes(result, out / expected), name
        print(f"  oracle rejected {name} decoder mutant")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--arm", action="store_true")
    ap.add_argument("work", type=Path)
    ap.add_argument("fixtures", nargs="+", type=Path)
    args = ap.parse_args()
    out = args.work.resolve()
    out.mkdir(parents=True)
    host, desktop = out / "portable", out / "desktop"
    arm = out / "portable.elf" if args.arm else None
    print(f"LibRaw {rawpy.libraw_version} via rawpy {rawpy.__version__}")
    build(host)
    build(desktop, desktop=True)
    if arm:
        build(arm, arm=True)
    for i, path in enumerate(args.fixtures):
        check_fixture(host, desktop, arm if i == 0 else None, path.resolve(), out / path.stem)
    controls(host, args.fixtures[0].resolve(), out / args.fixtures[0].stem)


if __name__ == "__main__":
    main()
