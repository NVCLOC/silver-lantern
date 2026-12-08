"""Q8 Develop Lab regression check: the exact ENGINE.BIN under qemu-arm with a scripted user.

payload/q7/test_develop.c job L drives the module's own command entry (Quick Control Dial
CW, SET, MENU), emulates SetYUVPaletteToDisplayDevice (the live palette is what the module
last programmed) and the playback selection (--photo DDD-FFFF), and dumps each preview:
pv_*.ppm (the unquantised 288x170 render) and disp_*.ppm (the 576x170 panel through the
programmed palette). Each scenario runs on a fresh temporary card made of COPIES of genuine
EOS 30D CR2s (never the originals, never in Git):

  L1 playback RAW+JPEG pair, all 14 stocks, SET on PORTRA: status DONE; 14 distinct previews;
     the DCIM copy is IMG_nnnn.JPG with nnnn the highest free number below the source; it is
     byte-identical to the A:/SL JPEG; the folder's highest number (Canon's next capture is
     above it) is unchanged; every pre-existing file is byte-identical; Canon's palette is
     restored; preview and final JPEG agree (A1) in colour and tone.
  L2 JPEG-only playback photo -> NO RAW, nothing written, palette never touched.
  L3 playback photo not on the card / folder missing -> PHOTO NOT ON CARD, nothing written.
  L4 no playback selection -> the newest CR2; MENU exits: CANCEL, nothing written, palette restored.
  L5 DCF collisions: IMG_8675.JPG and XYZW8674.TXT exist -> export takes 8673, others untouched.
  L6 card full during the DCIM copy -> DCIM COPY FAILED, no partial DCIM file, A:/SL JPEG kept.
  L7 cancel (half-shutter) during the copy -> CANCEL, no partial DCIM file, A:/SL JPEG kept.
  L8 session lost during the copy -> LOST with zero card calls after the loss (a partial DCIM
     file may remain by design: no card call is safe once the session is gone).
  L9 no free DCF number below the folder's highest -> NO FREE DCF NUMBER, nothing in DCIM.
  L10 the same number in two folders (100CANON/IMG_8676, 101CANON/_MG_8676): playback 101-8676
     develops the 101 CR2 (scene check) and exports into 101CANON; 100CANON is untouched.
  L11 two CR2s share the number in one folder (IMG_8676.CR2 + _MG_8676.CR2): the DCF ID cannot
     tell them apart -> DUPLICATE CR2 NUMBER (0x112), nothing written, palette untouched.
  E1 Exif APP1 right after SOI in the A:/SL JPEG and its DCIM copy: Orientation equals the CR2's
     IFD0 0x0112 (--cr2-portrait gives a rotated frame), Make/Model, ExifVersion, sRGB, size;
     the layout Canon's own JPEGs use: SOF0 4:2:2 (Y 0x21, Cb/Cr 0x11) and no JFIF APP0.
  D1 DEVELOP LATEST also copies its JPEG into DCIM (IMG_8675.JPG below IMG_8676.CR2, the folder's
     highest IMG_8680 unchanged), byte-identical to A:/SL, Exif-first 4:2:2.
  D2 DEVELOP LATEST with no free number (IMG_0001/0002) -> NO FREE DCF NUMBER, A:/SL JPEG kept.
  D3 DEVELOP LATEST, card full in the copy -> DCIM COPY FAILED, no partial file, A:/SL kept.
  A1 agreement: preview vs final JPEG (box-downscaled to 288x170) for several stocks on two
     scenes. Tone is gated tightly: mean L* and the L* p10/p50/p90 within 1.5 / 3.0. Colour is
     gated on 8x-blurred CIEDE2000 (36x21, the scale the preview is for) and the chroma
     ratio; the per-pixel dE00 is reported. The full develop clamps each pixel after the
     30D matrix (R row has a -1.0 G term) so sensor noise in dark scenes lifts its chroma;
     the preview averages before the matrix. Hence the colour bound, not a tone bound, is
     looser (RISK_REGISTER R-88). The dithered panel (4x4-averaged) is gated likewise.
Negative controls (each must FAIL the named check): Q8_MUTANT=IGNORE_STOCK (dial never
reaches the renderer -> L1 distinct previews), ABOVE_MAX (export above the folder's highest
-> L1 next-number check), NO_RESTORE (palette left programmed -> L1/L4 palette restore),
TAKE_FIRST (duplicate number takes the first CR2 -> L11), ORIENT1 (Orientation forced to 1 ->
E1, needs --cr2-portrait), FULL_LAB (Auto develops the Lab at full size -> L1
export size), NO_LATEST_EXPORT (DEVELOP LATEST skips the copy -> D1), 420 (the
develop encodes 4:2:0 -> E1 SOF0).

Timings are qemu-arm wall clock on the host. --ratio R also prints camera estimates
(R = physical Q7c develop time / qemu develop time of the same CR2; see VERIFICATION.md).

Usage (WSL): python3 tools/q8_lab_check.py --cr2 A.CR2 --cr2b B.CR2 [--cr2-portrait P.CR2]
             [--out DIR] [--ratio 34] [--build DIR] [--no-controls]
"""
import argparse
import hashlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
from q8_color_check import de2000, to_lab  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
STOCKS = ["STD", "PORTRA", "EKTAR", "GOLD", "TRI-X", "VELVIA", "CINE800T", "PORT160",
          "PROVIA", "SUPERIA", "UMAX400", "HP5+", "DELTA32", "TMAX32"]
