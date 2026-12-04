"""Q8.3c Develop Lab preview quality on genuine EOS 30D CR2s (the exact ENGINE.BIN under qemu-arm).

The lab shows a 288x170 render as 576x170 4-bit nibbles of Canon's 720x240 overlay through a
16-entry palette (RESEARCH.md 4aa, 4ag). Q8.3b mapped each nibble with a 4x4 ordered (Bayer)
dither; on the camera its grid was visibly distracting. Q8.3c error-diffuses instead
(payload/q7/lab.c dither_rows). This check runs the lab job of each build on COPIES of the given
CR2s (never the originals, never in Git), dials every stock, dumps the unquantised render
(pv_*.ppm) and the panel through the programmed palette (disp_*.ppm), and measures:

  grid4      RMS of the 4x4 (row, nibble) phase means of the per-nibble L* error: periodic
             dither structure. A random-phase dither gives ~0, the Q8.3b Bayer grid ~3 L*.
  sparkle    per mille of flat-area nibbles more than 20 dE76 from the render: off-colour
             dots. In saturated scenes (_MG_2761, _MG_2763) most of it is the 14-colour
             palette itself (mixing distant entries), so it is gated against the control too.
  scielab    mean S-CIELAB dE (Zhang & Wandell spatial filters) between panel and render, at
             --dist-mm from a 2.5" 4:3 panel: 240 rows over 38.1 mm, a nibble 0.444 of a row
             wide. Perceived dither noise plus colour/tone error. This is a model: the 30D's
             panel scaler and LCD response are not measured (RISK_REGISTER R-96).
  de00_blk   CIEDE2000 of 4x8-nibble block means (72x42): colour and tone at the preview scale.
  distinct   per scene, blurred dE00 between every pair of stocks on the panel divided by the
             same on the renders: how much of each film-look difference survives the palette.
  timing     qemu-arm wall clock: lab first preview and stock switch (from the runner), plus
             q8_preview_quantize alone (tools/q8_quant_bench.c, module -Os flags, best of N).
  memory     Q7_MEMORY (module image + BSS) from pair.inc; the diffusion rows share the
             halation stream buffer, so the lab arena (sizeof q8_preview) does not change.

Gates (candidate): Q1 renders byte-identical to the control build (only the quantiser changed),
Q2 grid4 mean/max, Q3 sparkle, Q4 scielab, Q5 tone, Q6 distinctness, Q7 cost, Q8 memory.
Negative controls (each must FAIL the named gate): Q8_MUTANT=BAYER_DITHER (the Q8.3b dither ->
Q2 grid), ED_UNGUARDED (no carry clamp, no far-entry guard -> Q3 sparkle).

Usage (WSL): python3 tools/q8_preview_quality.py --cr2 A.CR2 --cr2 B.CR2 [...] [--build DIR]
             [--out DIR] [--no-controls] [--dist-mm 300] [--ratio 34]
"""
import argparse
import itertools
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.ndimage import binary_erosion, gaussian_filter, sobel

sys.path.insert(0, str(Path(__file__).resolve().parent))
from q8_lab_check import ROOT, Checker, build, make_card, ppm, run, sha  # noqa: E402
from q8_color_check import de2000, to_lab  # noqa: E402

STOCKS = "0123456789ABCD"
ROW_MM = 38.1 / 240          # 2.5" 4:3 panel, 240 overlay rows (RESEARCH.md 4aa)
NIB_ASPECT = 0.444           # nibble width / row height: 720 x 240 over 4:3
GATE = {"grid_mean": 0.5, "grid_max": 1.0, "sparkle": 3.0, "sparkle_rel": 0.85, "scielab": 2.75, "scielab_rel": 0.85,
        "de00_blk": 1.75, "dl_bias": 0.5, "distinct_mean": 0.95, "distinct_p5": 0.90,
        "quant_rel": 2.0, "quant_ms": 15.0, "switch_ms": 80.0, "memory_growth": 2048}

