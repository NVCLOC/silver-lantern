#!/usr/bin/env python3
"""Comparison sheets for the experimental film look engine. [HOST]

Every sheet is built from genuine Canon EOS 30D CR2 photographs available locally
under artifacts/fixtures/canonraw/ (gitignored, private). Nothing here is
synthetic or AI-generated: the source frame is decoded by the repository's own
host CR2 pipeline (engine/src/raw_dev.c) and every panel is a real render.

Panels compare:
  * the developed frame with no film,
  * the frozen engine (engine/src/film.c) for representative profiles,
  * the experimental module (engine/experimental/film) with each new control.

Prerequisites (run once, WSL Bash):
    make -C engine sl
    make -C engine/experimental/film slfx
    dcraw on PATH, plus python3 with Pillow and numpy

Usage:
    python3 tools/film_comparison_sheet.py \
        --cr2 artifacts/fixtures/canonraw/IMG_8676.CR2 \
              artifacts/fixtures/canonraw/IMG_9013.CR2 \
              artifacts/fixtures/canonraw/IMG_9963.CR2 \
        --out-dir artifacts/validation/output/experimental_film

Sources are decoded with dcraw by default because the frozen host develop path
(engine/src/raw_dev.c) emits a 2x2 tiled image for these two-component EOS 30D
CR2 fixtures; that defect is recorded in RISK_REGISTER.md and is outside this
experimental change. `--decoder repo` reproduces it through slfx.

Outputs (outside Git, next to the private fixtures): <stem>_sheet.png and
summary.txt with per-panel mean RGB, detail sigma and clipping.
"""
import argparse
import io
import math
import os
import subprocess
import sys

try:
    import numpy as np
    from PIL import Image, ImageDraw, ImageFont, ImageFilter, ImageStat
except ImportError:  # pragma: no cover - documented prerequisite
    print("Pillow and numpy are required: python3 -m pip install pillow numpy", file=sys.stderr)
    sys.exit(2)

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SL = os.path.join(REPO, "engine", "sl")
SLFX = os.path.join(REPO, "engine", "experimental", "film", "slfx")
PROFILES = os.path.join(REPO, "engine", "profiles")

# Every panel is (label, command). {src} and {out} are substituted.
PANELS = [
    ("Developed, no film", None),
    ("Frozen engine: Portra 400", ["{sl}", "film", "{profiles}/portra400.film", "{src}", "{out}"]),
    ("Experimental: Portra 400", ["{slfx}", "render", "{src}", "{out}", "--profile", "{profiles}/portra400.film"]),
    ("Grain: shadow boost", ["{slfx}", "render", "{src}", "{out}", "--profile", "{profiles}/portra400.film",
                             "--set", "grain_intensity 0.35", "--set", "grain_shadow_boost 0.95"]),
    ("Halation: strong red glow", ["{slfx}", "render", "{src}", "{out}", "--profile", "{profiles}/cinestill800t.film",
                                   "--set", "halation_intensity 0.70", "--set", "halation_radius 8",
                                   "--set", "halation_threshold 0.70"]),
    ("Highlight rolloff: soft shoulder", ["{slfx}", "render", "{src}", "{out}", "--profile", "{profiles}/portra400.film",
                                          "--set", "shoulder 1.0"]),
    ("Bloom + wide veil", ["{slfx}", "render", "{src}", "{out}", "--profile", "{profiles}/portra400.film",
                           "--set", "bloom_intensity 0.55", "--set", "bloom_veil 0.22"]),
    ("Warm print look", ["{slfx}", "render", "{src}", "{out}", "--profile", "{profiles}/portra400.film",
                         "--look", "warm"]),
    ("Shadow / highlight split tint", ["{slfx}", "render", "{src}", "{out}", "--profile", "{profiles}/portra400.film",
                                       "--set", "shadow_tint 0.94 1.0 1.10", "--set", "shadow_strength 0.70",
                                       "--set", "highlight_tint 1.06 1.0 0.94", "--set", "highlight_strength 0.70"]),
    ("Frozen engine: CineStill 800T", ["{sl}", "film", "{profiles}/cinestill800t.film", "{src}", "{out}"]),
    ("Tungsten night look", ["{slfx}", "render", "{src}", "{out}", "--profile", "{profiles}/cinestill800t.film",
                             "--look", "tungsten"]),
    ("Tri-X press mono", ["{slfx}", "render", "{src}", "{out}", "--profile", "{profiles}/trix400.film",
                          "--look", "mono"]),
    ("Frozen engine: Velvia 50", ["{sl}", "film", "{profiles}/velvia50.film", "{src}", "{out}"]),
    ("Experimental: Velvia 50 slide", ["{slfx}", "render", "{src}", "{out}", "--profile", "{profiles}/velvia50.film",
                                       "--look", "slide"]),
    ("Imported .cube grade", ["{slfx}", "render", "{src}", "{out}", "--profile", "{profiles}/portra400.film",
                              "--cube", "{work}/grade.cube"]),
]