ST = {"DONE": 0, "CANCEL": 0x107, "LOST": 0x108, "NORAW": 0x10D, "PHOTO": 0x10E,
      "DCF": 0x110, "EXPORT": 0x111, "AMBIG": 0x112, "DISPLAY": 0x113}
TOL = {"pv_dl": 1.5, "pv_lp": 3.0, "pv_de_blur": 7.0, "pv_chroma": (0.75, 1.35), "disp_de": 7.5}


def build(out, mutant=None):
    env = dict(os.environ, OUT=str(out))
    env.pop("Q8_MUTANT", None)
    if mutant:
        env["Q8_MUTANT"] = mutant
    subprocess.run(["bash", "payload/q7/build.sh"], cwd=ROOT, env=env, check=True,
                   stdout=subprocess.DEVNULL)
    subprocess.run(["arm-linux-gnueabi-gcc", "-Wall", "-Wextra", "-Werror", "-march=armv5te", "-marm",
                    "-O2", "-static", f"-I{out}", "-Ipayload/q7", "-Iruntime",
                    "payload/q7/test_develop.c", "payload/q7/module.c", "-o", str(out / "runner")],
                   cwd=ROOT, check=True)
    return out


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def make_card(root, files):
    """files: {name: bytes-or-Path} in DCIM/100CANON."""
    d = root / "DCIM/100CANON"
    d.mkdir(parents=True)
    (root / "SL").mkdir()
    for name, src in files.items():
        if isinstance(src, Path):
            shutil.copyfile(src, d / name)
        else:
            (d / name).write_bytes(src)
    return {name: sha(d / name) for name in files}


def run(b, card, script, opts="001200000", photo=None, extra=(), dump=None, jobs="L"):
    cmd = ["qemu-arm", "-cpu", "arm926", str(b / "runner"), str(b / "SL/ENGINE.BIN"), str(card), opts,
           "--ui", "--syms", str(b / "engine.syms"), "--jobs", jobs]
    if script is not None:
        cmd += ["--lab", script]
    if photo:
        cmd += ["--photo", photo]
    if dump:
        dump.mkdir(parents=True, exist_ok=True)
        cmd += ["--dump", str(dump)]
    cmd += list(extra)
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=1200)
    line = [ln for ln in r.stdout.splitlines() if ln.startswith("job=")]
    assert line, (r.returncode, r.stdout, r.stderr)
    kv = dict(tok.split("=", 1) for tok in line[-1].split() if "=" in tok)
    return {k: (int(v) if v.lstrip("-").isdigit() else v) for k, v in kv.items()}


def listing(card):
    d = card / "DCIM/100CANON"
    return {p.name: sha(p) for p in sorted(d.iterdir())}, {p.name: sha(p) for p in sorted((card / "SL").iterdir())}


def dcf_max(names):
    return max(int(n[4:8]) for n in names if len(n) == 12 and n[4:8].isdigit())


def ppm(path):
    return np.asarray(Image.open(path).convert("RGB"))


def down(img, size):
    return np.asarray(Image.fromarray(img).resize(size, Image.BOX))


def agree(pv, disp, final):
    """pv 288x170, disp 576x170, final full JPEG -> metrics."""
    f288 = down(final, (288, 170))
    lp, lf = to_lab(pv), to_lab(f288)
    de = float(de2000(lp, lf).mean())
    dl = float(lp[..., 0].mean() - lf[..., 0].mean())
    lpp = [float(abs(np.percentile(lp[..., 0], q) - np.percentile(lf[..., 0], q))) for q in (10, 50, 90)]
    de_blur = float(de2000(to_lab(down(pv, (36, 21))), to_lab(down(f288, (36, 21)))).mean())
    cp = float(np.hypot(lp[..., 1], lp[..., 2]).mean())
    cf = float(np.hypot(lf[..., 1], lf[..., 2]).mean())
    d72 = down(down(disp, (288, 170)), (72, 42))
    de_disp = float(de2000(to_lab(d72), to_lab(down(f288, (72, 42)))).mean())
    return {"de": de, "dl": dl, "dl_p10_p50_p90": lpp, "de_blur": de_blur, "chroma_pv": cp, "chroma_final": cf,
            "chroma_ratio": cp / cf if cf > 1 else 1.0, "de_display": de_disp}


