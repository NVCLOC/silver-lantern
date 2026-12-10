#!/usr/bin/env python3
"""bootcap_track.py -- decode a hand-held bootcap video of the EOS 30D LCD, keeping every
bootcap_decode check.

Differences from bootcap_decode.main (all measured on IMG_6046.mov, 2026-12-02):
  * corners per frame: the yellow dialog box is detected in every frame (hand-held camera);
    the text-grid box sits at OFF inside it (fit_corners over CRC-valid chunks, std <= 0.6 u);
  * blue channel: white text vs pale-yellow box differ by ~10 levels in luma, ~65 in blue;
  * glyph rows shown twice on the LCD (font record 20 rows; line pitch 50 and column pitch 22
    as modelled), so templates are the font rows doubled (GLYPH_H 40) read at scale 1.0;
  * templates: doubled font rows with a 1 px Gaussian blur; a frame failing CRC-16 may be
    repaired by swapping low-margin cells (unique valid candidate only), used only for pages
    with no direct reading.
Every frame reading still goes through bootcap_decode.Assembler (layout, page range, offset,
CRC-16, votes) and bootcap_decode.finish (completeness, overlap, camera CRC-32/USED, expected
CRC, hardware-probe fingerprint), unchanged.

usage: bootcap_track.py DEC VIDEO OUT [--ffmpeg X --ffprobe X] [--seg 10] [--jobs 14]
       [--start S --end E] [--expect-crc HEX] [--no-correct]
Writes OUT (only on PASS), or OUT.partial + OUT.missing, plus OUT.frames.txt (every frame's
reading) and OUT.corrected.txt (CRC-guided repairs) for bootcap_recover.py.
"""
import argparse, hashlib, json, os, subprocess, sys, time
from multiprocessing import Pool

import numpy as np
from PIL import Image

D = None
G = {}
BOX = [(0, 0), (560, 0), (560, 200), (0, 200)]
OFF = [(1.7, 1.3), (560.2, 1.1), (560.5, 200.3), (1.4, 200.2)]   # text box in yellow-box units


TOOLS = os.path.dirname(os.path.abspath(__file__))


