"""Q8 colour regression check for the staged EOS 30D developer (A:/SL/ENGINE.BIN).

Runs the exact ENGINE.BIN under qemu-arm (payload/q7/test_develop.c runner) over genuine
EOS 30D CR2s and measures, on 432x288 box-downscaled renders in CIELAB (D65):

  C1 STD vs Canon  : the STD render against the CR2's embedded Canon JPEG (in-camera
                     Picture Style of the same exposure): mean CIEDE2000, L* p1/p50/p99,
                     L* spread and mean chroma ratio must be within tolerance.
  C2 not flat      : the zero-index preset (what an untouched Q7c menu developed) must not
                     be what the menu now starts with -> checked by tools/q8_lab_check;
                     here STD must have Canon-like black (p1) and spread.
  C3 stocks reach  : all 14 stock renders are byte-distinct and every colour stock differs
     the renderer    from STD by a perceptible mean dE00 >= 1.0; B&W stocks have chroma ~0.
  C4 distinctness  : each stock is classed DISTINCT (mean dE00 vs STD >= 2.0, visible at a
                     glance) or SUBTLE (1.0..2.0, visible side by side); the pairwise table's
                     pairs below 2.0 are reported as near-duplicates (informational).
  C5 neutral ref   : dcraw (-w -o 1, sRGB curve, no auto-brightening) is reported for context.
  C6 every stock   : Q8.2. Every pair of the 14 stocks (STD included) must differ by a mean
     its own look    dE00 >= 3.0 averaged over the given scenes, and >= 1.5 on each scene
                     (Q8.1 measured DELTA32|TMAX32 at 0.24, PORTRA|PORT160 at 0.94).

A negative control is a build that must FAIL C1/C3: pass --expect-fail (e.g. the Q7c
ENGINE.BIN, whose identity matrix and untoned encode render 1.25 EV flat). With
--expect-fail-check PREFIX the control must fail that check in particular (the
Q8_MUTANT=NO_LOOK build, without the camera-side stock looks, must fail C6).

Usage (WSL):
  python3 tools/q8_color_check.py BUILD_DIR CR2 [CR2 ...] [--out DIR] [--expect-fail]
"""
import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
STOCKS = ["STD", "PORTRA", "EKTAR", "GOLD", "TRI-X", "VELVIA", "CINE800T", "PORT160",
          "PROVIA", "SUPERIA", "UMAX400", "HP5+", "DELTA32", "TMAX32"]
BW = {"TRI-X", "HP5+", "DELTA32", "TMAX32"}
SIZE = (432, 288)
TOL = {"de_std": 6.0, "dl_p1": 4.0, "dl_p50": 6.0, "dl_p99": 6.0, "lstd_ratio": (0.85, 1.15),
       "chroma_ratio": (0.75, 1.5), "stock_vs_std": 1.0, "distinct": 2.0,
       "pair_mean": 3.0, "pair_scene": 1.5}


def srgb_to_lin(c):
    c = c / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def to_lab(rgb8):
    lin = srgb_to_lin(rgb8.astype(np.float64))
    m = np.array([[0.4124564, 0.3575761, 0.1804375],
                  [0.2126729, 0.7151522, 0.0721750],
                  [0.0193339, 0.1191920, 0.9503041]])
    xyz = lin @ m.T / np.array([0.95047, 1.0, 1.08883])
    f = np.where(xyz > 216 / 24389, np.cbrt(xyz), (24389 / 27 * xyz + 16) / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]),
                     200 * (f[..., 1] - f[..., 2])], axis=-1)