class Checker:
    def __init__(self):
        self.fail, self.rows = [], []

    def __call__(self, name, ok, detail=""):
        self.rows.append((name, bool(ok), detail))
        print(f"  {'PASS' if ok else 'FAIL'} {name}: {detail}")
        if not ok:
            self.fail.append(name)


def l1(b, tmp, cr2a, chk, out=None, tag="L1"):
    card = tmp / f"{tag}_card"
    jpg = subprocess.check_output(["dcraw", "-e", "-c", str(cr2a)])
    before = make_card(card, {"IMG_8676.CR2": cr2a, "IMG_8676.JPG": jpg, "IMG_8680.JPG": jpg})
    dump = (out / tag) if out else tmp / f"{tag}_dump"
    r = run(b, card, "0123456789ABCD1S", photo="100-8676", dump=dump)
    dcim, sl = listing(card)
    new = sorted(set(dcim) - set(before))
    chk(f"{tag} status DONE", r["status"] == ST["DONE"] and r["phase"] == 4, f"status={r['status']:#x} phase={r['phase']}")
    chk(f"{tag} resolved playback 100-8676 (RAW+JPEG pair -> CR2)", r["dir"] == 100 and r["file"] == 8676 and r["latest"] == 0,
        f"{r['dir']}-{r['file']} latest={r['latest']}")
    pv = sorted(dump.glob("pv_*.ppm"))
    disp = sorted(dump.glob("disp_*.ppm"))
    shown = {p.name.split("_")[2][0] for p in pv}
    chk(f"{tag} 14 stocks previewed", len(shown) == 14, f"{len(shown)} stocks, {len(pv)} previews")
    hp = {p.name.split("_")[2]: sha(p) for p in pv}
    chk(f"{tag} 14 distinct previews", len(set(hp.values())) == 14, f"{len(set(hp.values()))} unique")
    chk(f"{tag} export is the highest free number below the source", new == ["IMG_8675.JPG"], str(new))
    sljpg = [n for n in sl if n.endswith(".JPG")]
    chk(f"{tag} DCIM copy == A:/SL JPEG", len(new) == 1 and len(sljpg) == 1 and dcim.get(new[0]) == sl[sljpg[0]],
        f"{new} vs {sljpg}")
    chk(f"{tag} folder highest number unchanged (Canon next capture)", dcf_max(dcim) == dcf_max(before),
        f"{dcf_max(before)} -> {dcf_max(dcim)}")
    chk(f"{tag} pre-existing files byte-identical", all(dcim.get(k) == v for k, v in before.items()), "")
    chk(f"{tag} Canon palette restored", r["palette_restored"] == 1 and r["palette_calls"] >= 15,
        f"calls={r['palette_calls']} restored={r['palette_restored']}")
    chk(f"{tag} zero open handles", r["open_fds"] == 0 and r["open_dirs"] == 0, "")
    final = np.asarray(Image.open(card / "SL" / sljpg[0]).convert("RGB")) if sljpg else None
    size = None if final is None else final.shape[1::-1]
    chk(f"{tag} Auto size develops the Lab at Fast 1752x1167", size == (1752, 1167), str(size))
    return r, dump, final


def cr2_orientation(path):
    """IFD0 Orientation (0x0112) of a little-endian CR2, read directly from the TIFF header."""
    d = Path(path).read_bytes()[:65536]
    assert d[:2] == b"II", path
    ifd = int.from_bytes(d[4:8], "little")
    for k in range(int.from_bytes(d[ifd:ifd + 2], "little")):
        e = ifd + 2 + 12 * k
        if int.from_bytes(d[e:e + 2], "little") == 0x0112:
            return int.from_bytes(d[e + 8:e + 10], "little")
    return 1


def median_l(img):
    return float(np.percentile(to_lab(down(img, (288, 192)))[..., 0], 50))