def init(dec, ffmpeg, T=None):
    global D
    sys.path.insert(0, TOOLS)
    import bootcap_decode as d
    D = d
    with open(dec, "rb") as f:
        font = d.Font(f.read())
    orig = font.glyph                     # 20-row font record, each row shown twice on the LCD
    font.glyph = lambda ch: (lambda q: (q[0], np.repeat(q[1][:20], 2, axis=0)))(orig(ch))
    saved = d.GLYPH_H                     # Reader sizes its cells from GLYPH_H at construction;
    d.GLYPH_H = 40                        # restore it so bootcap_decode itself is unchanged
    try:
        r = d.Reader(font, BOX, scale=1.0, margin=4)
    finally:
        d.GLYPH_H = saved
    if T is None:                 # doubled font rows, 1 px Gaussian (best of 7 variants on IMG_6046)
        from PIL import ImageFilter
        t = []
        for c in d.HEX:
            im = Image.fromarray((font.glyph(c)[1] * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(1))
            x = np.asarray(im, np.float32).ravel()
            x -= x.mean()
            t.append(x / np.linalg.norm(x))
        T = np.array(t)
    r.T = T
    G["reader"], G["ffmpeg"] = r, ffmpeg


def read_scored(r, a):
    """Reader.read plus the per-cell template scores (lines x 23 x 16), same alignment."""
    out, scores, pol = [], [], None
    for line in range(D.LINES):
        best = r.align(a, line, r.m, pol)
        if best is None:
            out.append(""); scores.append(None)
            continue
        _, sign, sc, sd, dx, dy = best
        pol = sign if pol is None else pol
        ref = np.median(np.sort(sd)[D.COLS // 2:])
        sp = [ref <= 0 or sd[c] < 0.3 * ref for c in range(D.COLS)]
        out.append("".join(" " if sp[c] else D.HEX[int(sc[c].argmax())] for c in range(D.COLS)).rstrip())
        scores.append((sc, sp))
    return out, scores


def correct(rows, scores, k=4):
    """CRC-guided repair of a data frame that fails only in a few low-margin cells.
    Candidates: runner-up (and third) glyph in the k least certain cells, single swaps, and
    pairs of runner-ups. Returns lines only if exactly one candidate parses as a valid page."""
    if any(s is None for s in scores) or not all(len(x) == 23 for x in rows):
        return None
    cells = []
    for li, (sc, sp) in enumerate(scores):
        for c in range(D.COLS):
            if sp[c]:
                continue
            o = np.argsort(-sc[c])
            cells.append((sc[c][o[0]] - sc[c][o[1]], li, c, o[1], o[2]))
    cells.sort()
    cells = cells[:k]
    cands = []
    for _, li, c, s2, s3 in cells:
        cands.append(((li, c, s2),)); cands.append(((li, c, s3),))
    for i in range(len(cells)):
        for j in range(i + 1, len(cells)):
            cands.append(((cells[i][1], cells[i][2], cells[i][3]), (cells[j][1], cells[j][2], cells[j][3])))
    ok = []
    for cand in cands:
        rr = [list(x) for x in rows]
        for li, c, g in cand:
            rr[li][c] = D.HEX[g]
        lines = ["".join(x) for x in rr]
        try:
            p, data = D.parse_data(lines)
        except D.Reject:
            continue
        ok.append((p, data, lines))
    if len({(p, d) for p, d, _ in ok}) == 1:
        return ok[0][2]
    return None


def detect(rgb):
    """Corners (TL, TR, BR, BL) of the yellow dialog box, or None."""
    a = rgb.astype(np.int16)
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    y = (r > 130) & (g > 130) & (np.minimum(r, g) - b > 35)
    if y.sum() < 20000:                  # box is ~600x250 px
        return None
    rows = np.nonzero(y.sum(axis=1) > 100)[0]
    cols = np.nonzero(y.sum(axis=0) > 40)[0]
    if len(rows) < 60 or len(cols) < 150:
        return None
    r0, r1, c0, c1 = rows[0], rows[-1], cols[0], cols[-1]

    def fit(t, v):
        t, v = np.asarray(t, float), np.asarray(v, float)
        keep = np.ones(len(t), bool)
        for _ in range(4):
            if keep.sum() < 10:
                return None
            a, b = np.polyfit(t[keep], v[keep], 1)
            res = np.abs(v - (a * t + b))
            keep = res < max(2.0, 2.5 * np.median(res[keep]))
        return a, b

    hr, hc = r1 - r0, c1 - c0
    L, R, T, B = [], [], [], []
    for rr in range(int(r0 + 0.2 * hr), int(r1 - 0.2 * hr)):
        xs = np.nonzero(y[rr, c0:c1 + 1])[0]
        if len(xs) > 50:
            L.append((rr, c0 + xs[0])); R.append((rr, c0 + xs[-1]))
    for cc in range(int(c0 + 0.15 * hc), int(c1 - 0.15 * hc)):
        ys = np.nonzero(y[r0:r1 + 1, cc])[0]
        if len(ys) > 30:
            T.append((cc, r0 + ys[0])); B.append((cc, r0 + ys[-1]))
    if min(len(L), len(T)) < 20:
        return None
    lf, rf, tf, bf = fit(*zip(*L)), fit(*zip(*R)), fit(*zip(*T)), fit(*zip(*B))
    if None in (lf, rf, tf, bf):
        return None

    def cross(xl, yl):
        p, q = xl
        s, t = yl
        yy = (s * q + t) / (1 - s * p)
        return (p * yy + q, yy)
    tl, tr, br, bl = cross(lf, tf), cross(rf, tf), cross(rf, bf), cross(lf, bf)
    return [(tl[0] - .5, tl[1] - .5), (tr[0] + .5, tr[1] - .5),
            (br[0] + .5, br[1] + .5), (bl[0] - .5, bl[1] + .5)]


def text_corners(seed):
    H = D.homography(BOX, seed)
    out = []
    for u, v in OFF:
        p = H @ (u, v, 1)
        out.append((p[0] / p[2], p[1] / p[2]))
    return out


def canon(rows):
    """Reader.lines' canonical form from read rows."""
    sp = [tuple(i for i, ch in enumerate(r) if ch == " ") for r in rows]
    if all(len(r) == 23 for r in rows) and all(x == D.DATA_SPACES for x in sp):
        return rows
    if rows and len(rows[0]) == 23 and sp[0] == D.CONTROL0_SPACES:
        r = rows[0]
        return ["CRC %s USED %s" % (r[4:12], r[18:23])] + rows[1:]
    return rows


def segment(job):
    video, t0, dur, w, h = job
    r = G["reader"]
    cmd = [G["ffmpeg"], "-v", "error", "-ss", "%.3f" % t0, "-i", video, "-t", "%.3f" % dur,
           "-map", "0:v:0", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"]
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE)
    out, n = [], 0
    try:
        while True:
            buf = p.stdout.read(w * h * 3)
            if len(buf) < w * h * 3:
                break
            rgb = np.frombuffer(buf, np.uint8).reshape(h, w, 3)
            name = "%.3f#%d" % (t0, n)
            n += 1
            seed = detect(rgb)
            if seed is None:
                out.append((name, None, None))
                continue
            r.set_corners(text_corners(seed))
            a = r.rectify(Image.fromarray(np.ascontiguousarray(rgb[..., 2])))
            rows, scores = read_scored(r, a)
            lines = canon(rows)
            fixed = None
            try:
                D.parse_data(lines)
            except D.Reject:
                if not D.CONTROL_RE.match(lines[0] if lines else ""):
                    fixed = correct(rows, scores)
            out.append((name, lines, fixed))
    finally:
        p.stdout.close()
        p.wait()
    return t0, out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dec"); ap.add_argument("video"); ap.add_argument("out")
    ap.add_argument("--ffmpeg", default="ffmpeg"); ap.add_argument("--ffprobe", default="ffprobe")
    ap.add_argument("--seg", type=float, default=10.0)
    ap.add_argument("--jobs", type=int, default=14)
    ap.add_argument("--start", type=float, default=0.0)
    ap.add_argument("--end", type=float)
    ap.add_argument("--expect-crc", type=lambda s: int(s, 16))
    ap.add_argument("--no-probe-check", action="store_true")
    ap.add_argument("--no-correct", action="store_true")
    a = ap.parse_args()
    if a.seg <= 0:
        ap.error("--seg must be > 0 (a non-positive step never advances the segment loop)")
    if a.jobs < 1:
        ap.error("--jobs must be >= 1")

    pr = subprocess.run([a.ffprobe, "-v", "error", "-select_streams", "v:0", "-show_entries",
                         "stream=width,height:format=duration", "-of", "json", a.video],
                        capture_output=True, text=True, check=True)
    info = json.loads(pr.stdout)
    w, h = info["streams"][0]["width"], info["streams"][0]["height"]
    end = a.end if a.end is not None else float(info["format"]["duration"])
    segs, t = [], a.start
    while t < end - 1e-6:
        segs.append((a.video, t, min(a.seg, end - t), w, h))
        t += a.seg
    init(a.dec, a.ffmpeg)
    t1 = time.time()
    with Pool(a.jobs, initializer=init, initargs=(a.dec, a.ffmpeg)) as pool:
        res = []
        for k, x in enumerate(pool.imap(segment, segs, chunksize=1)):
            res.append(x)
            print("  segment %d/%d done (%.0f s)" % (k + 1, len(segs), time.time() - t1), flush=True)
    asm = D.Assembler()
    fixes = []
    with open(a.out + ".frames.txt", "w") as ft:
        for _, out in res:
            for name, lines, fixed in out:
                if lines is None:
                    asm.frames += 1
                    asm.rejects["no dialog box found"] += 1
                    ft.write("%s\tNOBOX\n" % name)
                    continue
                kind = asm.add(lines, name)
                ft.write("%s\t%s\t%s\n" % (name, kind, " | ".join(lines)))
                if fixed is not None:
                    fixes.append((name, fixed))
    direct = {p for p, v in enumerate(asm.votes) if v}
    used = 0
    if not a.no_correct:
        with open(a.out + ".corrected.txt", "w") as fc:
            for name, fixed in fixes:
                p, _ = D.parse_data(fixed)
                tag = "skip (page read directly)" if p in direct else "used"
                fc.write("%s\t%04X\t%s\t%s\n" % (name, p, tag, " | ".join(fixed)))
                if p not in direct:
                    asm.votes[p][D.parse_data(fixed)[1]] += 1
                    used += 1
    print("decoded %d segments in %.0f s; direct pages %d; CRC-guided corrections %d (%d used for %d pages "
          "with no direct reading)" % (len(segs), time.time() - t1, len(direct), len(fixes), used,
                                         len({p for p, v in enumerate(asm.votes) if v} - direct)))
    img, fails = D.finish(asm, a.expect_crc, not a.no_probe_check)
    if img is None:
        for f in fails:
            print("FAIL:", f)
        part, missing, _, _ = asm.image()
        open(a.out + ".partial", "wb").write(part)
        open(a.out + ".missing", "w").write("".join("%04X\n" % q for q in missing))
        print("wrote %s.partial and %s.missing" % (a.out, a.out))
        return 1
    open(a.out, "wb").write(img)
    print("PASS: wrote %s (%d B) SHA-256 %s" % (a.out, len(img), hashlib.sha256(img).hexdigest()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