COLS = 3


def run(cmd):
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)


def srgb_to_linear(a):
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(a):
    return np.where(a <= 0.0031308, a * 12.92, 1.055 * np.power(np.clip(a, 0, None), 1 / 2.4) - 0.055)


def downsample_linear(img, max_w):
    a = np.asarray(img.convert("RGB")).astype(np.float32) / 255.0
    lin = srgb_to_linear(a)
    f = max(1, math.ceil(img.width / max_w))
    h2, w2 = img.height // f, img.width // f
    lin = lin[: h2 * f, : w2 * f].reshape(h2, f, w2, f, 3).mean(axis=(1, 3))
    enc = np.clip(linear_to_srgb(lin), 0.0, 1.0)
    return Image.fromarray((enc * 255.0 + 0.5).astype(np.uint8))


def develop(cr2, out_ppm, max_w, decoder):
    """Write a single-frame developed PPM from a genuine CR2."""
    if decoder == "dcraw":
        raw = subprocess.run(["dcraw", "-c", "-w", "-o", "1", cr2],
                             check=True, capture_output=True).stdout
        img = Image.open(io.BytesIO(raw))
    else:
        tmp = out_ppm + ".repo.ppm"
        run([SLFX, "render", cr2, tmp, "--develop-only"])
        img = Image.open(tmp)
        os.remove(tmp)
    img = downsample_linear(img, max_w)
    img.save(out_ppm)


def fmt(cmd, src, out, work):
    return [c.format(sl=SL, slfx=SLFX, profiles=PROFILES, src=src, out=out, work=work) for c in cmd]


def write_grade_cube(path, n=17):
    """A deterministic, mild warm-contrast grade, used to exercise the .cube importer."""
    with open(path, "w", newline="\n") as f:
        f.write('TITLE "sl warm contrast test grade"\n')
        f.write("LUT_3D_SIZE %d\n" % n)
        f.write("DOMAIN_MIN 0 0 0\nDOMAIN_MAX 1 1 1\n")
        bias = (0.012, 0.0, -0.018)
        for b in range(n):
            for g in range(n):
                for r in range(n):
                    vals = []
                    for c, v in enumerate((r, g, b)):
                        x = v / (n - 1)
                        y = (x - 0.5) * 1.10 + 0.5 + bias[c]
                        vals.append(min(1.0, max(0.0, y)))
                    f.write("%.6f %.6f %.6f\n" % tuple(vals))


def stats(img):
    g = img.convert("L")
    hist = g.histogram()
    n = sum(hist)
    clipped = sum(hist[250:]) / n * 100.0
    lap = g.filter(ImageFilter.Kernel((3, 3), (0, -1, 0, -1, 4, -1, 0, -1, 0), scale=1, offset=0))
    detail = ImageStat.Stat(lap).stddev[0] / 4.0
    rgb = ImageStat.Stat(img.convert("RGB")).mean
    return rgb[0], rgb[1], rgb[2], detail, clipped