def l10(b, tmp, cr2a, cr2b, chk):
    """Same number in two folders: the playback folder decides; the other folder is untouched."""
    card = tmp / "L10"
    before = make_card(card, {"IMG_8676.CR2": cr2a})
    other = card / "DCIM/101CANON"
    other.mkdir()
    shutil.copyfile(cr2b, other / "_MG_8676.CR2")
    h_other = sha(other / "_MG_8676.CR2")
    r = run(b, card, "0S", photo="101-8676")
    dcim100, _ = listing(card)
    new101 = sorted(p.name for p in other.iterdir() if p.name != "_MG_8676.CR2")
    chk("L10 resolved 101-8676, not 100-8676", r["status"] == 0 and r["dir"] == 101 and r["file"] == 8676,
        f"status={r['status']:#x} {r['dir']}-{r['file']}")
    chk("L10 export in 101CANON only", new101 == ["_MG_8675.JPG"] or new101 == ["IMG_8675.JPG"], str(new101))
    chk("L10 100CANON and the 101 CR2 untouched", dcim100 == before and sha(other / "_MG_8676.CR2") == h_other, "")
    if new101:
        got = median_l(np.asarray(Image.open(other / new101[0]).convert("RGB")))
        want = {n: median_l(np.asarray(Image.open(io.BytesIO(
            subprocess.check_output(["dcraw", "-e", "-c", str(p)]))).convert("RGB"))) for n, p in (("a", cr2a), ("b", cr2b))}
        chk("L10 developed the 101 CR2 (scene check)", abs(got - want["b"]) < abs(got - want["a"]),
            f"L*50 {got:.1f} vs 101 {want['b']:.1f} / 100 {want['a']:.1f}")


def l11(b, tmp, cr2a, cr2b, chk, tag="L11"):
    """Two CR2s share the number in one folder (IMG_ + _MG_): ambiguous, refused, nothing written."""
    card = tmp / f"{tag}_card"
    before = make_card(card, {"IMG_8676.CR2": cr2a, "_MG_8676.CR2": cr2b})
    r = run(b, card, "0S", photo="100-8676")
    dcim, sl = listing(card)
    chk(f"{tag} duplicate CR2 number refused", r["status"] == ST["AMBIG"], f"{r['status']:#x}")
    chk(f"{tag} nothing written, palette untouched", dcim == before and not sl and r["palette_calls"] == 0, "")


def l12(b, tmp, cr2, chk, tag="L12"):
    """Unpainted preview (--block-paint): SET must be ignored, lab fails closed with Q8_E_DISPLAY,
    palette untouched, nothing written to SL/ or DCIM/."""
    card = tmp / f"{tag}_card"
    before = make_card(card, {"IMG_8676.CR2": cr2})
    r = run(b, card, "0S", photo="100-8676", extra=["--block-paint"])
    dcim, sl = listing(card)
    chk(f"{tag} unpainted preview refused with Q8_E_DISPLAY", r["status"] == ST["DISPLAY"], f"{r['status']:#x}")
    chk(f"{tag} SET blocked when unpainted (commit=0)", r.get("commit", -1) == 0, f"commit={r.get('commit')}")
    chk(f"{tag} nothing written, palette untouched", dcim == before and not sl and r["palette_calls"] == 0,
        f"sl={sorted(sl)} pal={r['palette_calls']}")


def l13(b, tmp, cr2a, cr2b, jpg, chk, tag="L13"):
    """Middle of 3 RAW+JPEG pairs + pre-existing 0-byte SL orphan: selects middle shot, previews
    STD/GOLD/SUPERIA + Glitch, skips 0-byte orphan to next slot, exports below source, preserves
    originals and orphan."""
    card = tmp / f"{tag}_card"
    before = make_card(card, {
        "_MG_2761.CR2": cr2a, "_MG_2761.JPG": jpg,
        "_MG_2762.CR2": cr2b, "_MG_2762.JPG": jpg,
        "_MG_2763.CR2": cr2a, "_MG_2763.JPG": jpg,
    })
    orphan = card / "SL/S2762_00.JPG"
    orphan.write_bytes(b"")
    dump = tmp / f"{tag}_dump"
    r = run(b, card, "039tS", photo="100-2762", dump=dump)
    dcim, sl = listing(card)
    new = sorted(set(dcim) - set(before))
    chk(f"{tag} middle-shot recovery status DONE", r["status"] == ST["DONE"] and r["phase"] == 4,
        f"status={r['status']:#x} phase={r['phase']}")
    chk(f"{tag} resolved middle shot 100-2762", r["dir"] == 100 and r["file"] == 2762 and r["latest"] == 0,
        f"{r['dir']}-{r['file']} latest={r['latest']}")
    chk(f"{tag} skipped 0-byte orphan to S2762_01.JPG",
        "S2762_00.JPG" in sl and orphan.stat().st_size == 0 and "S2762_01.JPG" in sl, str(sorted(sl)))
    chk(f"{tag} DCIM export IMG_2760.JPG (below 2762, skipping 2761)",
        new == ["IMG_2760.JPG"] and dcim.get("IMG_2760.JPG") == sl.get("S2762_01.JPG"), str(new))
    chk(f"{tag} all 6 originals byte-identical and max unchanged",
        all(dcim.get(k) == v for k, v in before.items()) and dcf_max(dcim) == 2763, "")
    pv = sorted(dump.glob("disp_*.ppm"))
    chk(f"{tag} STD/GOLD/SUPERIA/Glitch previews all distinct in painted framebuffer",
        len(pv) == 4 and len({sha(p) for p in pv}) == 4, f"{len(pv)} dumps")


