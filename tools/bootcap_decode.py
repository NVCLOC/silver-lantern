#!/usr/bin/env python3
"""bootcap_decode.py -- rebuild the EOS 30D bootloader window from a video of the bootcap pages.

payload/text/bootcap.c shows the 64 KB window [0xF87F0000, 0xF8800000) as 2428 data pages in
Canon's update dialog. Film the LCD while the pages run, then:

  bootcap_decode.py --dec 30d106.dec --corners X0,Y0,X1,Y1,X2,Y2,X3,Y3 VIDEO_OR_FRAMES... -o rom.bin

Inputs (any mix, merged; several videos/passes fill each other's gaps):
  *.mp4 *.mov *.avi *.mkv *.mts *.m4v  video, decoded with ffmpeg (--ffmpeg, default on PATH)
  a directory or image files          frames (PNG/JPG/...), in file-name order
  *.txt                               transcribed pages: 3 lines per frame, blank line between
--corners gives the dialog box's corners in the video frame (top-left, top-right, bottom-right,
bottom-left; the box is Canon's 560x200 dialog, text starts 20 px in). --calibrate OUT.png
writes the rectified first frame with the expected text grid, to check the corners.
Corners within about 10 px are enough: for each input the decoder fits them to the known text
grid (sub-pixel glyph-correlation peaks, least-squares homography) on its best early frames.
--dec is Canon's decrypted 30D 1.0.6 FIR: the OCR templates are the flasher's own font bitmaps.

Checks, in order (any failure: no output file, exit status 1):
  frame: three lines "xxxx " + 18 hex; page number < 0x97C; offset == the page's offset;
         CRC-16/CCITT-FALSE over (offset, page, 27 bytes) == the shown check
  page:  CRC-valid readings of one page must agree (else the majority with a strict lead;
         a tie leaves the page unresolved); the last page's overlap must equal its neighbour
  image: all 2428 pages present; CRC-32 equals every control-page CRC read from the video;
         --expect-crc if given; tools/bootrom_verify.py's hardware probe fingerprint (CRC-32
         F2139226, sector counts, landmarks) unless --no-probe-check (synthetic tests only)
--partial writes OUT.partial (missing bytes 0xFF) and OUT.missing when incomplete.
The report lists rejected frames by reason, missing page ranges and a pacing hint.
GPLv2. Part of Silver Lantern.
"""
import argparse, binascii, collections, itertools, os, re, shutil, subprocess, sys, zlib

PB, NPAGES, LAST_OFF, WINDOW = 27, 2428, 0xFFE5, 0x10000
COLS, LINES = 23, 3
BOX_W, BOX_H, X0, Y0, DX, DY = 560, 200, 20, 20, 22, 50     # sl_text.c geometry [EXEC]
GLYPH_W, GLYPH_H = 24, 20                                   # flasher font record [RE]
HEX = "0123456789ABCDEF"
DATA_RE = re.compile(r"^([0-9A-F]{4}) ([0-9A-F]{18})$")
CONTROL_RE = re.compile(r"^CRC ([0-9A-F]{8}) USED ([0-9A-F]{5})$")
DATA_SPACES = (4,)                          # space columns of a data line (23 columns used)
CONTROL0_SPACES = (3, 12, 17)               # "CRC cccccccc USED uuuuu"
VIDEO_EXT = {".mp4", ".mov", ".avi", ".mkv", ".mts", ".m4v", ".webm"}
DEC_SHA = "2f6c14d6633395c1a0366538190bcfc2b72815ce973877f321620cbe68591a5f"


# ------------------------------------------------------------------ page format (normative)

def page_offset(p):
    return p * PB if p + 1 < NPAGES else LAST_OFF


def page_check(off, p, data):
    return binascii.crc_hqx(bytes((off >> 8, off & 0xFF, p >> 8, p & 0xFF)) + bytes(data), 0xFFFF)


def page_lines(rom, p):
    """The three lines bootcap.c shows for data page p of a 64 KB window."""
    off = page_offset(p)
    d = rom[off:off + PB]
    heads = (off, page_check(off, p, d), p)
    return ["%04X %s" % (h, d[9 * l:9 * l + 9].hex().upper()) for l, h in enumerate(heads)]


