"""Host tests for tools/bootcap_decode.py: reconstruction, error detection, OCR on simulated video.

Text-level tests need nothing else. Image and video tests need Canon's decrypted 30D 1.0.6 FIR
for the font (SL_DEC=<path>); the video test also needs ffmpeg/ffprobe (on PATH or SL_FFMPEG /
SL_FFPROBE). Without them those tests are skipped and say so.
  SL_DEC=<30d106.dec> python3 -m unittest -v test_bootcap_decode     (from tools/)
GPLv2. Part of Silver Lantern.
"""
import collections, io, os, random, shutil, subprocess, tempfile, unittest, zlib
from contextlib import redirect_stdout

import bootcap_decode as D
from test_bootrom_verify import sample

DEC = os.environ.get("SL_DEC")
FFMPEG = os.environ.get("SL_FFMPEG") or shutil.which("ffmpeg") or shutil.which("ffmpeg.exe")
FFPROBE = os.environ.get("SL_FFPROBE") or shutil.which("ffprobe") or shutil.which("ffprobe.exe")
QUIET = lambda *a: None
# A temp dir a Windows ffmpeg.exe can also open when the tests run under WSL.
SHARED_TMP = os.environ.get("SL_TMP") or os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "tmp")
os.makedirs(SHARED_TMP, exist_ok=True)


def read(path):
    with open(path, "rb") as f:
        b = f.read()
    return b if not path.endswith(".missing") else b.decode()


def write(path, text):
    with open(path, "w") as f:
        f.write(text)


def rnd_rom(seed):
    r = random.Random(seed)
    return bytes(r.getrandbits(8) for _ in range(D.WINDOW))


def forge(rom, p, data):
    """A CRC-valid page p showing `data` (what an undetectable misread would look like)."""
    off = D.page_offset(p)
    img = bytearray(rom)
    img[off:off + D.PB] = data
    return D.page_lines(bytes(img), p)


def assemble(frames):
    asm = D.Assembler()
    for f in frames:
        asm.add(f)
    return asm