def jpeg_layout(raw):
    """(markers up to SOS, SOF0 component sampling bytes) of a baseline JPEG."""
    marks, samp, i = [], None, 2
    while i + 4 <= len(raw) and raw[i] == 0xFF:
        m, n = raw[i + 1], raw[i + 2] << 8 | raw[i + 3]
        marks.append(m)
        if m == 0xC0:
            samp = [raw[i + 4 + 6 + 3 * k + 1] for k in range(raw[i + 9])]
        if m == 0xDA:
            break
        i += 2 + n
    return marks, samp


def d1(b, tmp, cr2, jpg, chk, tag="D1"):
    """DEVELOP LATEST also copies its JPEG into DCIM: below the source, byte-identical, 4:2:2."""
    card = tmp / f"{tag}_card"
    before = make_card(card, {"IMG_8676.CR2": cr2, "IMG_8680.JPG": jpg})
    r = run(b, card, None, jobs="D")
    dcim, sl = listing(card)
    new = sorted(set(dcim) - set(before))
    sljpg = sorted(n for n in sl if n.endswith(".JPG"))
    chk(f"{tag} DEVELOP LATEST status DONE", r["status"] == 0, f"{r['status']:#x}")
    chk(f"{tag} DEVELOP LATEST DCIM copy IMG_8675.JPG", new == ["IMG_8675.JPG"] and r.get("out_file") == 8675,
        f"{new} out_file={r.get('out_file')}")
    chk(f"{tag} DCIM copy byte-identical to A:/SL", len(sljpg) == 1 and new and dcim[new[0]] == sl[sljpg[0]],
        f"{sljpg}")
    chk(f"{tag} originals untouched, folder highest unchanged",
        all(dcim[k] == v for k, v in before.items()) and dcf_max(dcim) == 8680, "")
    if new:
        marks, samp = jpeg_layout((card / "DCIM/100CANON" / new[0]).read_bytes())
        chk(f"{tag} DCIM copy is Exif-first 4:2:2", marks[0] == 0xE1 and 0xE0 not in marks and samp == [0x21, 0x11, 0x11],
            f"{[hex(m) for m in marks[:3]]} {samp}")


def d2(b, tmp, cr2, chk):
    """DEVELOP LATEST failure paths: no free number (contiguous from 0001), card full."""
    card = tmp / "D2_card"
    before = make_card(card, {"IMG_0001.CR2": cr2, "IMG_0002.CR2": cr2})
    r = run(b, card, None, jobs="D")
    dcim, sl = listing(card)
    chk("D2 contiguous numbers -> NO FREE DCF NUMBER, DCIM unchanged", r["status"] == ST["DCF"] and dcim == before,
        f"{r['status']:#x}")
    chk("D2 A:/SL JPEG kept", any(n.endswith(".JPG") for n in sl), str(sorted(sl)))
    card = tmp / "D3_card"
    before = make_card(card, {"IMG_8676.CR2": cr2})
    r = run(b, card, None, jobs="D", extra=["--dcim-full"])
    dcim, sl = listing(card)
    chk("D3 card full in the copy -> DCIM COPY FAILED, no partial DCIM file",
        r["status"] == ST["EXPORT"] and dcim == before, f"{r['status']:#x}")
    chk("D3 A:/SL JPEG kept", any(n.endswith(".JPG") for n in sl), str(sorted(sl)))