def load_font(size):
    for path in ("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                 "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"):
        if os.path.exists(path):
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--cr2", nargs="+", required=True)
    ap.add_argument("--out-dir", default=os.path.join(REPO, "artifacts", "validation", "output", "experimental_film"))
    ap.add_argument("--max-width", type=int, default=720)
    ap.add_argument("--decoder", choices=("dcraw", "repo"), default="dcraw",
                    help="dcraw (default, correct full frame) or repo (frozen host develop path)")
    args = ap.parse_args()

    for exe in (SL, SLFX):
        if not os.path.exists(exe):
            print("missing binary: %s (build with make -C engine[ /experimental/film])" % exe, file=sys.stderr)
            return 2

    os.makedirs(args.out_dir, exist_ok=True)
    font = load_font(13)
    title_font = load_font(17)
    summary = []

    for cr2 in args.cr2:
        stem = os.path.splitext(os.path.basename(cr2))[0]
        work = os.path.join(args.out_dir, stem)
        os.makedirs(work, exist_ok=True)
        src = os.path.join(work, "developed.ppm")
        develop(cr2, src, args.max_width, args.decoder)
        write_grade_cube(os.path.join(work, "grade.cube"))

        panel_images = []
        for idx, (label, cmd) in enumerate(PANELS):
            out = os.path.join(work, "panel_%02d.ppm" % idx)
            if cmd is None:
                out = src
            else:
                run(fmt(cmd, src, out, work))
            img = Image.open(out).convert("RGB")
            panel_images.append((label, img))
            mr, mg, mb, detail, clipped = stats(img)
            summary.append((stem, label, img.width, img.height, mr, mg, mb, detail, clipped))
            print("  %-34s %6.1f %6.1f %6.1f  detail %5.2f  clip %5.1f%%" %
                  (label, mr, mg, mb, detail, clipped))

        # Compose: image cells with a label strip under each.
        pw, ph = panel_images[0][1].size
        pad, label_h, title_h = 10, 30, 34
        rows = (len(panel_images) + COLS - 1) // COLS
        W = pad + COLS * (pw + pad)
        H = title_h + rows * (ph + label_h + pad) + pad
        sheet = Image.new("RGB", (W, H), (16, 16, 18))
        draw = ImageDraw.Draw(sheet)
        draw.text((pad, 8),
                  "%s — genuine EOS 30D CR2, frozen engine vs experimental film module [HOST]" % stem,
                  fill=(235, 235, 235), font=title_font)
        for i, (label, img) in enumerate(panel_images):
            r, c = divmod(i, COLS)
            x = pad + c * (pw + pad)
            y = title_h + r * (ph + label_h + pad)
            sheet.paste(img, (x, y))
            draw.text((x + 2, y + ph + 6), "%d. %s" % (i + 1, label),
                      fill=(210, 210, 210), font=font)
        out_png = os.path.join(args.out_dir, "%s_sheet.png" % stem)
        sheet.save(out_png)
        print("sheet: %s" % out_png)

    txt = os.path.join(args.out_dir, "summary.txt")
    try:
        proc = subprocess.run(["dcraw"], capture_output=True, text=True)
        lines = [l for l in (proc.stdout + proc.stderr).splitlines() if l.strip()]
        dcver = lines[0] if lines else "dcraw (version unknown)"
    except Exception:
        dcver = "unavailable"
    with open(txt, "w", newline="\n") as f:
        f.write("Experimental film comparison sheets — [HOST] only\n")
        f.write("Source: genuine Canon EOS 30D CR2 from artifacts/fixtures/canonraw (not committed).\n")
        f.write("Decoder: %s — %s\n" % (args.decoder, dcver))
        f.write("Source downsample: box average in linear light to <= %d px wide.\n" % args.max_width)
        f.write("detail = stddev of a 4-neighbour Laplacian /4 (grain/edge energy); "
                "clip = pixels >= 250 (%).\n\n")
        f.write("%-10s %-34s %9s %9s %9s %8s %7s\n" %
                ("frame", "panel", "meanR", "meanG", "meanB", "detail", "clip%"))
        for stem, label, w, h, mr, mg, mb, detail, clipped in summary:
            f.write("%-10s %-34s %9.1f %9.1f %9.1f %8.2f %7.1f  (%dx%d)\n" %
                    (stem, label, mr, mg, mb, detail, clipped, w, h))
    print("summary: %s" % txt)
    return 0


if __name__ == "__main__":
    sys.exit(main())
