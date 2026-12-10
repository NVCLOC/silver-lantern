#!/usr/bin/env python3
"""bootcap_transcribe.py -- check by-eye readings of bootcap pages against their CRC-16.

Input: blocks of three lines (blank line between blocks), each a data page as shown on the LCD.
A digit that is not certain by eye is written as a set, e.g. `E1[68]0200...`. Every combination
is parsed with bootcap_decode.parse_data (layout, page range, offset/page pairing, CRC-16). A page
is written to OUT (bootcap_decode .txt format) only if exactly one combination is valid; zero or
several valid combinations are reported and the page is left out. Searches over more than
--max combinations are refused, since CRC-16 alone admits about one chance match per 65,536.
The image CRC-32 / camera control page / probe checks in bootcap_decode.finish still apply to
whatever this writes. Transcriptions of ROM pages are Canon data: keep them out of git.

usage: bootcap_transcribe.py READINGS OUT [--max 20000]
"""
import argparse, itertools, os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bootcap_decode as D


def _parts(line):
    return re.findall(r"\[[^\]]+\]|.", line)


def expand(line):
    parts = _parts(line)
    return ["".join(c) for c in itertools.product(*[p[1:-1] if p.startswith("[") else p for p in parts])]


def resolve(block, limit=20000):
    """-> (number of combinations, list of valid 3-line readings, or None if over `limit`)."""
    n = 1
    for line in block:                    # count first: never expand an oversized block
        for part in _parts(line):
            n *= len(part[1:-1]) if part.startswith("[") else 1
            if n > limit:
                return n, None
    cands = [expand(l) for l in block]
    ok = []
    for combo in itertools.product(*cands):
        try:
            D.parse_data(list(combo))
        except D.Reject:
            continue
        ok.append(list(combo))
    return n, ok


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("readings"); ap.add_argument("out")
    ap.add_argument("--max", type=int, default=20000)
    a = ap.parse_args(argv)
    good, bad = [], 0
    for block in D.text_frames(a.readings):
        n, ok = resolve(block, a.max)
        tag = block[2][:4] if len(block) > 2 else "?"
        if ok is None:
            print("%s: %d combinations > --max %d, refused" % (tag, n, a.max)); bad += 1
        elif len(ok) != 1:
            print("%s: %d combinations, %d valid: not written" % (tag, n, len(ok))); bad += 1
        else:
            print("%s: %d combinations, 1 valid: %s" % (tag, n, " | ".join(ok[0])))
            good.append("\n".join(ok[0]))
    with open(a.out, "w") as f:
        f.write("\n\n".join(good) + ("\n" if good else ""))
    print("wrote %d page(s) to %s; %d unresolved" % (len(good), a.out, bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