class TextLevel(unittest.TestCase):
    rom = rnd_rom(1)

    def pages(self, rom=None):
        rom = rom or self.rom
        return [D.page_lines(rom, p) for p in range(D.NPAGES)]

    def test_round_trip_and_layout(self):
        pages = self.pages()
        self.assertEqual(len(pages), 2428)
        self.assertTrue(all(len(l) == 23 for f in pages for l in f))
        self.assertEqual(pages[-1][0][:4], "FFE5")
        self.assertEqual(pages[1][0][:4], "001B")
        img, fails = D.finish(assemble(pages), zlib.crc32(self.rom), False, QUIET)
        self.assertEqual((img, fails), (self.rom, []))

    def test_every_byte_covered_once_except_overlap(self):
        cover = [0] * D.WINDOW
        for p in range(D.NPAGES):
            for o in range(D.page_offset(p), D.page_offset(p) + D.PB):
                cover[o] += 1
        self.assertEqual(min(cover), 1)
        self.assertEqual([o for o, n in enumerate(cover) if n > 1], list(range(0xFFE5, 0xFFF9)))

    def test_single_character_error_rejected_and_recovered_from_another_frame(self):
        pages = self.pages()
        bad = list(pages[100])
        ch = bad[1][10]
        bad[1] = bad[1][:10] + ("0" if ch != "0" else "1") + bad[1][11:]
        asm = assemble(pages + [bad])
        self.assertEqual(asm.rejects["CRC-16 mismatch"], 1)
        img, fails = D.finish(asm, None, False, QUIET)
        self.assertEqual(img, self.rom)

    def test_every_single_hex_digit_error_is_detected(self):
        for p in (0, 1234, D.NPAGES - 1):
            good = D.page_lines(self.rom, p)
            for l in range(3):
                for c in [i for i in range(23) if i != 4]:
                    for d in D.HEX:
                        if d == good[l][c]:
                            continue
                        f = list(good)
                        f[l] = f[l][:c] + d + f[l][c + 1:]
                        with self.assertRaises(D.Reject):
                            D.parse_data(f)

    def test_torn_frames_rejected(self):
        a, b = D.page_lines(self.rom, 7), D.page_lines(self.rom, 8)
        for torn in ([b[0], a[1], a[2]], [b[0], b[1], a[2]], [a[0], a[1], b[2]]):
            with self.assertRaises(D.Reject):
                D.parse_data(torn)

    def test_structure_errors(self):
        f = D.page_lines(self.rom, 3)
        with self.assertRaisesRegex(D.Reject, "offset does not match"):
            D.parse_data(D.page_lines(self.rom, 3)[:0] + ["0000" + f[0][4:]] + f[1:])
        with self.assertRaisesRegex(D.Reject, "out of range"):
            D.parse_data(f[:2] + ["097C" + f[2][4:]])
        with self.assertRaisesRegex(D.Reject, "layout"):
            D.parse_data([l[:22] for l in f])
        with self.assertRaisesRegex(D.Reject, "three lines"):
            D.parse_data(f[:2])

    def test_missing_pages_fail_and_are_listed(self):
        pages = self.pages()
        keep = [f for p, f in enumerate(pages) if p not in (5, 6, 7, 2000)]
        out = io.StringIO()
        img, fails = D.finish(assemble(keep), None, False, lambda *a: print(*a, file=out))
        self.assertIsNone(img)
        self.assertIn("4 pages missing", fails)
        self.assertIn("0005-0007 07D0", out.getvalue())
        part, missing, _, _ = assemble(keep).image()
        self.assertEqual(missing, [5, 6, 7, 2000])
        self.assertEqual(part[D.page_offset(5):D.page_offset(8)], b"\xff" * (3 * D.PB))
        self.assertEqual(part[:D.page_offset(5)], self.rom[:D.page_offset(5)])

    def test_conflicting_valid_readings(self):
        pages = self.pages()
        p = 42
        alt = forge(self.rom, p, bytes(27))
        img, fails = D.finish(assemble(pages + [alt]), None, False, QUIET)        # 1:1 tie
        self.assertIsNone(img)
        self.assertIn("1 pages missing", fails)
        img, fails = D.finish(assemble(pages + [pages[p], alt]), None, False, QUIET)  # 2:1
        self.assertEqual(img, self.rom)

    def test_last_page_overlap_must_agree(self):
        pages = self.pages()
        last = bytearray(self.rom[D.LAST_OFF:])
        last[0] ^= 0xFF
        pages[-1] = forge(self.rom, D.NPAGES - 1, bytes(last))
        img, fails = D.finish(assemble(pages), None, False, QUIET)
        self.assertIsNone(img)
        self.assertIn("last page disagrees with its neighbour in the overlap", fails)

    def control(self, crc, used):
        return ["CRC %08X USED %05X" % (crc, used), "NEXT 0000/097C PASS 1", "MODE 5 BURST 80"]

    def test_camera_crc_cross_check(self):
        used = D.WINDOW - self.rom.count(0xFF)
        good = self.pages() + [self.control(zlib.crc32(self.rom), used)]
        img, fails = D.finish(assemble(good), None, False, QUIET)
        self.assertEqual(img, self.rom)
        bad = self.pages() + [self.control(zlib.crc32(self.rom) ^ 1, used)]
        img, fails = D.finish(assemble(bad), None, False, QUIET)
        self.assertIsNone(img)
        self.assertTrue(any("camera control page" in f for f in fails))

    def test_expected_crc(self):
        img, fails = D.finish(assemble(self.pages()), zlib.crc32(self.rom) ^ 1, False, QUIET)
        self.assertIsNone(img)
        self.assertTrue(any("expected" in f for f in fails))

    def test_hardware_probe_fingerprint(self):
        probe = bytes(sample())
        img, fails = D.finish(assemble(self.pages(probe)), 0xF2139226, True, QUIET)
        self.assertEqual((img, fails), (probe, []))
        img, fails = D.finish(assemble(self.pages()), None, True, QUIET)
        self.assertIsNone(img)
        self.assertTrue(any("probe fingerprint" in f for f in fails))

    def test_cli_text_input_and_partial(self):
        d = tempfile.mkdtemp()
        try:
            txt = os.path.join(d, "pages.txt")
            write(txt, "\n\n".join("\n".join(f) for f in self.pages()[::-1]) + "\n")
            out = os.path.join(d, "rom.bin")
            with redirect_stdout(io.StringIO()):
                self.assertEqual(D.main([txt, "-o", out, "--no-probe-check"]), 0)
            self.assertEqual(read(out), self.rom)
            short = os.path.join(d, "short.txt")
            write(short, "\n\n".join("\n".join(f) for f in self.pages()[:100]))
            with redirect_stdout(io.StringIO()):
                self.assertEqual(D.main([short, "-o", out + "2", "--no-probe-check", "--partial"]), 1)
            self.assertFalse(os.path.exists(out + "2"))
            self.assertEqual(len(read(out + "2.missing").split()), D.NPAGES - 100)
        finally:
            shutil.rmtree(d)


