"""Host tests for the hand-held capture tools: bootcap_track.py, bootcap_recover.py,
bootcap_transcribe.py. Each positive test has a negative control that must fail.

Text-level tests need nothing else. Image tests need Canon's decrypted 30D 1.0.6 FIR for the
font (SL_DEC=<path>); without it they are skipped and say so.
  SL_DEC=<30d106.dec> python3 -m unittest -v test_bootcap_track     (from tools/)
GPLv2. Part of Silver Lantern.
"""
import collections, io, os, random, tempfile, unittest, zlib
from contextlib import redirect_stdout

import numpy as np

import bootcap_decode as D
import bootcap_recover as R
import bootcap_track as T
import bootcap_transcribe as X


def dec_font():
    with open(DEC, "rb") as f:
        return D.Font(f.read())

DEC = os.environ.get("SL_DEC")
QUIET = lambda *a: None
YELLOW, WHITE, DARK = (225, 215, 145), (225, 222, 212), (20, 20, 22)   # IMG_6046 colours


def rnd_rom(seed):
    r = random.Random(seed)
    return bytes(r.getrandbits(8) for _ in range(D.WINDOW))


def lcd_frame(font, lines, origin=(300, 330), size=(616, 236), blur=1.0):
    """A 1280x720 RGB frame: the dialog as the 30D LCD shows it (glyph rows doubled, white text
    on a pale-yellow box), scaled like IMG_6046 and slightly blurred."""
    from PIL import Image, ImageFilter
    m = np.zeros((D.BOX_H, D.BOX_W), np.uint8)
    for l, s in enumerate(lines):
        x, y = D.X0, D.Y0 + D.DY * l
        for ch in s:
            adv, g = font.glyph(ch)                 # 40x24 (doubled) from bootcap_track.init
            w = min(D.GLYPH_W, D.BOX_W - x)
            if w > 0:
                m[y:y + g.shape[0], x:x + w][g[:, :w] == 1] = 1
            x += adv
    box = np.empty(m.shape + (3,), np.uint8)
    box[:] = YELLOW
    box[m == 1] = WHITE
    frame = Image.new("RGB", (1280, 720), DARK)
    frame.paste(Image.fromarray(box).resize(size, Image.BILINEAR), origin)
    return np.asarray(frame.filter(ImageFilter.GaussianBlur(blur)))


def read_frame(rgb):
    from PIL import Image
    r = T.G["reader"]
    r.set_corners(T.text_corners(T.detect(rgb)))
    rows, scores = T.read_scored(r, r.rectify(Image.fromarray(np.ascontiguousarray(rgb[..., 2]))))
    return T.canon(rows), rows, scores


