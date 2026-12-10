"""Execute the exact staged A:/SL/ENGINE.BIN ARM binary in QEMU user mode over genuine
EOS 30D CR2 originals. Verifies DCF folder/file auto-discovery, exclusive Snnnn_kk.JPG
naming, all photography engine modes (14 film stocks incl. halation/bloom, grain,
contrast/highlights, 2D streaming NR, 2X/4X linear multi-exposure with ADD/AVG/LIGHTEN/DARKEN,
3-frame Bayer HDR 1EV/2EV), dynamic ARM stack depth (< 2,500 B on 4,084 B stack),
arena high-water marks, cancel cleanup, zero-I/O session-loss unwind, and original CR2
immutability. Q7b: every developed JPEG gets an A:/SL/Snnnn_kk.THM luma preview that must
match a box-downscaled copy of that JPEG; the diagnostic record of a cancelled or lost job and
its A:/SL/Q7DIAGkk.TXT card log; and VIEW in-session, by directory scan, and its refusals.
Q8.2: every successful develop also leaves exactly one new DCIM JPEG, byte-identical to its
A:/SL output; failed jobs (except a lost session) leave DCIM unchanged.

Usage (WSL):
  python3 tools/q7_photo_check.py BUILD_DIRECTORY IMG_8676.CR2 IMG_9013.CR2
"""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

from PIL import Image, ImageChops, ImageStat

ROOT = Path(__file__).resolve().parents[1]
Q7_DONE = 0
Q7_E_INPUT = 0x105
Q7_E_NAME = 0x106
Q7_E_CANCEL = 0x107
Q7_E_LOST = 0x108
Q7_E_VIEW = 0x10C
THUMB_W, THUMB_H, THUMB_MAGIC = 288, 170, 0x31544C53
Q7D_LOST = 1 << 23
Q7D_WORDS = 14


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def altered_shutter(source, destination, divisor):
    """Independent fixture for bracket dispatch and frame-order controls. Preserves
    all RAW samples; these are not optically bracketed scene measurements."""
    buf = bytearray(source.read_bytes())

    def value(ifd, key, kind):
        n, = struct.unpack_from("<H", buf, ifd)
        for i in range(n):
            tag, fmt, count, v = struct.unpack_from("<HHII", buf, ifd + 2 + 12 * i)
            if tag == key and fmt == kind and count == 1:
                return v
        raise ValueError(f"missing Exif field {key:x}")

    exif = value(struct.unpack_from("<I", buf, 4)[0], 0x8769, 4)
    off = value(exif, 0x829A, 5)
    struct.pack_into("<II", buf, off, 1, divisor)
    destination.write_bytes(buf)


def parse_runner(stdout):
    m = re.search(
        r"status=(-?\d+) output=([0-9a-f]+) high_water=(\d+) stack_peak=(\d+) "
        r"after_loss=(\d+) open_fds=(\d+) open_dirs=(\d+)",
        stdout,
    )
    assert m, f"unexpected runner output: {stdout!r}"
    return {
        "status": int(m.group(1)),
        "output": m.group(2),
        "high_water": int(m.group(3)),
        "stack_peak": int(m.group(4)),
        "after_loss": int(m.group(5)),
        "open_fds": int(m.group(6)),
        "open_dirs": int(m.group(7)),
    }


def parse_jobs(stdout):
    """One dict per D/V job line of a --jobs run (Q7b)."""
    jobs = []
    for line in stdout.splitlines():
        if not line.startswith("job="):
            continue
        info = parse_runner(line)
        fields = dict(kv.split("=", 1) for kv in line.split())
        info["act"] = fields["act"]
        if "diag" in fields:
            info["flags"] = int(fields["flags"], 16)
            info["diag"] = [int(w, 16) for w in fields["diag"].split(",")]
            assert len(info["diag"]) == Q7D_WORDS, line
        if "thumb_fnv" in fields:
            info["thumb_out"] = fields["thumb_out"]
            info["viewing"] = int(fields["viewing"])
            info["thumb_fnv"] = int(fields["thumb_fnv"], 16)
        jobs.append(info)
    assert jobs, f"no job lines in {stdout!r}"
    return jobs