def de2000(lab1, lab2):
    """CIEDE2000 (Sharma, Wu, Dalal 2005), vectorised."""
    L1, a1, b1 = lab1[..., 0], lab1[..., 1], lab1[..., 2]
    L2, a2, b2 = lab2[..., 0], lab2[..., 1], lab2[..., 2]
    C1, C2 = np.hypot(a1, b1), np.hypot(a2, b2)
    Cb = (C1 + C2) / 2
    G = 0.5 * (1 - np.sqrt(Cb ** 7 / (Cb ** 7 + 25 ** 7)))
    a1p, a2p = (1 + G) * a1, (1 + G) * a2
    C1p, C2p = np.hypot(a1p, b1), np.hypot(a2p, b2)
    h1p = np.degrees(np.arctan2(b1, a1p)) % 360
    h2p = np.degrees(np.arctan2(b2, a2p)) % 360
    dLp, dCp = L2 - L1, C2p - C1p
    dh = h2p - h1p
    dh = np.where(C1p * C2p == 0, 0, np.where(dh > 180, dh - 360, np.where(dh < -180, dh + 360, dh)))
    dHp = 2 * np.sqrt(C1p * C2p) * np.sin(np.radians(dh / 2))
    Lbp, Cbp = (L1 + L2) / 2, (C1p + C2p) / 2
    hs = h1p + h2p
    hbp = np.where(C1p * C2p == 0, hs,
                   np.where(np.abs(h1p - h2p) <= 180, hs / 2,
                            np.where(hs < 360, (hs + 360) / 2, (hs - 360) / 2)))
    T = (1 - 0.17 * np.cos(np.radians(hbp - 30)) + 0.24 * np.cos(np.radians(2 * hbp))
         + 0.32 * np.cos(np.radians(3 * hbp + 6)) - 0.20 * np.cos(np.radians(4 * hbp - 63)))
    dth = 30 * np.exp(-(((hbp - 275) / 25) ** 2))
    Rc = 2 * np.sqrt(Cbp ** 7 / (Cbp ** 7 + 25 ** 7))
    Sl = 1 + 0.015 * (Lbp - 50) ** 2 / np.sqrt(20 + (Lbp - 50) ** 2)
    Sc, Sh = 1 + 0.045 * Cbp, 1 + 0.015 * Cbp * T
    Rt = -np.sin(np.radians(2 * dth)) * Rc
    return np.sqrt((dLp / Sl) ** 2 + (dCp / Sc) ** 2 + (dHp / Sh) ** 2 + Rt * (dCp / Sc) * (dHp / Sh))


def load(path, crop=None):
    with Image.open(path) as im:
        im = im.convert("RGB")
        if crop:
            im = im.crop(crop)
        return np.asarray(im.resize(SIZE, Image.BOX)).astype(np.float64)


def stats(rgb):
    lab = to_lab(rgb)
    L, C = lab[..., 0], np.hypot(lab[..., 1], lab[..., 2])
    p1, p50, p99 = np.percentile(L, [1, 50, 99])
    return {"p1": p1, "p50": p50, "p99": p99, "lstd": L.std(), "chroma": C.mean()}, lab


def build_runner(build, work):
    runner = work / "runner"
    subprocess.run(["arm-linux-gnueabi-gcc", "-Wall", "-Wextra", "-Werror", "-march=armv5te", "-marm",
                    "-O2", "-static", "-I" + str(build), "-Ipayload/q7", "-Iruntime",
                    "payload/q7/test_develop.c", "payload/q7/module.c", "-o", str(runner)],
                   cwd=ROOT, check=True)
    return runner


