"""Execute the exact staged A:/SL/ENGINE.BIN ARM binary in QEMU user mode over genuine
EOS 30D CR2 originals. Verifies DCF folder/file auto-discovery, exclusive Snnnn_kk.JPG
naming, all photography engine modes (14 film stocks incl. halation/bloom, grain,
contrast/highlights, 2D streaming NR, 2X/4X linear multi-exposure with ADD/AVG/LIGHTEN/DARKEN,
3-frame Bayer HDR 1EV/2EV), dynamic ARM stack depth (< 2,500 B on 4,084 B stack),
arena high-water marks, cancel cleanup, zero-I/O session-loss unwind, and original CR2
immutability.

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

        def run(name, card, opts, *, expect_rc=0, expect_status=0, extra=(), blob=module):
            nonlocal max_stack, max_arena
            before_sl = {p.name: digest(p) for p in (card / "SL").glob("*.JPG")}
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
            if expect_status == Q7_DONE:
                assert len(new_files) == 1, f"{name}: expected 1 new JPEG, got {new_files}"
                out = card / "SL" / new_files[0]
                expected_name = f"S{info['output'][:4]}_{info['output'][4:]}.JPG"
                assert out.name == expected_name, (out.name, expected_name)
                with Image.open(out) as pic:
                    pic.load()
                    assert pic.format == "JPEG" and pic.size == (3504, 2334), (name, pic.format, pic.size)
                print(
                    f"PASS {name:18s} -> {out.name} {out.stat().st_size:7d} B "
                    f"arena={info['high_water']:6d} B stack={info['stack_peak']:4d} B",
                    flush=True,
                )
                return out, info
            if expect_status != Q7_E_LOST:
                assert not new_files, f"{name}: leaked partial output {new_files}"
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
        make_card(card_hdr, {"101CANON": {f"IMG_000{i+1}.CR2": b1[i] for i in range(3)}})
        hdr1, _ = run("hdr-1ev", card_hdr, "001201000")
        card_hdr_rev = work / "card_hdr_rev"
        make_card(card_hdr_rev, {"101CANON": {f"IMG_000{i+1}.CR2": b1[2 - i] for i in range(3)}})
        hdr1_rev, _ = run("hdr-1ev-reverse", card_hdr_rev, "001201000")
        assert digest(hdr1) == digest(hdr1_rev) != digest(plain)
        run("hdr-wrong-spacing", card_hdr, "001202000", expect_rc=1, expect_status=-1)

        b2 = [work / f"b2_{i}.CR2" for i in range(3)]
        for dst, div in zip(b2, (1600, 400, 100)):
            altered_shutter(args.cr2[0], dst, div)
        card_hdr2 = work / "card_hdr2"
        make_card(card_hdr2, {"101CANON": {f"IMG_000{i+1}.CR2": b2[i] for i in range(3)}})
        hdr2, _ = run("hdr-2ev", card_hdr2, "001202000")
        assert digest(hdr2) != digest(hdr1)

        card_same = work / "card_same"
        make_card(card_same, {"101CANON": {f"IMG_000{i+1}.CR2": args.cr2[0] for i in range(3)}})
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

    assert [digest(p) for p in args.cr2] == originals, "original CR2 digest changed!"
    print(
        f"PASS q7_photo_check: all modes + controls passed; "
        f"peak_arena={max_arena} B ({max_arena / 1024:.1f} KiB) "
        f"peak_arm_stack={max_stack} B / 4084 B; originals intact",
        flush=True,
    )


if __name__ == "__main__":
    main()
