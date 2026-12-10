#!/usr/bin/env python3
"""bootcap_recover.py -- targeted recovery of pages missing after bootcap_track.py.

For each missing page p, the frames that showed it lie between the last direct reading of a page
< p and the first direct reading of a page > p (same frames.txt order). Those frames are re-read:
  1. CRC-guided correction with a wider search (k least-certain cells, singles and pairs);
  2. the mean of the frames' rectified boxes (all window frames, and each run of 2-4 adjacent
     frames), read and corrected the same way.
A candidate counts only if it parses as page p (layout, offset, CRC-16) and is the unique valid
candidate of its attempt. Recovered readings are added to the Assembler from bootcap_track's
direct + corrected readings, then any --text transcriptions (bootcap_decode .txt format, e.g.
from bootcap_transcribe.py) as ordinary frames, and bootcap_decode.finish runs all image checks.

Control pages carry no check digits, so OCR noise there is not rejected per frame; finish()
compares the image with the reading shared by >= 99 % of control frames (majority_control) and
the dropped minority readings are listed. Below 99 % all readings are kept (finish then fails).

usage: bootcap_recover.py DEC VIDEO OUT [--ffmpeg X --ffprobe X] [--missing LIST] [--text TXT]...
       [--expect-crc HEX]
"""
import argparse, collections, hashlib, json, os, subprocess, sys
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bootcap_track as T


def frames_of(video, t0, idxs, w, h):
    cmd = [T.G["ffmpeg"], "-v", "error", "-ss", "%.3f" % t0, "-i", video, "-t", "10.000",
           "-map", "0:v:0", "-f", "rawvideo", "-pix_fmt", "rgb24", "-"]
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE)
    out, n, want = {}, 0, set(idxs)
    try:
        while n <= max(want):
            buf = p.stdout.read(w * h * 3)
            if len(buf) < w * h * 3:
                break
            if n in want:
                out[n] = np.frombuffer(buf, np.uint8).reshape(h, w, 3).copy()
            n += 1
    finally:
        p.stdout.close(); p.kill(); p.wait()
    return out


def attempt(D, r, a, p, k):
    rows, scores = T.read_scored(r, a)
    lines = T.canon(rows)
    try:
        q, _ = D.parse_data(lines)
        return lines if q == p else None
    except D.Reject:
        pass
    fx = T.correct(rows, scores, k=k)
    if fx is not None and D.parse_data(fx)[0] == p:
        return fx
    return None