def e1(b, tmp, cr2, chk, tag="E1"):
    """Exif APP1: Orientation equals the CR2's IFD0 value; Make/Model; the DCIM copy carries it."""
    want = cr2_orientation(cr2)
    num = int(cr2.stem[-4:])
    card = tmp / f"{tag}_card"
    make_card(card, {cr2.name: cr2})
    r = run(b, card, "0S", photo=f"100-{num:04d}")
    dcim, sl = listing(card)
    new = sorted(set(dcim) - {cr2.name})
    ok = r["status"] == 0 and len(new) == 1
    chk(f"{tag} develop + export", ok, f"status={r['status']:#x} {new}")
    if not ok:
        return
    for label, path in (("A:/SL", next(p for p in (card / "SL").iterdir() if p.suffix == ".JPG")),
                        ("DCIM", card / "DCIM/100CANON" / new[0])):
        raw = path.read_bytes()
        im = Image.open(path)
        ex = im.getexif()
        chk(f"{tag} {label} Exif APP1 directly after SOI", raw[2:4] == b"\xff\xe1" and raw[6:12] == b"Exif\0\0", "")
        chk(f"{tag} {label} Orientation == CR2 IFD0 ({want})", ex.get(0x0112) == want, f"{ex.get(0x0112)}")
        chk(f"{tag} {label} Make/Model", ex.get(0x010F) == "Canon" and ex.get(0x0110) == "Canon EOS 30D",
            f"{ex.get(0x010F)!r} {ex.get(0x0110)!r}")
        sub = ex.get_ifd(0x8769)
        chk(f"{tag} {label} Exif IFD (version, sRGB, size)",
            sub.get(0x9000) == b"0221" and sub.get(0xA001) == 1 and (sub.get(0xA002), sub.get(0xA003)) == im.size,
            f"{sub.get(0x9000)!r} cs={sub.get(0xA001)} {sub.get(0xA002)}x{sub.get(0xA003)} vs {im.size}")
        marks, samp = jpeg_layout(raw)
        chk(f"{tag} {label} SOF0 4:2:2 like Canon (Y 0x21, Cb/Cr 0x11)", samp == [0x21, 0x11, 0x11], f"{samp}")
        chk(f"{tag} {label} no JFIF APP0 (DCF Exif-only)", 0xE0 not in marks, f"{[hex(m) for m in marks]}")
        im.load()
        chk(f"{tag} {label} decodes fully (Auto: Fast)", im.size == (1752, 1167), f"{im.size}")
    return want


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cr2", type=Path, required=True)
    ap.add_argument("--cr2b", type=Path, required=True)
    ap.add_argument("--cr2-portrait", type=Path,
                    help="a portrait EOS 30D CR2 (IFD0 Orientation 6 or 8) for E1 and the ORIENT1 control")
    ap.add_argument("--build", type=Path, help="reuse this build dir (default: build fresh)")
    ap.add_argument("--out", type=Path)
    ap.add_argument("--ratio", type=float, default=0.0)
    ap.add_argument("--no-controls", action="store_true")
    a = ap.parse_args()
    src_hash = {p: sha(p) for p in (a.cr2, a.cr2b)}
    chk, report = Checker(), {}
    with tempfile.TemporaryDirectory(prefix="sl-q8-lab-") as t:
        tmp = Path(t)
        b = a.build or build(tmp / "build")
        report["engine_sha256"] = sha(b / "SL/ENGINE.BIN")
        jpg = subprocess.check_output(["dcraw", "-e", "-c", str(a.cr2)])
        print("== L1 playback pair, 14 stocks, commit PORTRA")
        r1, dump1, final1 = l1(b, tmp, a.cr2, chk, a.out)
        report["timing_qemu_ms"] = {"first": r1["lab_first_ms"], "switch_avg": r1["lab_switch_avg_ms"],
                                    "switch_max": r1["lab_switch_max_ms"], "module_first": r1["mod_first"],
                                    "module_switch": r1["mod_switch"]}

        print("== L2 JPEG-only photo")
        card = tmp / "L2"
        before = make_card(card, {"IMG_8676.CR2": a.cr2, "IMG_8680.JPG": jpg})
        r = run(b, card, "0S", photo="100-8680")
        dcim, sl = listing(card)
        chk("L2 NO RAW", r["status"] == ST["NORAW"], f"{r['status']:#x}")
        chk("L2 nothing written, palette untouched", dcim == before and not sl and r["palette_calls"] == 0, "")

        print("== L3 photo not on card / folder missing")
        for photo, label in (("100-9000", "file"), ("105-0001", "folder")):
            card = tmp / f"L3{label}"
            before = make_card(card, {"IMG_8676.CR2": a.cr2})
            r = run(b, card, "0S", photo=photo)
            dcim, sl = listing(card)
            chk(f"L3 {label} missing -> PHOTO NOT ON CARD", r["status"] == ST["PHOTO"] and dcim == before and not sl,
                f"{r['status']:#x}")

        print("== L4 newest CR2, MENU exit")
        card = tmp / "L4"
        before = make_card(card, {"_MG_2758.CR2": a.cr2b, "IMG_8676.CR2": a.cr2})
        r = run(b, card, "05M")
        dcim, sl = listing(card)
        chk("L4 newest CR2 chosen", r["latest"] == 1 and r["file"] == 8676, f"file={r['file']} latest={r['latest']}")
        chk("L4 MENU -> CANCEL, nothing written", r["status"] == ST["CANCEL"] and dcim == before and not sl,
            f"{r['status']:#x}")
        chk("L4 Canon palette restored", r["palette_restored"] == 1 and r["palette_calls"] >= 2, "")

        print("== L5 DCF collisions")
        card = tmp / "L5"
        before = make_card(card, {"IMG_8676.CR2": a.cr2, "IMG_8675.JPG": jpg, "XYZW8674.TXT": b"x"})
        r = run(b, card, "1S", photo="100-8676")
        dcim, sl = listing(card)
        new = sorted(set(dcim) - set(before))
        chk("L5 export skips every used number", r["status"] == 0 and new == ["IMG_8673.JPG"], str(new))
        chk("L5 colliding files untouched", all(dcim[k] == v for k, v in before.items()), "")

        for tag, extra, want, partial_ok in (("L6 card full", ["--dcim-full"], "EXPORT", False),
                                             ("L7 cancel in copy", ["--export-cancel", "20"], "CANCEL", False),
                                             ("L8 lost in copy", ["--export-lost", "20"], "LOST", True)):
            print(f"== {tag}")
            card = tmp / tag.split()[0]
            before = make_card(card, {"IMG_8676.CR2": a.cr2})
            r = run(b, card, "1S", photo="100-8676", extra=extra)
            dcim, sl = listing(card)
            new = sorted(set(dcim) - set(before))
            chk(f"{tag.split()[0]} status {want}", r["status"] == ST[want], f"{r['status']:#x}")
            chk(f"{tag.split()[0]} originals byte-identical", all(dcim[k] == v for k, v in before.items()), "")
            chk(f"{tag.split()[0]} A:/SL JPEG kept", any(n.endswith(".JPG") for n in sl), str(sorted(sl)))
            if partial_ok:
                chk(f"{tag.split()[0]} zero card calls after loss", r["after_loss"] == 0, f"{r['after_loss']}")
                report["L8_partial_dcim"] = new
            else:
                chk(f"{tag.split()[0]} no partial DCIM file", not new, str(new))

        print("== L9 no free DCF number")
        card = tmp / "L9"
        before = make_card(card, {"IMG_0001.JPG": jpg, "IMG_0002.CR2": a.cr2, "IMG_0003.JPG": jpg})
        r = run(b, card, "0S", photo="100-0002")
        dcim, sl = listing(card)
        chk("L9 NO FREE DCF NUMBER, DCIM unchanged", r["status"] == ST["DCF"] and dcim == before, f"{r['status']:#x}")

        print("== L10 same number in two folders")
        l10(b, tmp, a.cr2, a.cr2b, chk)
        print("== L11 two CR2s share the number in one folder")
        l11(b, tmp, a.cr2, a.cr2b, chk)
        print("== L12 unpainted preview refuses SET and fails closed (Q8_E_DISPLAY)")
        l12(b, tmp, a.cr2, chk)
        print("== L13 middle of 3 RAW+JPEG pairs + 0-byte SL orphan recovery")
        l13(b, tmp, a.cr2, a.cr2b, jpg, chk)
        print("== E1 Exif orientation")
        portrait = a.cr2_portrait or a.cr2
        o = e1(b, tmp, portrait, chk)
        if a.cr2_portrait:
            chk("E1 portrait source is rotated (6 or 8)", o in (6, 8), f"{o}")
        print("== D1 DEVELOP LATEST copies into DCIM")
        d1(b, tmp, a.cr2, jpg, chk)
        print("== D2/D3 DEVELOP LATEST: no free number, card full")
        d2(b, tmp, a.cr2, chk)

        print("== A1 preview vs final agreement")
        agreement = {}
        cases = [(a.cr2, "IMG_8676.CR2", "100-8676", 1, (dump1, final1))]
        for cr2, name, photo, stock in ((a.cr2, "IMG_8676.CR2", "100-8676", 5), (a.cr2, "IMG_8676.CR2", "100-8676", 4),
                                        (a.cr2b, "_MG_2758.CR2", "100-2758", 0), (a.cr2b, "_MG_2758.CR2", "100-2758", 6)):
            card = tmp / f"A1_{name}_{stock}"
            make_card(card, {name: cr2})
            dump = tmp / f"A1d_{name}_{stock}"
            script = "0S" if stock == 0 else f"0{stock:X}S"
            r = run(b, card, script, photo=photo, dump=dump)
            assert r["status"] == 0, r
            sljpg = [p for p in (card / "SL").iterdir() if p.suffix == ".JPG"][0]
            cases.append((cr2, name, photo, stock, (dump, np.asarray(Image.open(sljpg).convert("RGB")))))
        for cr2, name, photo, stock, (dump, final) in cases:
            pv = sorted(dump.glob(f"pv_*_{stock:X}.ppm"))[-1]
            disp = sorted(dump.glob(f"disp_*_{stock:X}.ppm"))[-1]
            m = agree(ppm(pv), ppm(disp), final)
            agreement[f"{name}:{STOCKS[stock]}"] = m
            key = f"A1 {name} {STOCKS[stock]}"
            chk(f"{key} tone: mean dL*", abs(m["dl"]) <= TOL["pv_dl"], f"{m['dl']:+.2f}")
            chk(f"{key} tone: dL* p10/p50/p90", max(m["dl_p10_p50_p90"]) <= TOL["pv_lp"],
                "/".join(f"{v:.1f}" for v in m["dl_p10_p50_p90"]))
            chk(f"{key} colour: blurred dE00", m["de_blur"] <= TOL["pv_de_blur"],
                f"{m['de_blur']:.2f} (per-pixel {m['de']:.2f})")
            if m["chroma_final"] > 4:
                lo, hi = TOL["pv_chroma"]
                chk(f"{key} chroma ratio", lo <= m["chroma_ratio"] <= hi, f"{m['chroma_ratio']:.2f}")
            chk(f"{key} panel (dithered, 4x4) dE00", m["de_display"] <= TOL["disp_de"], f"{m['de_display']:.2f}")
        report["agreement"] = agreement
        if a.out:
            for p in sorted(dump1.glob("disp_*.ppm")):
                Image.open(p).save(a.out / (p.stem + ".png"))

        controls = {}
        if not a.no_controls:
            for mutant, must in (("IGNORE_STOCK", "L1 14 distinct previews"),
                                 ("ABOVE_MAX", "L1 folder highest number unchanged (Canon next capture)"),
                                 ("NO_RESTORE", "L1 Canon palette restored"),
                                 ("FULL_LAB", "L1 Auto size develops the Lab at Fast 1752x1167")):
                print(f"== control {mutant} (must fail: {must})")
                mb = build(tmp / f"m_{mutant}", mutant)
                mc = Checker()
                l1(mb, tmp, a.cr2, mc, None, tag=f"C_{mutant}")
                rejected = any(f.startswith("C_" + mutant) and f.endswith(must[3:]) for f in mc.fail)
                controls[mutant] = {"failed": mc.fail, "rejected": rejected}
                chk(f"control {mutant} rejected", rejected, ", ".join(mc.fail) or "accepted (BAD)")
            extra_controls = [("TAKE_FIRST", "C_TAKE_FIRST duplicate CR2 number refused",
                               lambda mb, mc: l11(mb, tmp, a.cr2, a.cr2b, mc, tag="C_TAKE_FIRST")),
                              ("ALLOW_UNPAINTED_SET", "C_ALLOW_UNPAINTED_SET unpainted preview refused",
                               lambda mb, mc: l12(mb, tmp, a.cr2, mc, tag="C_ALLOW_UNPAINTED_SET")),
                              ("NO_LATEST_EXPORT", "C_NO_LATEST_EXPORT DEVELOP LATEST DCIM copy",
                               lambda mb, mc: d1(mb, tmp, a.cr2, jpg, mc, tag="C_NO_LATEST_EXPORT")),
                              ("420", "C_420 DCIM SOF0 4:2:2",
                               lambda mb, mc: e1(mb, tmp, a.cr2, mc, tag="C_420"))]
            if a.cr2_portrait:
                extra_controls.append(("ORIENT1", "C_ORIENT1 DCIM Orientation",
                                       lambda mb, mc: e1(mb, tmp, a.cr2_portrait, mc, tag="C_ORIENT1")))
            for mutant, must, scenario in extra_controls:
                print(f"== control {mutant} (must fail: {must})")
                mb = build(tmp / f"m_{mutant}", mutant)
                mc = Checker()
                scenario(mb, mc)
                rejected = any(f.startswith(must) for f in mc.fail)
                controls[mutant] = {"failed": mc.fail, "rejected": rejected}
                chk(f"control {mutant} rejected", rejected, ", ".join(mc.fail) or "accepted (BAD)")
        report["controls"] = controls

    for p, h in src_hash.items():
        chk(f"source {p.name} unchanged", sha(p) == h, "")
    tq = report["timing_qemu_ms"]
    print(f"timing (qemu-arm wall): first preview {tq['first']} ms, stock switch avg {tq['switch_avg']} "
          f"max {tq['switch_max']} ms")
    if a.ratio:
        est = {k: round(v * a.ratio / 1000.0, 2) for k, v in tq.items() if k in ("first", "switch_avg", "switch_max")}
        report["camera_estimate_s"] = est
        print(f"camera ESTIMATE (x{a.ratio}): first {est['first']} s, switch avg {est['switch_avg']} s, "
              f"max {est['switch_max']} s")
    report["checks"] = [{"name": n, "ok": ok, "detail": d} for n, ok, d in chk.rows]
    if a.out:
        a.out.mkdir(parents=True, exist_ok=True)
        (a.out / "q8_lab_report.json").write_text(json.dumps(report, indent=1, default=float))
    print("PASS" if not chk.fail else f"FAIL ({len(chk.fail)}): " + "; ".join(chk.fail))
    return 1 if chk.fail else 0


if __name__ == "__main__":
    sys.exit(main())