class Reject(Exception):
    pass


def parse_data(lines):
    """(page, data) from three data lines, or Reject(reason)."""
    if len(lines) != 3:
        raise Reject("not three lines")
    m = [DATA_RE.match(l) for l in lines]
    if not all(m):
        raise Reject("not a data page layout")
    off, chk, p = (int(x.group(1), 16) for x in m)
    data = bytes.fromhex("".join(x.group(2) for x in m))
    if p >= NPAGES:
        raise Reject("page number out of range")
    if off != page_offset(p):
        raise Reject("offset does not match the page number")
    if chk != page_check(off, p, data):
        raise Reject("CRC-16 mismatch")
    return p, data


# ------------------------------------------------------------------ assembly and checks

class Assembler:
    def __init__(self):
        self.votes = [collections.Counter() for _ in range(NPAGES)]
        self.control = collections.Counter()      # (crc32, used) read from control pages
        self.rejects = collections.Counter()
        self.frames = self.accepted = 0

    def add(self, lines, source=None):
        """One displayed frame as text lines. Returns 'data', 'control', or a reject reason."""
        self.frames += 1
        lines = [l.rstrip() for l in lines]
        try:
            p, data = parse_data(lines)
        except Reject as e:
            m = CONTROL_RE.match(lines[0]) if lines else None
            if m:
                self.control[(int(m.group(1), 16), int(m.group(2), 16))] += 1
                return "control"
            self.rejects[str(e)] += 1
            return str(e)
        self.votes[p][data] += 1
        self.accepted += 1
        return "data"

    def resolve(self):
        """-> (pages: list of bytes|None, conflicts: list of page numbers)."""
        pages, conflicts = [], []
        for p, v in enumerate(self.votes):
            top = v.most_common(2)
            if len(top) > 1:
                conflicts.append(p)
            pages.append(top[0][0] if top and (len(top) == 1 or top[0][1] > top[1][1]) else None)
        return pages, conflicts

    def image(self):
        """-> (image bytearray with 0xFF holes, missing page list, conflicts, overlap_ok)."""
        pages, conflicts = self.resolve()
        img = bytearray(b"\xff" * WINDOW)
        for p, d in enumerate(pages):
            if d is not None and p + 1 < NPAGES:
                img[page_offset(p):page_offset(p) + PB] = d
        overlap_ok = True
        last, prev = pages[NPAGES - 1], pages[NPAGES - 2]
        if last is not None:
            if prev is not None:
                o = page_offset(NPAGES - 2) + PB - LAST_OFF
                overlap_ok = last[:o] == prev[PB - o:]
            img[LAST_OFF:] = last
        missing = [p for p, d in enumerate(pages) if d is None]
        return img, missing, conflicts, overlap_ok


def ranges(ps):
    out, start = [], None
    for i, p in enumerate(ps):
        if start is None:
            start = p
        if i + 1 == len(ps) or ps[i + 1] != p + 1:
            out.append((start, p))
            start = None
    return out