# S-CIELAB (Zhang & Wandell 1997): opponent transform and sum-of-Gaussians filters (deg).
M_XYZ = np.array([[0.4124564, 0.3575761, 0.1804375], [0.2126729, 0.7151522, 0.0721750],
                  [0.0193339, 0.1191920, 0.9503041]])
M_OPP = np.array([[0.279, 0.72, -0.107], [-0.449, 0.29, -0.077], [0.086, -0.59, 0.501]])
WHITE = np.array([0.95047, 1.0, 1.08883])
FILT = [([1.00327, 0.114416, -0.117686], [0.05, 0.225, 7.0]),
        ([0.616725, 0.383275], [0.0685, 0.826]),
        ([0.567885, 0.432115], [0.0920, 0.6451])]


def lin(c):
    c = c / 255.0
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def xyz_to_lab(xyz):
    t = xyz / WHITE
    f = np.where(t > 216 / 24389, np.cbrt(np.maximum(t, 0)), (24389 / 27 * t + 16) / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1)


def scielab(img, dist_mm):
    spd_v = dist_mm * np.tan(np.radians(1)) / ROW_MM   # rows per degree
    spd_h = spd_v / NIB_ASPECT                         # nibbles per degree
    opp = (lin(img.astype(float)) @ M_XYZ.T) @ M_OPP.T
    out = np.empty_like(opp)
    for k, (w, s) in enumerate(FILT):
        out[..., k] = sum(wi * gaussian_filter(opp[..., k], (si * spd_v, si * spd_h), mode="reflect", truncate=3.0)
                          for wi, si in zip(w, s)) / sum(w)
    return xyz_to_lab(out @ np.linalg.inv(M_OPP).T)