# ------------------------------------------------------------------ simulated camera

CORNERS = [(178.0, 141.0), (806.0, 160.0), (793.0, 392.0), (166.0, 371.0)]
OFF = [(x + dx, y + dy) for (x, y), (dx, dy) in zip(CORNERS, ((9, -7), (-8, 9), (7, 10), (-10, -6)))]
FRAME = (960, 540)


def camera(box, seed, corners=CORNERS, blur=0.9, noise=5.0, dark_text=False):
    """A filmed LCD: the box resampled to about LCD resolution, perspective, blur, noise."""
    import numpy as np
    from PIL import Image, ImageFilter
    r = np.random.default_rng(seed)
    if dark_text:
        box = 255 - box
    lcd = Image.fromarray(box).resize((252, 100), Image.BOX)        # ~320x240 panel sampling
    H = D.homography(corners, [(0, 0), (252, 0), (252, 100), (0, 100)])
    coeffs = tuple((H / H[2, 2]).ravel()[:8])
    fr = lcd.transform(FRAME, Image.PERSPECTIVE, coeffs, Image.BILINEAR, fillcolor=90)
    fr = fr.filter(ImageFilter.GaussianBlur(blur))
    a = np.asarray(fr, np.float32) * r.uniform(0.8, 1.1) + r.uniform(-15, 15)
    a += r.normal(0, noise, a.shape)
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))