def finish(asm, expect_crc=None, probe_check=True, log=print):
    """All image-level checks. -> (image bytes or None, list of failures)."""
    img, missing, conflicts, overlap_ok = asm.image()
    fails = []
    per_page = sorted(sum(v.values()) for v in asm.votes)
    log("frames %d: data %d accepted, control %d, rejected %d" % (
        asm.frames, asm.accepted, sum(asm.control.values()), sum(asm.rejects.values())))
    for why, n in asm.rejects.most_common():
        log("  rejected %5d  %s" % (n, why))
    log("pages %d/%d; accepted readings per page min %d median %d max %d" % (
        NPAGES - len(missing), NPAGES, per_page[0], per_page[len(per_page) // 2], per_page[-1]))
    if per_page[len(per_page) // 2] < 2:
        log("  pacing: under 2 good frames per page; raise MODE (slower) for the next pass")
    elif per_page[0] >= 6:
        log("  pacing: at least 6 good frames per page; a lower MODE (faster) would also work")
    if conflicts:
        log("pages with disagreeing CRC-valid readings: %s" % " ".join("%04X" % p for p in conflicts[:20]))
    if missing:
        rs = ranges(missing)
        log("missing pages (%d): %s" % (len(missing), " ".join(
            "%04X" % a if a == b else "%04X-%04X" % (a, b) for a, b in rs[:24])))
        log("  recapture: control page, MODE 0 (STEP) or a new pass; NEXT shows the start page")
        fails.append("%d pages missing" % len(missing))
    if not overlap_ok:
        fails.append("last page disagrees with its neighbour in the overlap")
    crc = zlib.crc32(bytes(img))
    if not missing:
        log("image CRC-32 %08X" % crc)
        for (c, u), n in asm.control.items():
            used = WINDOW - bytes(img).count(0xFF)
            ok = c == crc and u == used
            log("  camera control page: CRC %08X USED %05X (%d frames) %s" % (
                c, u, n, "== image" if ok else "!= image"))
            if not ok:
                fails.append("camera control page CRC %08X/USED %05X != image" % (c, u))
        if not asm.control:
            log("  no control page read: camera CRC-32 not cross-checked")
        if expect_crc is not None and crc != expect_crc:
            fails.append("CRC-32 %08X != expected %08X" % (crc, expect_crc))
        if probe_check:
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            from bootrom_verify import mismatch
            why = mismatch(bytes(img))
            log("hardware probe fingerprint: %s" % ("match" if why is None else why))
            if why:
                fails.append("probe fingerprint: " + why)
    return (None if fails else bytes(img)), fails


# ------------------------------------------------------------------ text input

def text_frames(path):
    block = []
    with open(path, encoding="ascii", errors="replace") as f:
        text = f.read().splitlines()
    for line in text:
        if line.strip():
            block.append(line)
        elif block:
            yield block
            block = []
    if block:
        yield block


# ------------------------------------------------------------------ image input (OCR)

class Font:
    """The flasher's HCanonGothic bitmaps (tools/sl_text_fir.Font), from the decrypted FIR."""
    def __init__(self, dec):
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import hashlib
        import sl_text_fir
        if hashlib.sha256(dec).hexdigest() != DEC_SHA:
            sys.exit("refusing: --dec is not the decrypted 30D 1.0.6 FIR")
        self.f = sl_text_fir.Font(dec)

    def glyph(self, ch):
        """(advance, 20x24 0/1 numpy array)."""
        import numpy as np
        adv, bm = self.f.bitmap(ord(ch))
        a = np.zeros((GLYPH_H, GLYPH_W), np.uint8)
        for r, row in enumerate(bm[:GLYPH_H]):
            a[r, :min(len(row), GLYPH_W)] = row[:GLYPH_W]
        return adv, a


def render_box(font, lines, fg=235, bg=40):
    """The 560x200 dialog box as sl_draw draws `lines` (uint8 numpy array)."""
    import numpy as np
    im = np.full((BOX_H, BOX_W), bg, np.uint8)
    for l, s in enumerate(lines):
        x, y = X0, Y0 + DY * l
        for ch in s:
            adv, g = font.glyph(ch)
            w = min(GLYPH_W, BOX_W - x)
            if w > 0:
                sub = im[y:y + GLYPH_H, x:x + w]
                sub[g[:, :w] == 1] = fg
            x += adv
    return im


def homography(src, dst):
    """3x3 H with dst ~ H src for four point pairs."""
    import numpy as np
    A, b = [], []
    for (x, y), (u, v) in zip(src, dst):
        A.append([x, y, 1, 0, 0, 0, -u * x, -u * y]); b.append(u)
        A.append([0, 0, 0, x, y, 1, -v * x, -v * y]); b.append(v)
    h = np.linalg.solve(np.array(A, float), np.array(b, float))
    return np.append(h, 1).reshape(3, 3)


def fit_homography(src, dst):
    """Least-squares 3x3 H with dst ~ H src (normalised DLT) for N >= 4 point pairs."""
    import numpy as np

    def norm(p):
        c = p.mean(axis=0)
        s = np.sqrt(2) / max(np.sqrt(((p - c) ** 2).sum(axis=1)).mean(), 1e-9)
        return np.array([[s, 0, -s * c[0]], [0, s, -s * c[1]], [0, 0, 1]])
    Ts, Td = norm(src), norm(dst)
    s = (Ts @ np.c_[src, np.ones(len(src))].T).T
    d = (Td @ np.c_[dst, np.ones(len(dst))].T).T
    A = []
    for (x, y, _), (u, v, _) in zip(s, d):
        A.append([-x, -y, -1, 0, 0, 0, u * x, u * y, u])
        A.append([0, 0, 0, -x, -y, -1, v * x, v * y, v])
    H = np.linalg.svd(np.array(A))[2][-1].reshape(3, 3)
    H = np.linalg.inv(Td) @ H @ Ts
    return H / H[2, 2]


class Reader:
    """Template OCR of the dialog box. `scale` 0.5 works at about the LCD's own resolution
    (the 30D LCD shows the 720x480 frame buffer on about 320x240 pixels)."""

    def __init__(self, font, corners, scale=0.5, margin=3):
        import numpy as np
        assert scale in (0.5, 1.0), "scale must be 0.5 or 1"
        self.np, self.s, self.m = np, scale, margin
        k = int(round(1 / scale))
        self.cw, self.ch = GLYPH_W // k, GLYPH_H // k
        self.size = (int(BOX_W * scale), int(BOX_H * scale))
        t = []
        for c in HEX:
            g = font.glyph(c)[1].astype(np.float32)
            t.append(g.reshape(self.ch, k, self.cw, k).mean(axis=(1, 3)).ravel())
        t = np.array(t)
        t -= t.mean(axis=1, keepdims=True)
        self.T = t / np.linalg.norm(t, axis=1, keepdims=True)
        self.set_corners(corners)

    def set_corners(self, corners):
        self.corners = [tuple(p) for p in corners]
        sw, sh = self.size
        box = [(0, 0), (sw, 0), (sw, sh), (0, sh)]
        H = homography(box, corners)              # rectified (scaled box) -> frame
        self.coeffs = tuple((H / H[2, 2]).ravel()[:8])
        side = max(abs(corners[1][0] - corners[0][0]), abs(corners[2][0] - corners[3][0]))
        self.shrink = side / sw

    def rectify(self, frame):
        """PIL image (any mode) -> float32 array of the scaled box."""
        from PIL import Image, ImageFilter
        g = frame.convert("L")
        if self.shrink > 1.5:
            g = g.filter(ImageFilter.BoxBlur(self.shrink / 2))
        r = g.transform(self.size, Image.PERSPECTIVE, self.coeffs, Image.BILINEAR)
        return self.np.asarray(r, self.np.float32)

    def cells(self, a, line, dx, dy):
        np = self.np
        y = int((Y0 + DY * line) * self.s) + dy
        x0 = int(X0 * self.s) + dx
        step = int(DX * self.s)
        if y < 0 or y + self.ch > a.shape[0] or x0 < 0 or x0 + step * (COLS - 1) + self.cw > a.shape[1]:
            return None
        return np.stack([a[y:y + self.ch, x0 + step * c:x0 + step * c + self.cw].ravel()
                         for c in range(COLS)])

    def align(self, a, line, m, pol=None):
        """Best integer shift of one line: (total score, sign, scores 23x16, contrast, dx, dy)."""
        np = self.np
        best = None
        for dy in range(-m, m + 1):
            for dx in range(-m, m + 1):
                c = self.cells(a, line, dx, dy)
                if c is None:
                    continue
                e = self.cw // 6                          # neighbours bleed into the edges
                sd = c.reshape(COLS, self.ch, self.cw)[:, :, e:self.cw - e].reshape(COLS, -1).std(axis=1)
                z = c - c.mean(axis=1, keepdims=True)
                n = np.linalg.norm(z, axis=1, keepdims=True)
                sc = (z / np.where(n == 0, 1, n)) @ self.T.T
                for sign in ((1, -1) if pol is None else (pol,)):
                    tot = (sc * sign).max(axis=1).sum()
                    if best is None or tot > best[0]:
                        best = (tot, sign, sc * sign, sd, dx, dy)
        return best

    def score(self, frames, m=2):
        """Summed best-line scores of frames at the current corners (refinement objective)."""
        tot = 0.0
        for f in frames:
            a = self.rectify(f)
            for line in range(LINES):
                b = self.align(a, line, m)
                tot += b[0] if b else 0.0
        return tot

    def refine(self, frames, log=print):
        """Fit the corners to the known text grid. Each glyph cell's displacement is measured
        by its sub-pixel template-correlation peak; the homography is then re-fitted to all
        cell correspondences by least squares (3 rounds, shrinking search). The camera is
        fixed, so a few frames suffice."""
        np = self.np
        sw, sh = self.size
        box = np.array([(0, 0), (sw, 0), (sw, sh), (0, sh)], float)
        for m in (6, 3, 1):
            H = homography(box, self.corners)
            src, dst, scores = [], [], []
            for f in frames:
                a = self.rectify(f)
                for line in range(LINES):
                    b = self.align(a, line, m)
                    if b is None:
                        continue
                    sign, _, sd, ldx, ldy = b[1:]
                    ref = np.median(np.sort(sd)[COLS // 2:])
                    for col in range(COLS):
                        if ref <= 0 or sd[col] < 0.3 * ref:
                            continue
                        g = np.full((3, 3), -2.0)
                        for ey in (-1, 0, 1):
                            for ex in (-1, 0, 1):
                                c = self.cell(a, line, col, ldx + ex, ldy + ey)
                                if c is not None:
                                    g[ey + 1, ex + 1] = (c @ self.T.T * sign).max()
                        if g[1, 1] < 0.6 or g[1, 1] < g.max():
                            continue
                        sub = [ldx + self._peak(g[1, :]), ldy + self._peak(g[:, 1])]
                        x = (X0 + DX * col) * self.s + self.cw / 2
                        y = (Y0 + DY * line) * self.s + self.ch / 2
                        src.append((x, y))
                        p = H @ (x + sub[0], y + sub[1], 1)
                        dst.append((p[0] / p[2], p[1] / p[2]))
                        scores.append(g[1, 1])
            if len(src) < 12:
                log("corner refinement: too few readable cells (%d); corners unchanged" % len(src))
                return self.corners
            H2 = fit_homography(np.array(src), np.array(dst))
            c = H2 @ np.c_[box, np.ones(4)].T
            self.set_corners([(c[0, i] / c[2, i], c[1, i] / c[2, i]) for i in range(4)])
        log("corners refined to %s from %d cells (mean peak %.2f)" % (
            ",".join("%.1f,%.1f" % p for p in self.corners), len(src), float(np.mean(scores))))
        return self.corners

    @staticmethod
    def _peak(v):
        """Sub-pixel offset of the maximum of three samples at -1, 0, 1 (parabola)."""
        d = v[0] - 2 * v[1] + v[2]
        return 0.0 if d >= 0 or min(v) < -1 else max(-0.5, min(0.5, 0.5 * (v[0] - v[2]) / d))

    def cell(self, a, line, col, dx, dy):
        """One normalised cell vector, or None outside the box."""
        np = self.np
        y = int((Y0 + DY * line) * self.s) + dy
        x = int((X0 + DX * col) * self.s) + dx
        if y < 0 or x < 0 or y + self.ch > a.shape[0] or x + self.cw > a.shape[1]:
            return None
        v = a[y:y + self.ch, x:x + self.cw].ravel()
        v = v - v.mean()
        n = np.linalg.norm(v)
        return v / n if n else v

    def read(self, a):
        """Three text lines from a rectified box (hex glyphs and spaces only)."""
        np = self.np
        out, pol = [], None
        for line in range(LINES):
            best = self.align(a, line, self.m, pol)
            if best is None:
                out.append("")
                continue
            _, sign, sc, sd, dx, dy = best
            pol = sign if pol is None else pol
            ref = np.median(np.sort(sd)[COLS // 2:])
            text = "".join(" " if ref <= 0 or sd[c] < 0.3 * ref else HEX[int(sc[c].argmax())]
                           for c in range(COLS))
            out.append(text.rstrip())
        return out

    def lines(self, frame):
        """Text lines of one frame: data layout as read; control line 0 in its canonical form."""
        rows = self.read(self.rectify(frame))
        sp = [tuple(i for i, ch in enumerate(r) if ch == " ") for r in rows]
        if all(len(r) == 23 for r in rows) and all(s == DATA_SPACES for s in sp):
            return rows
        if rows and len(rows[0]) == 23 and sp[0] == CONTROL0_SPACES:
            r = rows[0]
            return ["CRC %s USED %s" % (r[4:12], r[18:23])] + rows[1:]
        return rows


def fit_corners(reader, given, frames, log=print):
    """Refine the corners from several frame triplets and keep the candidate (the given corners
    included) under which the most of `frames` read as CRC-valid pages. A fit that locks onto
    a wrong grid therefore cannot replace better corners."""
    def valid(corners):
        reader.set_corners(corners)
        n = 0
        for f in frames:
            try:
                parse_data(reader.lines(f))
                n += 1
            except Reject:
                pass
        return n
    reader.set_corners(given)
    ranked = sorted(frames, key=lambda f: -reader.score([f], 4))
    cands = [list(given)]
    for k in range(3):
        trio = ranked[k::3][:3]
        if len(trio) == 3:
            reader.set_corners(given)
            cands.append(list(reader.refine(trio, log=lambda *a: None)))
    scored = [(valid(c), -i, c) for i, c in enumerate(cands)]
    n, i, best = max(scored)
    reader.set_corners(best)
    log("corners %s: %d of %d early frames valid (candidates %s)" % (
        "as given" if i == 0 else "refined to " + ",".join("%.1f,%.1f" % tuple(p) for p in best),
        n, len(frames), " ".join(str(v) for v, _, _ in scored)))
    return best


def image_frames(paths):
    from PIL import Image
    for p in paths:
        with Image.open(p) as im:
            im.load()
            yield p, im


def tool_path(path, exe):
    """A path a Windows ffmpeg.exe called from WSL can open (wslpath -w); else unchanged."""
    if exe.lower().endswith(".exe") and sys.platform.startswith("linux") and shutil.which("wslpath"):
        return subprocess.run(["wslpath", "-w", os.path.abspath(path)], capture_output=True,
                              text=True, check=True).stdout.strip()
    return path


def video_frames(path, ffmpeg, ffprobe, fps=None):
    from PIL import Image
    probe = subprocess.run([ffprobe, "-v", "error", "-select_streams", "v:0", "-show_entries",
                            "stream=width,height", "-of", "csv=p=0", tool_path(path, ffprobe)],
                           capture_output=True, text=True, check=True)
    w, h = (int(x) for x in probe.stdout.strip().split(",")[:2])
    vf = ["-vf", "fps=%s" % fps] if fps else []
    cmd = [ffmpeg, "-v", "error", "-i", tool_path(path, ffmpeg)] + vf + ["-f", "rawvideo", "-pix_fmt", "gray", "-"]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE)
    try:
        n = 0
        while True:
            buf = proc.stdout.read(w * h)
            if len(buf) < w * h:
                break
            yield "%s#%d" % (path, n), Image.frombytes("L", (w, h), buf)
            n += 1
    finally:
        proc.stdout.close()
        if proc.wait() != 0:
            raise RuntimeError("ffmpeg failed on %s" % path)


# ------------------------------------------------------------------ command line

def main(argv=None):
    ap = argparse.ArgumentParser(description="Rebuild the 30D bootloader window from bootcap video.",
                                 formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument("inputs", nargs="+")
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--dec", help="decrypted Canon 30D 1.0.6 FIR (font templates)")
    ap.add_argument("--corners", help="X0,Y0,X1,Y1,X2,Y2,X3,Y3 of the dialog box in the frame")
    ap.add_argument("--scale", type=float, default=0.5)
    ap.add_argument("--fps", help="resample video to this rate before reading")
    ap.add_argument("--ffmpeg", default=shutil.which("ffmpeg") or shutil.which("ffmpeg.exe") or "ffmpeg")
    ap.add_argument("--ffprobe", default=shutil.which("ffprobe") or shutil.which("ffprobe.exe") or "ffprobe")
    ap.add_argument("--calibrate", metavar="PNG", help="write the rectified first frame with the grid")
    ap.add_argument("--expect-crc", type=lambda s: int(s, 16))
    ap.add_argument("--no-probe-check", action="store_true",
                    help="skip the hardware probe fingerprint (synthetic tests only)")
    ap.add_argument("--partial", action="store_true")
    ap.add_argument("--no-refine", action="store_true",
                    help="use --corners as given (default: fit them to the text grid per input)")
    a = ap.parse_args(argv)

    asm, reader = Assembler(), None
    texts, images, videos = [], [], []
    for p in a.inputs:
        ext = os.path.splitext(p)[1].lower()
        if os.path.isdir(p):
            images += sorted(os.path.join(p, f) for f in os.listdir(p)
                             if os.path.splitext(f)[1].lower() in (".png", ".jpg", ".jpeg", ".bmp", ".tif", ".tiff"))
        elif ext == ".txt":
            texts.append(p)
        elif ext in VIDEO_EXT:
            videos.append(p)
        else:
            images.append(p)
    if images or videos:
        if not (a.dec and a.corners):
            ap.error("image or video input needs --dec and --corners")
        c = [float(v) for v in a.corners.split(",")]
        if len(c) != 8:
            ap.error("--corners needs 8 numbers")
        with open(a.dec, "rb") as f:
            dec = f.read()
        given = list(zip(c[::2], c[1::2]))
        reader = Reader(Font(dec), given, a.scale)
    for t in texts:
        for fr in text_frames(t):
            asm.add(fr, t)
    sources = ([image_frames(images)] if images else []) + \
        [video_frames(v, a.ffmpeg, a.ffprobe, a.fps) for v in videos]
    for k, src in enumerate(sources):
        head = list(itertools.islice(src, 30))
        if not head:
            continue
        if not a.no_refine:                 # per input: the camera may have moved between passes
            fit_corners(reader, given, [f for _, f in head])
        if k == 0 and a.calibrate:
            calibrate(reader, head[0][1], a.calibrate)
        for name, im in itertools.chain(head, src):
            asm.add(reader.lines(im), name)
    img, fails = finish(asm, a.expect_crc, not a.no_probe_check)
    if img is None:
        for f in fails:
            print("FAIL:", f)
        if a.partial:
            part, missing, _, _ = asm.image()
            with open(a.out + ".partial", "wb") as f:
                f.write(part)
            with open(a.out + ".missing", "w") as f:
                f.write("".join("%04X\n" % p for p in missing))
            print("wrote %s.partial and %s.missing" % (a.out, a.out))
        return 1
    with open(a.out, "wb") as f:
        f.write(img)
    import hashlib
    print("PASS: wrote %s (%d B) SHA-256 %s" % (a.out, len(img), hashlib.sha256(img).hexdigest()))
    return 0


def calibrate(reader, frame, path):
    from PIL import Image
    np = reader.np
    a = reader.rectify(frame)
    im = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).convert("RGB")
    px = im.load()
    for line in range(LINES):
        for col in range(COLS):
            x = int((X0 + DX * col) * reader.s)
            y = int((Y0 + DY * line) * reader.s)
            for i in range(reader.cw):
                for yy in (y, y + reader.ch - 1):
                    if 0 <= x + i < im.width and 0 <= yy < im.height:
                        px[x + i, yy] = (255, 0, 0)
    im.save(path)
    print("calibration: %s; first frame reads %r" % (path, reader.read(a)))


if __name__ == "__main__":
    sys.exit(main())