def blocks(img, fy, fx):
    h, w = img.shape[:2]
    return img[: h // fy * fy, : w // fx * fx].reshape(h // fy, fy, w // fx, fx, -1).mean((1, 3))


def metrics(disp, pv, dist_mm):
    ref = np.repeat(pv, 2, axis=1)                    # each preview pixel feeds two nibbles
    ld, lr = to_lab(disp), to_lab(ref)
    dl = ld[..., 0] - lr[..., 0]
    ph = np.array([[dl[y::4, x::4].mean() for x in range(4)] for y in range(4)])
    lp = to_lab(pv)[..., 0]
    flat = np.repeat(binary_erosion(np.hypot(sobel(lp, 0), sobel(lp, 1)) / 8 < 0.6, iterations=2), 2, axis=1)
    raw = np.sqrt(((ld - lr) ** 2).sum(-1))
    sde = np.sqrt(((scielab(disp, dist_mm) - scielab(ref, dist_mm)) ** 2).sum(-1))
    bd, br = blocks(disp.astype(float), 4, 8), blocks(ref.astype(float), 4, 8)
    return {"grid4": float(np.sqrt(((ph - ph.mean()) ** 2).mean())),
            "sparkle": float((raw[flat] > 20).mean() * 1000) if flat.any() else 0.0,
            "scielab": float(sde.mean()), "scielab_p95": float(np.percentile(sde, 95)),
            "de00_blk": float(de2000(to_lab(bd), to_lab(br)).mean()),
            "dl_bias": float(to_lab(bd)[..., 0].mean() - to_lab(br)[..., 0].mean())}


def blur_lab(img):
    return to_lab(blocks(img.astype(float), 5, 16))     # 34x36 from 170x576


def physical(img, dest, scale=2):
    """Save a 576x170 panel image at the panel's physical aspect (rows x 2.25) for review."""
    h, w = img.shape[:2]
    Image.fromarray(img).resize((w * scale, round(h * scale / NIB_ASPECT)), Image.Resampling.NEAREST).save(dest)


def number(cr2):
    m = re.search(r"(\d{4})$", cr2.stem)
    assert m, f"{cr2.name}: no DCF number"
    return m.group(1)


def exercise(b, tmp, cr2s, stocks, dist_mm, tag):
    """Lab job over every stock for every CR2 -> per-image metrics, renders, panels, timings."""
    rows, imgs, timing = [], {}, []
    for cr2 in cr2s:
        card, dump = tmp / f"card_{tag}_{cr2.stem}", tmp / f"dump_{tag}_{cr2.stem}"
        make_card(card, {cr2.name: cr2})
        r = run(b, card, stocks + "M", photo=f"100-{number(cr2)}", dump=dump)
        assert r["status"] == 0x107 and r["renders"] == len(stocks) and r["palette_restored"] == 1, r
        timing.append((r["lab_first_ms"], r["lab_switch_avg_ms"], r["lab_switch_max_ms"]))
        for s in stocks:
            pv, disp = ppm(next(dump.glob(f"pv_*_{s}.ppm"))), ppm(next(dump.glob(f"disp_*_{s}.ppm")))
            imgs[(cr2.stem, s)] = (pv, disp)
            m = metrics(disp, pv, dist_mm)
            m.update(scene=cr2.stem, stock=s)
            rows.append(m)
    ret = []
    for cr2 in cr2s:
        for s1, s2 in itertools.combinations(stocks, 2):
            p1, d1 = imgs[(cr2.stem, s1)]
            p2, d2 = imgs[(cr2.stem, s2)]
            want = float(de2000(blur_lab(np.repeat(p1, 2, 1)), blur_lab(np.repeat(p2, 2, 1))).mean())
            if want >= 1.0:
                ret.append(float(de2000(blur_lab(d1), blur_lab(d2)).mean()) / want)
    agg = {k: float(np.mean([r[k] for r in rows])) for k in ("grid4", "sparkle", "scielab", "scielab_p95",
                                                              "de00_blk", "dl_bias")}
    agg["grid4_max"] = float(max(r["grid4"] for r in rows))
    agg["scielab_worst_scene"] = float(max(np.mean([r["scielab"] for r in rows if r["scene"] == c.stem])
                                           for c in cr2s))
    agg["distinct_mean"], agg["distinct_p5"] = float(np.mean(ret)), float(np.percentile(ret, 5))
    t = np.array(timing, float)
    agg["first_ms"], agg["switch_avg_ms"], agg["switch_max_ms"] = float(t[:, 0].mean()), float(t[:, 1].mean()), \
        float(t[:, 2].max())
    scenes = {c.stem: {k: round(float(np.mean([r[k] for r in rows if r["scene"] == c.stem])), 3)
                       for k in ("grid4", "sparkle", "scielab", "de00_blk")} for c in cr2s}
    return agg, scenes, imgs


def bench(b, tmp, renders, reps, mutant=None):
    """q8_preview_quantize alone under qemu-arm, module flags; best-of-reps per render.
    Compiles this tree's payload/q7/lab.c (b only supplies the frozen headers)."""
    tag = mutant or "CAND"
    hdr = b / "frozen/engine/experimental/hdr"
    fl = ["-march=armv5te", "-marm", "-mfloat-abi=soft", "-Os", "-ffunction-sections", "-fdata-sections",
          f"-I{hdr}", f"-I{b / 'frozen'}", f"-I{b}", "-Ipayload/q7", "-Iruntime", "-Igui", "-Iengine/src",
          "-Iengine", "-Ipayload/text"] + ([f"-DQ8_MUTANT_{mutant}"] if mutant else [])
    obj, exe = tmp / f"lab_{tag}.o", tmp / f"bench_{tag}"
    subprocess.run(["arm-linux-gnueabi-gcc", *fl, "-c", "payload/q7/lab.c", "-o", str(obj)], cwd=ROOT, check=True)
    subprocess.run(["arm-linux-gnueabi-gcc", "-O2", "-static", *fl, "tools/q8_quant_bench.c", str(obj),
                    "-Wl,--gc-sections", "-lm", "-o", str(exe)], cwd=ROOT, check=True)
    out = []
    for p in renders:
        txt = subprocess.run(["qemu-arm", "-cpu", "arm926", str(exe), str(p), str(reps)], capture_output=True,
                             text=True, check=True, timeout=600).stdout
        out.append(dict(kv.split("=") for kv in txt.split()))
    return {"best_ms": float(np.mean([float(o["best_ms"]) for o in out])), "fnv": [o["fnv"] for o in out]}


def memory(b):
    return int(re.search(r"Q7_MEMORY (\d+)u", (b / "pair.inc").read_text()).group(1))


def gates(chk, tag, agg, q, mem, ctl):
    chk(f"{tag} Q2 no periodic grid (grid4 mean/max L*)",
        agg["grid4"] <= GATE["grid_mean"] and agg["grid4_max"] <= GATE["grid_max"],
        f"{agg['grid4']:.3f} / {agg['grid4_max']:.3f}")
    srel = agg["sparkle"] / max(ctl["sparkle"], 1e-6)
    chk(f"{tag} Q3 sparkle (per mille of flat nibbles > 20 dE)",
        agg["sparkle"] <= GATE["sparkle"] and srel <= GATE["sparkle_rel"],
        f"{agg['sparkle']:.2f} ({srel:.2f}x control)")
    rel = agg["scielab"] / ctl["scielab"]
    chk(f"{tag} Q4 panel S-CIELAB dE", agg["scielab"] <= GATE["scielab"] and rel <= GATE["scielab_rel"],
        f"{agg['scielab']:.3f} ({rel:.2f}x control)")
    chk(f"{tag} Q5 tone and colour (dE00 72x42, mean dL*)",
        agg["de00_blk"] <= GATE["de00_blk"] and abs(agg["dl_bias"]) <= GATE["dl_bias"],
        f"{agg['de00_blk']:.3f}, {agg['dl_bias']:+.3f}")
    chk(f"{tag} Q6 film-look distinctness kept (mean/p5)",
        agg["distinct_mean"] >= GATE["distinct_mean"] and agg["distinct_p5"] >= GATE["distinct_p5"],
        f"{agg['distinct_mean']:.3f} / {agg['distinct_p5']:.3f}")
    if q is not None:
        qrel = q["best_ms"] / ctl["quant_ms"]
        chk(f"{tag} Q7 cost (quantise ms, switch avg ms, qemu)",
            q["best_ms"] <= GATE["quant_ms"] and agg["switch_avg_ms"] <= GATE["switch_ms"]
            and qrel <= GATE["quant_rel"], f"{q['best_ms']:.2f} ms ({qrel:.2f}x control), {agg['switch_avg_ms']:.1f} ms")
    if mem is not None:
        chk(f"{tag} Q8 module memory growth <= {GATE['memory_growth']} B", mem - ctl["memory"] <= GATE["memory_growth"],
            f"{mem} vs {ctl['memory']} (+{mem - ctl['memory']})")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--cr2", type=Path, action="append", required=True)
    ap.add_argument("--build", type=Path, help="reuse this candidate build dir (default: build fresh)")
    ap.add_argument("--out", type=Path)
    ap.add_argument("--stocks", default=STOCKS)
    ap.add_argument("--dist-mm", type=float, default=300.0)
    ap.add_argument("--bench-reps", type=int, default=30)
    ap.add_argument("--ratio", type=float, default=0.0, help="camera/qemu ratio for an estimate (VERIFICATION.md)")
    ap.add_argument("--no-controls", action="store_true")
    a = ap.parse_args()
    src_hash = {p: sha(p) for p in a.cr2}
    chk, report = Checker(), {"gates": GATE, "dist_mm": a.dist_mm, "cr2": [p.name for p in a.cr2]}
    with tempfile.TemporaryDirectory(prefix="sl-q8-pq-") as t:
        tmp = Path(t)
        cand = a.build or build(tmp / "cand")
        ctl_b = build(tmp / "m_BAYER_DITHER", "BAYER_DITHER")
        report["engine_sha256"] = sha(cand / "SL/ENGINE.BIN")
        print("== candidate")
        agg, scenes, imgs = exercise(cand, tmp, a.cr2, a.stocks, a.dist_mm, "cand")
        print("== control BAYER_DITHER (the Q8.3b ordered dither)")
        cagg, cscenes, cimgs = exercise(ctl_b, tmp, a.cr2, a.stocks, a.dist_mm, "bayer")
        renders = [tmp / f"pv_{c.stem}.ppm" for c in a.cr2[:3]]
        for c, p in zip(a.cr2[:3], renders):
            Image.fromarray(imgs[(c.stem, a.stocks[0])][0]).save(p, format="PPM")
        q, cq = bench(cand, tmp, renders, a.bench_reps), bench(ctl_b, tmp, renders, a.bench_reps, "BAYER_DITHER")
        same = all(np.array_equal(imgs[k][0], cimgs[k][0]) for k in imgs)
        differ = sum(not np.array_equal(imgs[k][1], cimgs[k][1]) for k in imgs)
        chk("Q1 renders byte-identical to the control (only the quantiser changed)", same,
            f"{len(imgs)} renders; panels differ in {differ}")
        ctl = dict(cagg, quant_ms=cq["best_ms"], memory=memory(ctl_b))
        gates(chk, "cand", agg, q, memory(cand), ctl)
        report.update(candidate={"agg": agg, "scenes": scenes, "quantise": q, "memory": memory(cand)},
                      control_bayer={"agg": cagg, "scenes": cscenes, "quantise": cq, "memory": memory(ctl_b)})
        controls = {"BAYER_DITHER": "Q2 no periodic grid"}
        if not a.no_controls:
            controls["ED_UNGUARDED"] = "Q3 sparkle"
        for mutant, must in controls.items():
            print(f"== control {mutant} (must fail: {must})")
            if mutant == "BAYER_DITHER":
                magg = cagg
            else:
                mb = build(tmp / f"m_{mutant}", mutant)
                magg, _, _ = exercise(mb, tmp, a.cr2, a.stocks, a.dist_mm, mutant)
            mc = Checker()
            gates(mc, f"C_{mutant}", magg, None, None, ctl)
            rejected = any(f.startswith(f"C_{mutant} {must}") for f in mc.fail)
            report.setdefault("controls", {})[mutant] = {"agg": magg, "failed": mc.fail, "rejected": rejected}
            chk(f"control {mutant} rejected", rejected, ", ".join(mc.fail) or "accepted (BAD)")
        if a.out:
            a.out.mkdir(parents=True, exist_ok=True)
            for c in a.cr2:
                for s in (a.stocks[0], a.stocks[-1]):
                    physical(imgs[(c.stem, s)][1], a.out / f"{c.stem}_{s}_q83c.png")
                    physical(cimgs[(c.stem, s)][1], a.out / f"{c.stem}_{s}_q83b_bayer.png")
                    physical(np.repeat(imgs[(c.stem, s)][0], 2, 1), a.out / f"{c.stem}_{s}_render.png")
    for p, h in src_hash.items():
        chk(f"source {p.name} unchanged", sha(p) == h, "")
    for name, g, qq in (("candidate", agg, q), ("Q8.3b Bayer", cagg, cq)):
        line = (f"{name}: first {g['first_ms']:.0f} ms, switch avg {g['switch_avg_ms']:.0f} / max "
                f"{g['switch_max_ms']:.0f} ms, quantise {qq['best_ms']:.2f} ms (qemu-arm)")
        if a.ratio:
            line += (f"; camera ESTIMATE x{a.ratio:g}: switch {g['switch_avg_ms'] * a.ratio / 1000:.2f} s, "
                     f"quantise {qq['best_ms'] * a.ratio / 1000:.2f} s")
        print(line)
    report["checks"] = [{"name": n, "ok": ok, "detail": d} for n, ok, d in chk.rows]
    if a.out:
        (a.out / "q8_preview_quality.json").write_text(json.dumps(report, indent=1, default=float))
    print("PASS" if not chk.fail else f"FAIL ({len(chk.fail)}): " + "; ".join(chk.fail))
    return 1 if chk.fail else 0


if __name__ == "__main__":
    sys.exit(main())