def develop(runner, module, cr2, opts, work):
    card = work / "card"
    shutil.rmtree(card, ignore_errors=True)
    (card / "SL").mkdir(parents=True)
    (card / "DCIM/101CANON").mkdir(parents=True)
    shutil.copyfile(cr2, card / "DCIM/101CANON" / cr2.name)
    res = subprocess.run(["qemu-arm", "-cpu", "arm926", str(runner), str(module), str(card), opts],
                         capture_output=True, text=True, timeout=600)
    assert res.returncode == 0 and "status=0 " in res.stdout, (opts, res.stdout, res.stderr)
    jpgs = sorted((card / "SL").glob("*.JPG"))
    assert len(jpgs) == 1, jpgs
    return jpgs[0].read_bytes()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("build", type=Path)
    ap.add_argument("cr2", type=Path, nargs="+")
    ap.add_argument("--out", type=Path, help="keep renders and the report here")
    ap.add_argument("--expect-fail", action="store_true", help="negative control: the build must fail")
    ap.add_argument("--expect-fail-check", help="the control must fail a check whose label starts with this")
    a = ap.parse_args()
    module = a.build / "SL/ENGINE.BIN"
    failures, report = [], {"build": str(a.build), "engine_sha256": hashlib.sha256(module.read_bytes()).hexdigest(),
                            "images": {}}
    with tempfile.TemporaryDirectory(prefix="sl-q8-color-") as tmp:
        work = Path(tmp)
        runner = build_runner(a.build, work)
        pairs_all = {}
        for cr2 in a.cr2:
            info = subprocess.check_output(["dcraw", "-i", "-v", str(cr2)], text=True)
            assert "Camera: Canon EOS 30D" in info, cr2
            before = hashlib.sha256(cr2.read_bytes()).hexdigest()
            name = cr2.stem
            outdir = (a.out / name) if a.out else work / name
            outdir.mkdir(parents=True, exist_ok=True)
            canon = outdir / "canon_embedded.jpg"
            canon.write_bytes(subprocess.check_output(["dcraw", "-e", "-c", str(cr2)]))
            ref = outdir / "dcraw_neutral.tiff"
            ref.write_bytes(subprocess.check_output(["dcraw", "-w", "-o", "1", "-g", "2.4", "12.92", "-W", "-T", "-c", str(cr2)]))
            renders, hashes = {}, {}
            for i, stock in enumerate(STOCKS):
                data = develop(runner, module, cr2, f"{i:X}01200000", work)
                p = outdir / f"{i:02d}_{stock.replace('+', 'P')}.jpg"
                p.write_bytes(data)
                renders[stock] = p
                hashes[stock] = hashlib.sha256(data).hexdigest()
            assert hashlib.sha256(cr2.read_bytes()).hexdigest() == before, "original CR2 changed"
            cs, clab = stats(load(canon))
            ns, _ = stats(load(ref))
            st = {s: stats(load(p)) for s, p in renders.items()}
            ss, slab = st["STD"]
            de_std = float(de2000(slab, clab).mean())
            row = {"canon": cs, "dcraw_neutral": ns, "std": ss, "de_std_vs_canon": de_std}
            checks = [
                ("C1 dE00(STD,Canon)", de_std <= TOL["de_std"], f"{de_std:.2f} <= {TOL['de_std']}"),
                ("C1 dL*p1", abs(ss["p1"] - cs["p1"]) <= TOL["dl_p1"], f"{ss['p1']:.1f} vs {cs['p1']:.1f}"),
                ("C1 dL*p50", abs(ss["p50"] - cs["p50"]) <= TOL["dl_p50"], f"{ss['p50']:.1f} vs {cs['p50']:.1f}"),
                ("C1 dL*p99", abs(ss["p99"] - cs["p99"]) <= TOL["dl_p99"], f"{ss['p99']:.1f} vs {cs['p99']:.1f}"),
                ("C2 L* spread", TOL["lstd_ratio"][0] <= ss["lstd"] / cs["lstd"] <= TOL["lstd_ratio"][1],
                 f"{ss['lstd']:.1f} vs {cs['lstd']:.1f}"),
            ]
            if cs["chroma"] >= 4.0:  # chroma ratio is meaningless on a near-grey scene
                r = ss["chroma"] / cs["chroma"]
                checks.append(("C1 chroma ratio", TOL["chroma_ratio"][0] <= r <= TOL["chroma_ratio"][1],
                               f"{ss['chroma']:.1f} vs {cs['chroma']:.1f}"))
            distinct = len(set(hashes.values())) == len(STOCKS)
            checks.append(("C3 14 distinct renders", distinct, f"{len(set(hashes.values()))} unique"))
            vs_std, pair = {}, {}
            labs = {s: st[s][1] for s in STOCKS}
            for s in STOCKS[1:]:
                vs_std[s] = float(de2000(labs[s], slab).mean())
                if s in BW:
                    checks.append((f"C3 {s} monochrome", st[s][0]["chroma"] < 0.5, f"C={st[s][0]['chroma']:.2f}"))
                else:
                    checks.append((f"C3 {s} vs STD", vs_std[s] >= TOL["stock_vs_std"], f"{vs_std[s]:.2f}"))
            for i, s1 in enumerate(STOCKS):
                for s2 in STOCKS[i + 1:]:
                    pair[f"{s1}|{s2}"] = float(de2000(labs[s1], labs[s2]).mean())
                    pairs_all.setdefault(f"{s1}|{s2}", []).append(pair[f"{s1}|{s2}"])
            lo = min(pair, key=pair.get)
            checks.append(("C6 closest stock pair on this scene", pair[lo] >= TOL["pair_scene"],
                           f"{lo} {pair[lo]:.2f} >= {TOL['pair_scene']}"))
            near = sorted((v, k) for k, v in pair.items() if v < TOL["distinct"])
            tier = {s: ("DISTINCT" if v >= TOL["distinct"] else "SUBTLE" if v >= TOL["stock_vs_std"] else "SAME")
                    for s, v in vs_std.items()}
            row.update({"vs_std": vs_std, "tier": tier, "near_duplicates": [(k, round(v, 2)) for v, k in near],
                        "stock_stats": {s: st[s][0] for s in STOCKS}})
            report["images"][name] = row
            print(f"== {name}: Canon p1/p50/p99 {cs['p1']:.1f}/{cs['p50']:.1f}/{cs['p99']:.1f} "
                  f"spread {cs['lstd']:.1f} C {cs['chroma']:.1f} | dcraw neutral "
                  f"{ns['p1']:.1f}/{ns['p50']:.1f}/{ns['p99']:.1f} spread {ns['lstd']:.1f} C {ns['chroma']:.1f}")
            for label, ok, detail in checks:
                print(f"  {'PASS' if ok else 'FAIL'} {label}: {detail}")
                if not ok:
                    failures.append(f"{name}: {label} ({detail})")
            print("  stock dE00 vs STD: " + ", ".join(f"{s} {v:.1f} {tier[s]}" for s, v in vs_std.items()))
            print("  near-duplicate pairs (dE00 < 2): " + (", ".join(f"{k} {v:.2f}" for v, k in near) or "none"))
    mean = {k: sum(v) / len(v) for k, v in pairs_all.items()}
    closest = sorted((v, k) for k, v in mean.items())[:6]
    report["pair_mean"] = mean
    ok = closest[0][0] >= TOL["pair_mean"]
    detail = ", ".join(f"{k} {v:.2f}" for v, k in closest)
    print(f"  {'PASS' if ok else 'FAIL'} C6 closest stock pairs (mean over {len(a.cr2)} scenes): {detail}")
    if not ok:
        failures.append(f"all: C6 closest stock pair mean ({detail})")
    if a.out:
        a.out.mkdir(parents=True, exist_ok=True)
        (a.out / "q8_color_report.json").write_text(json.dumps(report, indent=1, default=float))
    if a.expect_fail or a.expect_fail_check:
        if a.expect_fail_check:
            hit = [f for f in failures if f.split(": ", 1)[-1].startswith(a.expect_fail_check)]
            print(f"CONTROL {'REJECTED' if hit else 'ACCEPTED'} by {a.expect_fail_check}: {len(hit)} failures")
            return 0 if hit else 1
        if failures:
            print(f"CONTROL REJECTED as expected ({len(failures)} failures)")
            return 0
        print("CONTROL ACCEPTED: the negative control passed every check")
        return 1
    print("PASS" if not failures else f"FAIL ({len(failures)})")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
