"""Live View film preview check: the exact ENGINE.BIN's Q8_OP_LV_FILM under qemu-arm.

A Live View frame is Canon's rendering of the scene; Q8's STD rendering is the model of it
(fitted to Canon's in-camera JPEGs). So for each genuine EOS 30D CR2:

  1. the module's own Develop Lab (runner job L) renders the photo under all 14 stocks;
  2. the STD render, converted to a full-range YUV 4:2:2 frame, stands in for a Live View
     frame and goes through Q8_OP_LV_FILM (runner job F) with each stock selected;
  3. the filtered frame must match the Lab's render of that stock (both compared in 4:2:2,
     so chroma subsampling is not counted).

Checks:
  P1 STD is identity     : STD's filtered frame stays within 1.5 codes mean of its input.
  P2 stocks match the Lab: each stock within MEAN_MAX codes mean (p99 within P99_MAX), and,
                           where the stock moves the photo by at least MIN_MOVE codes mean, at
                           least 2.5x closer to the Lab render than the unfiltered frame is.
                           SPATIAL stocks (CINE800T) carry halation/bloom in the Lab render, which
                           a per-pixel table cannot reproduce: their error is reported, not gated.
  P3 monochrome stocks   : TRI-X, HP5+, DELTA32 and TMAX32 output carries no chroma variation.
  P4 option and cache    : with the Film preview option off the frame is untouched (control);
                           the first call fits (2), the second reuses the table (1) with
                           identical output; a misaligned work buffer is refused.
  P5 negative control    : the wrong stock's output must miss the Lab render (>= 3x the error).

Timings are qemu-arm wall clock on the host, not camera timings.
Usage (WSL): python3 tools/lv_film_check.py CR2 [CR2 ...] [--build DIR]
GPLv2. Part of Silver Lantern.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
STOCKS = ["STD", "PORTRA", "EKTAR", "GOLD", "TRI-X", "VELVIA", "CINE800T", "PORT160",
          "PROVIA", "SUPERIA", "UMAX400", "HP5+", "DELTA32", "TMAX32"]
MONO = {"TRI-X", "HP5+", "DELTA32", "TMAX32"}
OPTS = "001200000"            # STD, grain off, HILIGHT STD, CONTR 0
MEAN_MAX, P99_MAX = 3.5, 24
MIN_MOVE = 5.0                # below this the stock barely changes the photo: no ratio test
SPATIAL = {"CINE800T"}


def build(out):
    env = dict(os.environ, OUT=str(out))
    env.pop("Q8_MUTANT", None)
    subprocess.run(["bash", "payload/q7/build.sh"], cwd=ROOT, env=env, check=True,
                   stdout=subprocess.DEVNULL)
    subprocess.run(["arm-linux-gnueabi-gcc", "-Wall", "-Wextra", "-Werror", "-march=armv5te", "-marm",
                    "-O2", "-static", f"-I{out}", "-Ipayload/q7", "-Iruntime",
                    "payload/q7/test_develop.c", "payload/q7/module.c", "-o", str(out / "runner")],
                   cwd=ROOT, check=True)


def runner(b, card, opts, *extra):
    cmd = ["qemu-arm", "-cpu", "arm926", str(b / "runner"), str(b / "SL/ENGINE.BIN"), str(card), opts,
           "--ui", "--syms", str(b / "engine.syms"), *extra]
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=1800)
    lines = [ln for ln in r.stdout.splitlines() if ln.startswith("job=")]
    assert lines, (r.returncode, r.stdout, r.stderr)
    return dict(tok.split("=", 1) for tok in lines[-1].split() if "=" in tok)


def read_ppm(path):
    data = path.read_bytes()
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return np.frombuffer(parts[3], np.uint8)[: w * h * 3].reshape(h, w, 3).astype(np.float64)


def to_yuyv(rgb):
    """Full-range BT.601 YUV 4:2:2, chroma of each pair averaged (Y0 U Y1 V)."""
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    y = 0.299 * r + 0.587 * g + 0.114 * b
    u = 128 + 0.564 * (b - y)
    v = 128 + 0.713 * (r - y)
    out = np.empty(rgb.shape[:2] + (2,), np.float64)
    out[..., 0] = y
    uu = (u[:, 0::2] + u[:, 1::2]) / 2
    vv = (v[:, 0::2] + v[:, 1::2]) / 2
    out[:, 0::2, 1] = uu
    out[:, 1::2, 1] = vv
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


def from_yuyv(frame):
    f = frame.astype(np.float64)
    y = f[..., 0]
    u = np.repeat(f[:, 0::2, 1], 2, axis=1) - 128
    v = np.repeat(f[:, 1::2, 1], 2, axis=1) - 128
    rgb = np.stack([y + 1.402 * v, y - 0.344136 * u - 0.714136 * v, y + 1.772 * u], -1)
    return np.clip(np.rint(rgb), 0, 255)


def err(a, b):
    d = np.abs(a - b)
    return float(d.mean()), int(np.percentile(d, 99))


def check_photo(b, cr2, work):
    card = work / "card"
    shutil.rmtree(card, ignore_errors=True)
    (card / "DCIM/100CANON").mkdir(parents=True)
    (card / "SL").mkdir()
    shutil.copyfile(cr2, card / "DCIM/100CANON" / cr2.name)
    dump = work / "dump"
    shutil.rmtree(dump, ignore_errors=True)
    dump.mkdir()
    lab = runner(b, card, OPTS, "--jobs", "L", "--lab", "0123456789ABCDM", "--dump", str(dump))
    assert lab["status"] == "0" or lab["act"] == "L", lab
    renders = {}
    for s, name in enumerate(STOCKS):
        files = sorted(dump.glob(f"pv_*_{s:X}.ppm"))
        assert files, f"Lab did not render {name}"
        renders[name] = read_ppm(files[-1])
    frame = to_yuyv(renders["STD"])
    src = work / "lv_in.yuv"
    src.write_bytes(frame.tobytes())
    out = work / "lv_out.yuv"
    fails, rows, outs = [], [], {}
    for s, name in enumerate(STOCKS):
        r = runner(b, card, f"{s:X}01200000"[:9], "--jobs", "F", "--lv-in", str(src), "--lv-out", str(out))
        if (r["first"], r["cached"], r["misaligned"], r["same"]) != ("2", "1", str(0x10B), "1"):
            fails.append(f"P4 {name}: fit/cache/refusal {r}")
        got = np.frombuffer(out.read_bytes(), np.uint8).reshape(frame.shape)
        outs[name] = got
        ref = from_yuyv(to_yuyv(renders[name]))
        mean, p99 = err(from_yuyv(got), ref)
        none, _ = err(from_yuyv(frame), ref)
        rows.append((name, none, mean, p99, r["fit_ms"], r["frame_ms"]))
        if name == "STD":
            m_in, _ = err(from_yuyv(got), from_yuyv(frame))
            if m_in > 1.5:
                fails.append(f"P1 STD moved the frame by {m_in:.2f} codes mean")
            continue
        if name in SPATIAL:
            continue
        if mean > MEAN_MAX or p99 > P99_MAX:
            fails.append(f"P2 {name}: mean {mean:.2f} p99 {p99}")
        if none >= MIN_MOVE and mean * 2.5 > none:
            fails.append(f"P2 {name}: only {none / max(mean, 1e-9):.1f}x closer than unfiltered")
        if name in MONO:
            spread = int(got[:, :, 1].max()) - int(got[:, :, 1].min())
            if spread > 6:
                fails.append(f"P3 {name}: chroma spread {spread}")
    off = runner(b, card, "501200000", "--jobs", "F", "--lv-in", str(src), "--lv-out", str(out), "--lv-off")
    if off["first"] != "0" or out.read_bytes() != frame.tobytes():
        fails.append(f"P4 option off changed the frame {off}")
    wrong, _ = err(from_yuyv(outs["VELVIA"]), from_yuyv(to_yuyv(renders["TRI-X"])))
    own = next(r[2] for r in rows if r[0] == "TRI-X")
    if wrong < 3 * own:
        fails.append(f"P5 control: VELVIA output vs TRI-X render {wrong:.2f} not >= 3x {own:.2f}")
    print(f"{cr2.name}: frame {frame.shape[1]}x{frame.shape[0]}")
    print("  stock      unfiltered  filtered mean  p99   fit ms  frame ms (qemu)")
    for name, none, mean, p99, fit, fr in rows:
        note = "  (spatial: reported only)" if name in SPATIAL else ""
        print(f"  {name:9s} {none:9.2f}  {mean:13.2f} {p99:4d} {fit:>8s} {fr:>9s}{note}")
    print(f"  control: VELVIA output vs TRI-X render {wrong:.2f} (own {own:.2f})")
    return fails


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cr2", nargs="+", type=Path)
    ap.add_argument("--build", type=Path, help="existing build (module, engine.syms, runner)")
    a = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        b = a.build
        if b is None:
            b = work / "build"
            build(b)
        fails = []
        for cr2 in a.cr2:
            fails += check_photo(b, cr2, work)
    for f in fails:
        print("FAIL", f)
    print("lv_film_check:", "FAIL" if fails else "PASS")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