def majority_control(control, share=0.99, log=print):
    """-> Counter keeping only the control reading of >= `share` of frames (else unchanged)."""
    tot = sum(control.values())
    if not tot:
        return control
    (top, n), = control.most_common(1)
    if n < share * tot:
        log("control page readings not >= %d %% unanimous (%d of %d); all kept" % (share * 100, n, tot))
        return control
    for (c, u), k in control.items():
        if (c, u) != top:
            log("control page minority reading dropped: CRC %08X USED %05X (%d of %d frames)" % (c, u, k, tot))
    return collections.Counter({top: n})


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dec"); ap.add_argument("video"); ap.add_argument("out")
    ap.add_argument("--ffmpeg", default="ffmpeg"); ap.add_argument("--ffprobe", default="ffprobe")
    ap.add_argument("--expect-crc", type=lambda s: int(s, 16))
    ap.add_argument("--missing", help="page list to recover (default OUT.missing)")
    ap.add_argument("--text", action="append", default=[],
                    help="transcribed frames (bootcap_decode .txt format), added after recovery")
    a = ap.parse_args()
    T.init(a.dec, a.ffmpeg)
    D, r = T.D, T.G["reader"]
    info = json.loads(subprocess.run([a.ffprobe, "-v", "error", "-select_streams", "v:0", "-show_entries",
                                      "stream=width,height", "-of", "json", a.video],
                                     capture_output=True, text=True, check=True).stdout)
    w, h = info["streams"][0]["width"], info["streams"][0]["height"]

    asm = D.Assembler()
    order = []                                   # (t0, n, page or None)
    for l in open(a.out + ".frames.txt"):
        f = l.rstrip("\n").split("\t")
        t0, n = f[0].split("#")
        pg = None
        if f[1] == "NOBOX":
            asm.frames += 1; asm.rejects["no dialog box found"] += 1
        else:
            kind = asm.add(f[2].split(" | "), f[0])
            if kind == "data":
                pg = D.parse_data(f[2].split(" | "))[0]
        order.append((float(t0), int(n), pg))
    direct = {p for p, v in enumerate(asm.votes) if v}
    for l in open(a.out + ".corrected.txt"):
        name, p, tag, txt = l.rstrip("\n").split("\t")
        if tag == "used":
            asm.votes[int(p, 16)][D.parse_data(txt.split(" | "))[1]] += 1
    missing = [int(x, 16) for x in open(a.missing or a.out + ".missing").read().split()]
    print("missing before recovery: %s" % " ".join("%04X" % p for p in missing))

    for p in missing:
        # window: frames after the last reading of a page < p and before the first of a page > p,
        # around the place where p-1 / p+1 appear (first pass only)
        lo = hi = None
        for i, (_, _, pg) in enumerate(order):
            if pg is not None and p - 3 <= pg < p:
                lo = i
            if pg is not None and p < pg <= p + 3 and lo is not None:
                hi = i
                break
        if lo is None or hi is None:
            print("%04X: no bracketing readings" % p); continue
        win = order[lo + 1:hi]
        by_seg = collections.defaultdict(list)
        for t0, n, _ in win:
            by_seg[t0].append(n)
        rgbs = []
        for t0, ns in sorted(by_seg.items()):
            fr = frames_of(a.video, t0, ns, w, h)
            rgbs += [fr[n] for n in sorted(fr)]
        arrs = []
        for rgb in rgbs:
            s = T.detect(rgb)
            if s is None:
                continue
            r.set_corners(T.text_corners(s))
            arrs.append(r.rectify(Image.fromarray(np.ascontiguousarray(rgb[..., 2]))))
        got = collections.Counter()
        how = collections.Counter()
        for k in (4, 6, 8):
            for x in arrs:
                L = attempt(D, r, x, p, k)
                if L:
                    got[D.parse_data(L)[1]] += 1; how["frame k=%d" % k] += 1
            if got:
                break
        if not got:
            for m in (2, 3, 4):
                for i in range(len(arrs) - m + 1):
                    L = attempt(D, r, np.mean(arrs[i:i + m], axis=0), p, 6)
                    if L:
                        got[D.parse_data(L)[1]] += 1; how["mean of %d" % m] += 1
            if len(arrs) > 1:
                L = attempt(D, r, np.mean(arrs, axis=0), p, 6)
                if L:
                    got[D.parse_data(L)[1]] += 1; how["mean of all %d" % len(arrs)] += 1
        print("%04X: window %d frames (%d with box): %s %s" % (
            p, len(win), len(arrs), "recovered" if got else "NOT recovered",
            dict(how) if got else ""))
        if len(got) > 1:
            print("   distinct data readings: %d (votes %s)" % (len(got), list(got.values())))
        for data, c in got.items():
            asm.votes[p][data] += c

    for t in a.text:
        for fr in D.text_frames(t):
            kind = asm.add(fr, t)
            print("transcribed %s: %s" % (fr[2][:4], kind))
    asm.control = majority_control(asm.control)
    img, fails = D.finish(asm, a.expect_crc, True)
    if img is None:
        for f in fails:
            print("FAIL:", f)
        part, miss, _, _ = asm.image()
        open(a.out + ".partial", "wb").write(part)
        open(a.out + ".missing", "w").write("".join("%04X\n" % q for q in miss))
        print("wrote %s.partial and %s.missing" % (a.out, a.out))
        return 1
    open(a.out, "wb").write(img)
    print("PASS: wrote %s (%d B) SHA-256 %s" % (a.out, len(img), hashlib.sha256(img).hexdigest()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