@unittest.skipUnless(DEC, "SL_DEC not set: image tests skipped")
class Image_(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        T.init(DEC, "ffmpeg")
        cls.rom = rnd_rom(61)
        cls.font = T.G["reader"]
        f = dec_font()
        orig = f.glyph
        f.glyph = lambda ch: (lambda q: (q[0], np.repeat(q[1][:20], 2, axis=0)))(orig(ch))
        cls.dfont = f

    def test_glyph_h_restored(self):
        self.assertEqual(D.GLYPH_H, 20)

    def test_detect_corners(self):
        rgb = lcd_frame(self.dfont, D.page_lines(self.rom, 0x123))
        c = T.detect(rgb)
        want = [(300, 330), (916, 330), (916, 566), (300, 566)]
        for (x, y), (u, v) in zip(c, want):
            self.assertLess(abs(x - u), 3)
            self.assertLess(abs(y - v), 3)
        self.assertIsNone(T.detect(np.full((720, 1280, 3), DARK, np.uint8)))   # control: no box

    def test_doubled_glyphs_read_exact(self):
        for p in (0, 0x123, 0x97B):
            lines = D.page_lines(self.rom, p)
            got, _, _ = read_frame(lcd_frame(self.dfont, lines))
            self.assertEqual(got, lines)
            self.assertEqual(D.parse_data(got)[0], p)

    def test_control_single_height_templates_fail(self):
        """Negative control: the 20-row (undoubled) template model must not read the LCD frame."""
        from PIL import Image
        lines = D.page_lines(self.rom, 0x123)
        rgb = lcd_frame(self.dfont, lines)
        r = D.Reader(dec_font(), T.BOX, scale=1.0, margin=4)
        r.set_corners(T.text_corners(T.detect(rgb)))
        with self.assertRaises(D.Reject):
            D.parse_data(r.lines(Image.fromarray(np.ascontiguousarray(rgb[..., 2]))))

    def _misread(self, runner_up_true):
        lines = D.page_lines(self.rom, 0x2A0)
        _, rows, scores = read_frame(lcd_frame(self.dfont, lines))
        li, c = 1, 10
        t = D.HEX.index(rows[li][c])
        w = (t + 5) % 16
        rows = [list(x) for x in rows]
        rows[li][c] = D.HEX[w]
        rows = ["".join(x) for x in rows]
        sc = scores[li][0].copy()
        sc[c][w] = sc[c][t] + 0.001                  # misread by a hair
        if not runner_up_true:
            sc[c][t] = -1.0                          # the true digit is not a candidate
        scores = list(scores)
        scores[li] = (sc, scores[li][1])
        return lines, rows, scores

    def test_correct_repairs_runner_up(self):
        lines, rows, scores = self._misread(True)
        with self.assertRaises(D.Reject):
            D.parse_data(rows)
        self.assertEqual(T.correct(rows, scores), lines)

    def test_control_correct_without_true_candidate(self):
        lines, rows, scores = self._misread(False)
        self.assertIsNone(T.correct(rows, scores))


class Transcribe(unittest.TestCase):
    rom = rnd_rom(7)

    def test_unique_valid(self):
        L = D.page_lines(self.rom, 0x56)
        amb = L[0][:6] + "[%s%s]" % (L[0][6], "8" if L[0][6] != "8" else "6") + L[0][7:]
        n, ok = X.resolve([amb, L[1], L[2]])
        self.assertEqual(n, 2)
        self.assertEqual(ok, [L])

    def test_control_typo_has_no_valid(self):
        L = D.page_lines(self.rom, 0x56)
        n, ok = X.resolve([L[0], L[1], L[2][:10] + L[2][11:]])      # one digit dropped
        self.assertEqual(ok, [])

    def test_control_over_limit_refused(self):
        L = D.page_lines(self.rom, 0x56)
        wide = L[0][:5] + "".join("[0123456789ABCDEF]" for _ in range(4)) + L[0][9:]
        n, ok = X.resolve([wide, L[1], L[2]], limit=20000)
        self.assertEqual(n, 16 ** 4)
        self.assertIsNone(ok)

    def test_cli_writes_only_resolved(self):
        L = D.page_lines(self.rom, 0x56)
        M = D.page_lines(self.rom, 0x57)
        with tempfile.TemporaryDirectory() as d:
            src, out = os.path.join(d, "r.txt"), os.path.join(d, "o.txt")
            with open(src, "w") as f:
                f.write("\n".join(L) + "\n\n" + "\n".join([M[0], M[1], M[2][:10] + M[2][11:]]) + "\n")
            with redirect_stdout(io.StringIO()):
                rc = X.main([src, out])
            self.assertEqual(rc, 1)
            self.assertEqual(list(D.text_frames(out)), [L])


class Control(unittest.TestCase):
    rom = rnd_rom(11)

    def assemble(self, good, bad):
        asm = D.Assembler()
        for p in range(D.NPAGES):
            asm.add(D.page_lines(self.rom, p))
        crc = zlib.crc32(self.rom)
        used = D.WINDOW - self.rom.count(0xFF)
        for _ in range(good):
            asm.add(["CRC %08X USED %05X" % (crc, used), "", ""])
        for _ in range(bad):
            asm.add(["CRC %08X USED %05X" % (crc ^ 2, used), "", ""])       # one-digit misread
        return asm

    def test_majority_passes(self):
        asm = self.assemble(995, 5)
        asm.control = R.majority_control(asm.control, log=QUIET)
        img, fails = D.finish(asm, probe_check=False, log=QUIET)
        self.assertEqual(img, self.rom)
        self.assertEqual(fails, [])

    def test_control_without_majority_fails(self):
        img, fails = D.finish(self.assemble(995, 5), probe_check=False, log=QUIET)
        self.assertIsNone(img)

    def test_control_split_readings_kept(self):
        asm = self.assemble(90, 10)
        kept = R.majority_control(asm.control, log=QUIET)
        self.assertEqual(sum(kept.values()), 100)
        img, _ = D.finish(asm, probe_check=False, log=QUIET)
        self.assertIsNone(img)


if __name__ == "__main__":
    unittest.main()