def film(font, rom, pages, seed, torn=0.10, smear=0.06, dark_text=False, per=(1, 2)):
    """(frame, clean) pairs of a paced capture run: the control page, then per page possibly one
    transition frame caught mid-redraw (torn) or across the change (smeared), then 1-2 clean
    frames of the page."""
    import numpy as np
    r = random.Random(seed)
    used = D.WINDOW - rom.count(0xFF)
    ctl = ["CRC %08X USED %05X" % (zlib.crc32(rom), used), "NEXT 0000/097C PASS 0", "MODE 5 BURST 80"]
    yield camera(D.render_box(font, ctl), seed, dark_text=dark_text), True
    prev = None
    for p in pages:
        cur = D.render_box(font, D.page_lines(rom, p))
        if prev is not None:
            x = r.random()
            if x < torn:                                    # top lines already redrawn
                cut = r.randrange(30, 170)
                yield camera(np.vstack([cur[:cut], prev[cut:]]), r.getrandbits(32), dark_text=dark_text), False
            elif x < torn + smear:
                mix = ((cur.astype(np.uint16) + prev) // 2).astype(np.uint8)
                yield camera(mix, r.getrandbits(32), dark_text=dark_text), False
        for _ in range(r.choice(per)):
            yield camera(cur, r.getrandbits(32), dark_text=dark_text), True
        prev = cur


@unittest.skipUnless(DEC, "SL_DEC (decrypted 30D 1.0.6 FIR) not set: OCR tests skipped")
class ImageLevel(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.font = D.Font(read(DEC))
        cls.reader = D.Reader(cls.font, CORNERS)

    def test_reads_rendered_pages_exactly(self):
        rom = rnd_rom(2)
        for p in (0, 1, 777, D.NPAGES - 1):
            for dark in (False, True):
                lines = self.reader.lines(camera(D.render_box(self.font, D.page_lines(rom, p)), p, dark_text=dark))
                self.assertEqual(lines, D.page_lines(rom, p))

    def test_control_page_crc_is_read(self):
        lines = ["CRC F2139226 USED 0E496", "NEXT 0080/097C PASS 0", "MODE 5 BURST 80"]
        got = self.reader.lines(camera(D.render_box(self.font, lines), 9))
        self.assertEqual(got[0], lines[0])

    def test_corner_refinement(self):
        """Hand-picked corners off by up to 10 px: unrefined they misread, refined they read
        every frame (and the fit lands within a pixel of the true text grid)."""
        rom = rnd_rom(3)
        r = D.Reader(self.font, OFF)
        fs = [(p, camera(D.render_box(self.font, D.page_lines(rom, p)), p)) for p in range(50, 70)]
        self.assertGreater(sum(r.lines(f) != D.page_lines(rom, p) for p, f in fs), 10)
        r.refine([f for _, f in fs[:3]], log=QUIET)
        self.assertEqual([p for p, f in fs if r.lines(f) != D.page_lines(rom, p)], [])
        H, Ht = (D.homography([(0, 0), (280, 0), (280, 100), (0, 100)], c) for c in (r.corners, CORNERS))
        for x, y in ((10, 10), (263, 10), (10, 70), (263, 70)):          # text-grid extremes
            p, q = H @ (x, y, 1), Ht @ (x, y, 1)
            self.assertLess(abs(p[:2] / p[2] - q[:2] / q[2]).max(), 1.0)

    def test_full_window_from_simulated_frames(self):
        rom = bytes(sample())
        asm = D.Assembler()
        n = collections.Counter()
        frames = film(self.font, rom, list(range(D.NPAGES)), 11)
        head = [next(frames) for _ in range(6)]
        r = D.Reader(self.font, OFF)
        r.refine([f for f, _ in head[1:4]], log=QUIET)
        for f, clean in head + list(frames):
            got = asm.add(r.lines(f))
            n[(clean, got in ("data", "control"))] += 1
        img, fails = D.finish(asm, 0xF2139226, True, QUIET)
        self.assertEqual(fails, [])
        self.assertEqual(img, rom)
        self.assertEqual(n[(True, False)], 0, "clean frames misread: %r" % n)
        self.assertGreater(n[(False, False)], 300, "torn/smeared frames must be rejected: %r" % n)
        # A transition frame may still show one whole page (a cut between text lines); it is
        # then a correct reading. No CRC-valid reading may disagree with the true page:
        self.assertEqual(asm.resolve()[1], [], "pages with a wrong CRC-valid reading")
        self.assertTrue(all(set(v) == {rom[D.page_offset(p):D.page_offset(p) + D.PB]}
                            for p, v in enumerate(asm.votes)))


@unittest.skipUnless(DEC and FFMPEG and FFPROBE, "SL_DEC or ffmpeg/ffprobe missing: video test skipped")
class VideoLevel(unittest.TestCase):
    def test_h264_video_two_passes(self):
        """Pass 1 drops a range of pages (the operator looked away); pass 2 fills it. Both are
        encoded with x264 (lossy, 4:2:0) and read back through ffmpeg, at the paced rate the
        procedure asks for (2-3 clean frames per page plus transition frames)."""
        font = D.Font(read(DEC))
        rom = rnd_rom(4)
        d = tempfile.mkdtemp(dir=SHARED_TMP)
        try:
            vids = []
            for n, pages in enumerate((list(range(0, 1500)) + list(range(1700, D.NPAGES)),
                                       list(range(1450, 1750)))):
                fd = os.path.join(d, "f%d" % n)
                os.mkdir(fd)
                for i, (f, _) in enumerate(film(font, rom, pages, 20 + n, per=(2, 3))):
                    f.save(os.path.join(fd, "%06d.png" % i))
                v = os.path.join(d, "pass%d.mp4" % n)
                subprocess.run([FFMPEG, "-v", "error", "-framerate", "30", "-i",
                                D.tool_path(os.path.join(fd, "%06d.png"), FFMPEG),
                                "-c:v", "libx264", "-crf", "23", "-pix_fmt", "yuv420p",
                                D.tool_path(v, FFMPEG)], check=True)
                vids.append(v)
            out = os.path.join(d, "rom.bin")
            corners = ",".join("%g,%g" % c for c in OFF)
            log = io.StringIO()
            with redirect_stdout(log):
                rc = D.main(vids[:1] + ["-o", out, "--dec", DEC, "--corners", corners, "--no-probe-check",
                                        "--ffmpeg", FFMPEG, "--ffprobe", FFPROBE])
            self.assertEqual(rc, 1, log.getvalue())
            self.assertIn("05DC-06A3", log.getvalue())
            with redirect_stdout(log):
                rc = D.main(vids + ["-o", out, "--dec", DEC, "--corners", corners, "--no-probe-check",
                                    "--expect-crc", "%08X" % zlib.crc32(rom),
                                    "--ffmpeg", FFMPEG, "--ffprobe", FFPROBE])
            self.assertEqual(rc, 0, log.getvalue()[-2000:])
            self.assertEqual(read(out), rom)
            print(log.getvalue().splitlines()[-12:][0])
        finally:
            shutil.rmtree(d, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