def fnv1a(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def thm_bytes(bcd, pixels, *, magic=THUMB_MAGIC, dims=THUMB_W | THUMB_H << 16):
    return struct.pack("<4I", magic, dims, bcd, 0) + pixels


def check_thm(jpg, thm, output):
    """The preview beside a JPEG: header, size, and luma equal to the JPEG box-downscaled.
    Returns (payload, mean abs difference, mean abs difference vs the flipped JPEG)."""
    raw = thm.read_bytes()
    ns = THUMB_W * THUMB_H
    magic, dims, bcd, extension = struct.unpack_from("<4I", raw)
    assert (magic, dims, bcd) == (THUMB_MAGIC, THUMB_W | THUMB_H << 16, int(output, 16))
    if extension == 0x31565559:
        assert len(raw) == 16 + ns * 2 + 64, (thm.name, len(raw))
        palette = raw[16 + ns:16 + ns + 64]
        assert palette[:8] == bytes((255, 0, 128, 128, 255, 255, 128, 128))
        assert len(set(raw[16 + ns + 64:])) > 2, "packed preview is empty"
    else:
        assert extension == 0 and len(raw) == 16 + ns, (thm.name, len(raw))
    luma = raw[16:16 + ns]
    thumb = Image.frombytes("L", (THUMB_W, THUMB_H), luma)
    with Image.open(jpg) as im:
        ref = im.convert("L").resize((THUMB_W, THUMB_H), Image.BOX)
    diff = ImageStat.Stat(ImageChops.difference(thumb, ref)).mean[0]
    flipped = ImageStat.Stat(ImageChops.difference(
        thumb, ref.transpose(Image.Transpose.FLIP_TOP_BOTTOM))).mean[0]
    assert diff <= 1.5, f"{thm.name}: preview differs from {jpg.name} by {diff:.2f}"
    return luma, diff, flipped


def make_card(root, files_by_folder):
    if root.exists():
        shutil.rmtree(root)
    (root / "SL").mkdir(parents=True)
    for folder, mapping in files_by_folder.items():
        d = root / "DCIM" / folder
        d.mkdir(parents=True)
        for name, src in mapping.items():
            if isinstance(src, bytes):
                (d / name).write_bytes(src)
            else:
                shutil.copyfile(src, d / name)


def main():
    if not __debug__:
        raise SystemExit("run without Python optimization so assertions are active")
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("build", type=Path)
    ap.add_argument("cr2", type=Path, nargs=2)
    args = ap.parse_args()
    module = args.build / "SL/ENGINE.BIN"
    originals = [digest(p) for p in args.cr2]
    for p in args.cr2:
        info = subprocess.check_output(["dcraw", "-i", "-v", str(p)], text=True)
        assert "Camera: Canon EOS 30D" in info, f"{p} is not a Canon EOS 30D CR2"

    with tempfile.TemporaryDirectory(prefix="sl-q7-photo-") as tmp:
        work = Path(tmp)
        runner = work / "runner"
        subprocess.run(
            [
                "arm-linux-gnueabi-gcc", "-Wall", "-Wextra", "-Werror",
                "-march=armv5te", "-marm", "-O2", "-static",
                "-I" + str(args.build), "-Ipayload/q7", "-Iruntime",
                "payload/q7/test_develop.c", "payload/q7/module.c", "-o", runner,
            ],
            cwd=ROOT,
            check=True,
        )

        max_stack = 0
        max_arena = 0
        thm_stats = []

        def run(name, card, opts, *, expect_rc=0, expect_status=0, extra=(), blob=module):
            nonlocal max_stack, max_arena
            before_sl = {p.name: digest(p) for p in (card / "SL").glob("*.JPG")}
            before_thm = {p.name: digest(p) for p in (card / "SL").glob("*.THM")}
            before_dcim = {str(p.relative_to(card)): digest(p) for p in card.glob("DCIM/*/*")}
            res = subprocess.run(
                ["qemu-arm", "-cpu", "arm926", runner, blob, card, opts, *extra],
                capture_output=True, text=True, timeout=300,
            )
            assert res.returncode == expect_rc, (name, res.returncode, res.stdout, res.stderr)
            if expect_rc == 2:
                print(f"REJECTED {name} (loader exit 2)", flush=True)
                return None, None
            info = parse_runner(res.stdout)
            assert info["status"] == expect_status, (name, info, expect_status)
            assert info["after_loss"] == 0, f"{name}: card call after session loss!"
            if expect_status != Q7_E_LOST:
                assert info["open_fds"] == 0 and info["open_dirs"] == 0, (name, info)
            max_stack = max(max_stack, info["stack_peak"])
            max_arena = max(max_arena, info["high_water"])
            assert info["stack_peak"] <= 2500, f"{name}: stack peak {info['stack_peak']} B too high"
            after_sl = {p.name: digest(p) for p in (card / "SL").glob("*.JPG")}
            # Existing outputs must never be modified or deleted.
            for fname, h in before_sl.items():
                assert after_sl.get(fname) == h, f"{name}: existing output {fname} mutated"
            new_files = sorted(set(after_sl) - set(before_sl))
            after_thm = {p.name: digest(p) for p in (card / "SL").glob("*.THM")}
            for fname, h in before_thm.items():
                assert after_thm.get(fname) == h, f"{name}: existing preview {fname} mutated"
            new_thm = sorted(set(after_thm) - set(before_thm))
            after_dcim = {str(p.relative_to(card)): digest(p) for p in card.glob("DCIM/*/*")}
            for fname, h in before_dcim.items():
                assert after_dcim.get(fname) == h, f"{name}: original {fname} changed"
            new_dcim = sorted(set(after_dcim) - set(before_dcim))
            if expect_status == Q7_DONE:
                # Q8.2: DEVELOP LATEST also copies its JPEG into DCIM for Canon playback.
                assert len(new_files) == 1, f"{name}: expected 1 new JPEG, got {new_files}"
                assert len(new_dcim) == 1 and new_dcim[0].endswith(".JPG"), f"{name}: DCIM copy {new_dcim}"
                assert after_dcim[new_dcim[0]] == after_sl[new_files[0]], f"{name}: DCIM copy differs"
            elif expect_status != Q7_E_LOST:
                assert not new_dcim, f"{name}: DCIM written by a failed job: {new_dcim}"
            if expect_status == Q7_DONE:
                out = card / "SL" / new_files[0]
                expected_name = f"S{info['output'][:4]}_{info['output'][4:]}.JPG"
                assert out.name == expected_name, (out.name, expected_name)
                with Image.open(out) as pic:
                    pic.load()
                    assert pic.format == "JPEG" and pic.size == (3504, 2334), (name, pic.format, pic.size)
                assert new_thm == [out.stem + ".THM"], f"{name}: preview {new_thm} for {out.name}"
                _, diff, flipped = check_thm(out, card / "SL" / new_thm[0], info["output"])
                assert flipped > diff + 1.0, f"{name}: preview check cannot tell a flipped image"
                thm_stats.append((diff, flipped))
                print(
                    f"PASS {name:18s} -> {out.name} {out.stat().st_size:7d} B "
                    f"arena={info['high_water']:6d} B stack={info['stack_peak']:4d} B",
                    flush=True,
                )
                return out, info
            if expect_status != Q7_E_LOST:
                assert not new_files, f"{name}: leaked partial output {new_files}"
            assert not new_thm, f"{name}: preview {new_thm} without a developed JPEG"
            print(f"REJECTED {name:18s} status={info['status']} stack={info['stack_peak']} B", flush=True)
            return None, info

        # 1. DCF newest folder (101CANON beats 100CANON even when 100CANON has IMG_9999.CR2)
        #    and exclusive slot auto-increment (S9013_00.JPG, S9013_01.JPG, ...).
        card = work / "card_main"
        make_card(card, {
            "100CANON": {"IMG_9999.CR2": args.cr2[0]},
            "101CANON": {"IMG_8676.CR2": args.cr2[0], "IMG_9013.CR2": args.cr2[1]},
        })
        plain, _ = run("std", card, "001200000")
        assert plain.name == "S9013_00.JPG"
        trix, _ = run("trix400", card, "401200000")
        assert trix.name == "S9013_01.JPG"
        hp5, _ = run("hp5plus", card, "B01200000")
        assert hp5.name == "S9013_02.JPG"
        for bw in (trix, hp5):
            with Image.open(bw) as im:
                r, g, b = im.split()
                assert ImageChops.difference(r, b).getextrema()[1] <= 2, f"{bw.name} not monochrome"
        with Image.open(plain) as im:
            r, g, b = im.split()
            assert ImageChops.difference(r, b).getextrema()[1] > 20, "STD lost color"

        cine, _ = run("cine800t+nr", card, "630400020")
        assert digest(cine) != digest(plain)
        denoised, _ = run("std+nr", card, "001200020")
        assert digest(denoised) != digest(plain)

        # 2. Double exposure + blend modes (ADD, AVG, LIGHTEN, DARKEN) + order invariance.
        two_add, _ = run("2x-add", card, "001200100")
        two_avg, _ = run("2x-avg", card, "001200101")
        two_light, _ = run("2x-lighten", card, "001200102")
        two_dark, _ = run("2x-darken", card, "001200103")
        with Image.open(two_add) as im_add, Image.open(two_avg) as im_avg, \
             Image.open(two_light) as im_hi, Image.open(two_dark) as im_lo:
            m_add = sum(ImageStat.Stat(im_add).mean)
            m_avg = sum(ImageStat.Stat(im_avg).mean)
            m_hi = sum(ImageStat.Stat(im_hi).mean)
            m_lo = sum(ImageStat.Stat(im_lo).mean)
            assert m_add > m_avg, (m_add, m_avg)
            assert m_hi >= m_avg >= m_lo, (m_hi, m_avg, m_lo)

        card_rev = work / "card_rev"
        make_card(card_rev, {
            "101CANON": {"IMG_8676.CR2": args.cr2[1], "IMG_9013.CR2": args.cr2[0]},
        })
        two_add_rev, _ = run("2x-add-reverse", card_rev, "001200100")
        assert digest(two_add) == digest(two_add_rev) != digest(plain)

        # 3. 4X Multi-exposure + CineStill 800T + HIGH NR (worst-case arena!).
        card4 = work / "card_4x"
        make_card(card4, {
            "101CANON": {
                "IMG_9010.CR2": args.cr2[0], "IMG_9011.CR2": args.cr2[1],
                "IMG_9012.CR2": args.cr2[0], "IMG_9013.CR2": args.cr2[1],
            }
        })
        four_add, _ = run("4x-add", card4, "001200300")
        with Image.open(two_add) as a, Image.open(four_add) as b:
            assert sum(ImageStat.Stat(b).mean) > sum(ImageStat.Stat(a).mean)
        run("4x-cine+nr-peak", card4, "621200321")

        # 4. 3-frame 12-bit Bayer HDR (1EV & 2EV) + order invariance + spacing controls.
        b1 = [work / f"b1_{i}.CR2" for i in range(3)]
        for dst, div in zip(b1, (1000, 500, 250)):
            altered_shutter(args.cr2[0], dst, div)
        card_hdr = work / "card_hdr"
        make_card(card_hdr, {"101CANON": {f"IMG_010{i+1}.CR2": b1[i] for i in range(3)}})
        hdr1, _ = run("hdr-1ev", card_hdr, "001201000")
        card_hdr_rev = work / "card_hdr_rev"
        make_card(card_hdr_rev, {"101CANON": {f"IMG_010{i+1}.CR2": b1[2 - i] for i in range(3)}})
        hdr1_rev, _ = run("hdr-1ev-reverse", card_hdr_rev, "001201000")
        assert digest(hdr1) == digest(hdr1_rev) != digest(plain)
        run("hdr-wrong-spacing", card_hdr, "001202000", expect_rc=1, expect_status=-1)

        b2 = [work / f"b2_{i}.CR2" for i in range(3)]
        for dst, div in zip(b2, (1600, 400, 100)):
            altered_shutter(args.cr2[0], dst, div)
        card_hdr2 = work / "card_hdr2"
        make_card(card_hdr2, {"101CANON": {f"IMG_010{i+1}.CR2": b2[i] for i in range(3)}})
        hdr2, _ = run("hdr-2ev", card_hdr2, "001202000")
        assert digest(hdr2) != digest(hdr1)

        card_same = work / "card_same"
        make_card(card_same, {"101CANON": {f"IMG_010{i+1}.CR2": args.cr2[0] for i in range(3)}})
        run("hdr-same-exp", card_same, "001201000", expect_rc=1, expect_status=-1)

        # 5. Negative controls: policy, arena, missing inputs, corrupt module, cancel, session loss, full slots.
        run("keep-cr2-unlocked", card, "001210000", expect_rc=1, expect_status=-1)
        run("hdr+multi-mutex", card, "001201100", expect_rc=1, expect_status=-1)
        run("low-arena", card, "001200000", expect_rc=1, expect_status=-5, extra=("--max-arena", "8192"))

        card_one = work / "card_one"
        make_card(card_one, {"101CANON": {"IMG_8676.CR2": args.cr2[0]}})
        run("fewer-inputs", card_one, "001200100", expect_rc=1, expect_status=Q7_E_INPUT)

        bad_mod = work / "bad_engine.bin"
        damaged = bytearray(module.read_bytes())
        damaged[56] ^= 1
        bad_mod.write_bytes(damaged)
        run("unpaired-module", card_one, "001200000", expect_rc=2, blob=bad_mod)

        card_trunc = work / "card_trunc"
        make_card(card_trunc, {"101CANON": {"IMG_8676.CR2": args.cr2[0].read_bytes()[:4096]}})
        run("short-original", card_trunc, "001200000", expect_rc=1, expect_status=-7)

        run("cancel-mid-row", card_one, "001200000", expect_rc=1, expect_status=Q7_E_CANCEL,
            extra=("--cancel-at", "40"))
        run("lost-mid-row", card_one, "001200000", expect_rc=1, expect_status=Q7_E_LOST,
            extra=("--lost-at", "40"))

        card_full = work / "card_full"
        make_card(card_full, {"101CANON": {"IMG_8676.CR2": args.cr2[0]}})
        for s in range(100):
            (card_full / "SL" / f"S8676_{s:02d}.JPG").write_bytes(b"existing")
        run("slots-full", card_full, "001200000", expect_rc=1, expect_status=Q7_E_NAME)
        assert not list((card / "SL").glob("Q7DIAG*")), "a job without ctx.ui wrote a card log"

        # 6. Q7b: diagnostic record + card log, preview exclusivity, and VIEW.
        syms = args.build / "engine.syms"

        def run_jobs(name, card, opts, jobs, expect, extra=()):
            nonlocal max_stack
            res = subprocess.run(
                ["qemu-arm", "-cpu", "arm926", runner, module, card, opts, "--ui", "--syms", syms,
                 "--jobs", jobs, *extra],
                capture_output=True, text=True, timeout=600,
            )
            out = parse_jobs(res.stdout)
            assert [j["status"] for j in out] == expect, (name, res.stdout, res.stderr)
            assert res.returncode == (0 if expect[-1] == Q7_DONE else 1), (name, res.returncode)
            for j in out:
                assert j["after_loss"] == 0, f"{name}: card call after session loss"
                assert j["stack_peak"] <= 2500, f"{name}: stack peak {j['stack_peak']} B"
                max_stack = max(max_stack, j["stack_peak"])
                if j["status"] != Q7_E_LOST:
                    assert j["open_fds"] == 0 and j["open_dirs"] == 0, (name, j)
            print(f"PASS {name:18s} jobs={jobs} status={[hex(j['status']) for j in out]}", flush=True)
            return out

        def log_line(record):
            return "Q7D1 " + " ".join(f"{w:08X}" for w in record) + "\r\n"

        # 6a. Resident MENU-type cancel (Q7_WHY_REQUEST) at row 40; the next job saves the record.
        card_d = work / "card_diag"
        make_card(card_d, {"101CANON": {"IMG_8676.CR2": args.cr2[0]}})
        j0, j1 = run_jobs("diag-menu-cancel", card_d, "001200000", "DD", [Q7_E_CANCEL, Q7_DONE],
                          ("--why", "10", "--cancel-at", "40"))
        d = j0["diag"]
        assert d[0] == 0x10000000 | Q7_E_CANCEL, f"HEAD {d[0]:#010x}"
        assert d[2] == 40 << 16 | 40, f"ROWS {d[2]:#x}"
        assert 0 < d[4] <= d[1] <= d[3], ("T_PREPASS <= T_EVENT <= T_TOTAL", d[1], d[3], d[4])
        assert d[5:9] == [2, 1, 0x80F, 1 << 16], ("REQUEST DEV_REQ LAST_CMD COUNTS", d[5:9])
        assert d[9:13] == [0, 0, 0, 0] and d[13] == 0x5A5A0000, d[9:]
        assert j0["flags"] == 1 and j1["flags"] == 1, "record not marked unsaved"
        logs = sorted((card_d / "SL").glob("Q7DIAG*"))
        assert [p.name for p in logs] == ["Q7DIAG00.TXT"], logs
        assert logs[0].read_bytes().decode("ascii") == log_line(d), "card log != record"
        assert j1["diag"][0] == Q7_DONE and j1["diag"][1] == 0, "a clean job recorded an event"
        assert sorted(p.name for p in (card_d / "SL").iterdir()) == \
            ["Q7DIAG00.TXT", "S8676_00.JPG", "S8676_00.THM"]

        # 6b. Control: a stock-state cancel carries its own condition bit and leaves REQUEST alone.
        (j0,) = run_jobs("diag-stock-cancel", card_d, "001200000", "D", [Q7_E_CANCEL],
                         ("--why", "40", "--cancel-at", "40"))
        assert j0["diag"][0] == 0x40000000 | Q7_E_CANCEL and j0["diag"][5:9] == [1, 1, 0, 0], j0["diag"]

        # 6c. Session lost at row 40: LOST flag, no card call after loss; the next job saves it.
        card_l = work / "card_lost"
        make_card(card_l, {"101CANON": {"IMG_8676.CR2": args.cr2[0]}})
        j0, j1 = run_jobs("diag-lost", card_l, "001200000", "DD", [Q7_E_LOST, Q7_DONE],
                          ("--lost-at", "40"))
        assert j0["diag"][0] == Q7D_LOST | Q7_E_LOST and j0["diag"][2] >> 16 == 40, j0["diag"]
        assert (card_l / "SL/Q7DIAG00.TXT").read_bytes().decode("ascii") == log_line(j0["diag"])
        assert j1["output"] == "867601", "the lost job's orphan did not keep its slot"

        # 6d. VIEW in the same menu session: the developed preview, no load needed.
        card_v = work / "card_view"
        make_card(card_v, {"101CANON": {"IMG_9013.CR2": args.cr2[1]}})
        j0, j1 = run_jobs("view-in-session", card_v, "001200000", "DV", [Q7_DONE, Q7_DONE])
        payload, diff, _ = check_thm(card_v / "SL/S9013_00.JPG", card_v / "SL/S9013_00.THM", j0["output"])
        assert j0["thumb_fnv"] == j1["thumb_fnv"] == fnv1a(payload), "BSS preview != THM payload"
        assert (j0["viewing"], j1["viewing"], j1["output"], j1["thumb_out"]) == (0, 1, "901300", "901300")
        # 6e. A new menu session (fresh module BSS) finds the newest preview on the card.
        (j0,) = run_jobs("view-by-scan", card_v, "001200000", "V", [Q7_DONE])
        assert j0["viewing"] == 1 and j0["output"] == "901300" and j0["thumb_fnv"] == fnv1a(payload)
        # 6f. In-session VIEW does not need the card copy; a new session without one refuses.
        j0, j1 = run_jobs("view-no-card-copy", card_v, "001200000", "DXV", [Q7_DONE, Q7_DONE])
        assert j1["viewing"] == 1 and j1["output"] == j0["output"] == "901301"
        (j0,) = run_jobs("view-none-control", card_v, "001200000", "XV", [Q7_E_VIEW])
        assert j0["viewing"] == 0 and j0["output"] == "000000"

        # 6g. Newest by (number, slot); corrupt newest previews are refused, never written.
        card_p = work / "card_planted"
        make_card(card_p, {"101CANON": {"IMG_8676.CR2": args.cr2[0]}})
        ramp = bytes((x + y) & 0xFF for y in range(THUMB_H) for x in range(THUMB_W))
        flat = bytes([0x40]) * (THUMB_W * THUMB_H)
        (card_p / "SL/S0001_00.THM").write_bytes(thm_bytes(0x000100, flat))
        (card_p / "SL/S0002_03.THM").write_bytes(thm_bytes(0x000203, ramp))
        (j0,) = run_jobs("view-newest", card_p, "001200000", "V", [Q7_DONE])
        assert j0["output"] == "000203" and j0["thumb_fnv"] == fnv1a(ramp), j0
        planted = {p.name: digest(p) for p in (card_p / "SL").iterdir()}
        bad = {
            "magic": thm_bytes(0x000204, ramp, magic=0x32544C53),
            "dims": thm_bytes(0x000204, ramp, dims=THUMB_W | (THUMB_H - 1) << 16),
            "name": thm_bytes(0x000205, ramp),
            "short": thm_bytes(0x000204, ramp[:100]),
        }
        for what, blob in bad.items():
            (card_p / "SL/S0002_04.THM").write_bytes(blob)
            (j0,) = run_jobs(f"view-bad-{what}", card_p, "001200000", "V", [Q7_E_VIEW])
            assert j0["viewing"] == 0
            (card_p / "SL/S0002_04.THM").unlink()
        assert {p.name: digest(p) for p in (card_p / "SL").iterdir()} == planted, "VIEW wrote the card"

        # 6h. A stale preview without its JPEG keeps its name: the develop takes the next slot.
        stale = thm_bytes(0x867600, flat)
        (card_p / "SL/S8676_00.THM").write_bytes(stale)
        out, _ = run("stale-preview", card_p, "001200000")
        assert out.name == "S8676_01.JPG" and (card_p / "SL/S8676_00.THM").read_bytes() == stale

    assert [digest(p) for p in args.cr2] == originals, "original CR2 digest changed!"
    print(
        f"PASS q7_photo_check: all modes + controls passed; "
        f"peak_arena={max_arena} B ({max_arena / 1024:.1f} KiB) "
        f"peak_arm_stack={max_stack} B / 4084 B; originals intact; "
        f"{len(thm_stats)} previews, worst luma diff {max(d for d, _ in thm_stats):.2f} "
        f"(flipped >= {min(f for _, f in thm_stats):.2f})",
        flush=True,
    )


if __name__ == "__main__":
    main()
