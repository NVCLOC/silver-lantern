"""Tests for .cube I/O, tetrahedral interpolation, channel ordering, SL3D binary format, and C engine parity."""

from __future__ import annotations

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
import numpy as np
import pytest
from PIL import Image, ImageFilter

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))

from film_lab.lut_io import (
    CubeLUT,
    read_cube,
    write_cube,
    apply_lut_tetrahedral,
    apply_lut_trilinear,
    encode_sl3d,
    decode_sl3d,
    write_sl3d,
    read_sl3d,
    apply_sl3d_exact_c_behavior,
    inspect_lut,
)
from film_lab.pipeline import LookSpec, sample_lut3d


def test_cube_keywords_match_whole_and_sl3d_apply_validates(tmp_path):
    body = "LUT_3D_SIZE 2\n" + "\n".join("0 0 0" for _ in range(8)) + "\n"
    bad = tmp_path / "bad.cube"
    bad.write_text("LUT_3D_SIZEX 2\n" + body, encoding="utf-8")
    with pytest.raises(ValueError, match="expected 3 float values"):
        read_cube(bad)
    good, _ = encode_sl3d(CubeLUT.identity(2))
    img = np.zeros((1, 1, 3), dtype=np.uint8)
    for broken in (good[:-1], good[:4] + bytes([70, 0]) + good[6:]):
        with pytest.raises(ValueError):
            apply_sl3d_exact_c_behavior(img, broken)


def test_trilinear_has_the_tetrahedral_guards():
    log_lut = CubeLUT.identity(17)
    log_lut.input_space = "S-Log3 / S-Gamut3.Cine"
    for apply in (apply_lut_tetrahedral, apply_lut_trilinear):
        with pytest.raises(ValueError):
            apply(np.zeros((2, 3)), log_lut)          # log LUT on display sRGB
        apply(np.zeros((2, 3)), log_lut, allow_space_mismatch=True)
        with pytest.raises(ValueError, match="last dimension 3"):
            apply(np.zeros((2, 4)), CubeLUT.identity(17))
from film_lab.stocks import get_stock_look


def test_identity_lut_exact_across_resolutions():
    rng = np.random.default_rng(123)
    pts = rng.uniform(0.0, 1.0, size=(2000, 3))
    endpoints = np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 1], [1, 1, 1], [0.5, 0.5, 0.5]], dtype=np.float64)
    all_pts = np.vstack([pts, endpoints])

    for n in (17, 33, 65):
        lut = CubeLUT.identity(n)
        out_tet = apply_lut_tetrahedral(all_pts, lut)
        out_tri = apply_lut_trilinear(all_pts, lut)
        assert np.max(np.abs(out_tet - all_pts)) < 1e-12
        assert np.max(np.abs(out_tri - all_pts)) < 1e-12
        health = inspect_lut(lut)
        assert health["healthy"] is True
        assert health["identity_max_abs_diff"] < 1e-12


def test_known_affine_math_transform_exact_under_tetrahedral():
    """Tetrahedral interpolation is exact for any affine RGB transformation."""
    M = np.array([[0.70, 0.20, 0.05], [0.05, 0.80, 0.10], [0.10, 0.05, 0.75]], dtype=np.float64)
    bias = np.array([0.03, 0.02, 0.04], dtype=np.float64)

    n = 17
    axis = np.linspace(0.0, 1.0, n)
    bb, gg, rr = np.meshgrid(axis, axis, axis, indexing="ij")
    grid = np.stack([rr, gg, bb], axis=-1)
    table = np.einsum("...j,ij->...i", grid, M) + bias
    lut = CubeLUT(table=table, title="Affine Test")

    rng = np.random.default_rng(99)
    pts = rng.uniform(0.0, 1.0, size=(1000, 3))
    expected = np.einsum("...j,ij->...i", pts, M) + bias
    got = apply_lut_tetrahedral(pts, lut)
    assert np.max(np.abs(got - expected)) < 1e-12


def test_cube_roundtrip_preserves_high_precision_and_channel_order(tmp_path: Path):
    """Verify .cube round-trip preserves 6-decimal float precision (never silently 8-bit) and R-fastest order."""
    # Asymmetric channel permutation: (R, G, B) -> (0.9*G + 0.05, 0.8*B + 0.02, 0.7*R + 0.03)
    for n in (17, 33, 65):
        axis = np.linspace(0.0, 1.0, n)
        bb, gg, rr = np.meshgrid(axis, axis, axis, indexing="ij")
        table = np.stack([0.9 * gg + 0.05, 0.8 * bb + 0.02, 0.7 * rr + 0.03], axis=-1)
        lut = CubeLUT(table=table, title=f"Permute {n}")

        p = tmp_path / f"perm_{n}.cube"
        write_cube(lut, p, precision=6)
        loaded = read_cube(p)
        assert loaded.size == n
        # Precision must be ~1e-6 (much finer than 8-bit 1/255 = 3.9e-3)
        err = float(np.max(np.abs(loaded.table - table)))
        assert err < 1e-6

        # Test pure primary corners to verify R-fastest ordering unambiguously
        primaries = np.array([[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]])
        out = apply_lut_tetrahedral(primaries, loaded)
        expected = np.array([[0.05, 0.02, 0.73], [0.95, 0.02, 0.03], [0.05, 0.82, 0.03]])
        assert np.max(np.abs(out - expected)) < 1e-6


def test_independent_pillow_color3dlut_reader_compatibility(tmp_path: Path):
    """Independently verify our .cube file parses cleanly and matches Pillow's ImageFilter.Color3DLUT."""
    look = get_stock_look("portra-400")
    table = sample_lut3d(look, 17)
    cube_path = tmp_path / "portra_17.cube"
    write_cube(CubeLUT(table=table, title="Portra 400"), cube_path, precision=6)

    # Independent minimal .cube parser (completely separate from film_lab.lut_io.read_cube)
    rows = []
    lut_size = None
    for raw in cube_path.read_text(encoding="utf-8").splitlines():
        s = raw.strip()
        if not s or s.startswith("#") or s.startswith("TITLE") or s.startswith("DOMAIN_"):
            continue
        if s.startswith("LUT_3D_SIZE"):
            lut_size = int(s.split()[1])
            continue
        r, g, b = map(float, s.split())
        rows.append((r, g, b))
    assert lut_size == 17
    assert len(rows) == 17 ** 3

    # Pillow ImageFilter.Color3DLUT expects R-fastest flat table (same as Adobe .cube!)
    pil_lut = ImageFilter.Color3DLUT(17, rows)
    rng = np.random.default_rng(5)
    img_arr = rng.integers(0, 256, size=(64, 64, 3), dtype=np.uint8)
    pil_out = np.asarray(Image.fromarray(img_arr).filter(pil_lut), dtype=np.int16)

    # Compare against our trilinear interpolator (Pillow Color3DLUT uses trilinear)
    ours_tri = np.rint(apply_lut_trilinear(img_arr / 255.0, read_cube(cube_path)) * 255.0).astype(np.int16)
    assert int(np.max(np.abs(pil_out - ours_tri))) <= 1


def test_sl3d_channel_order_roundtrip_and_negative_control(tmp_path: Path):
    """Verify SL3D B-fastest transposition, footprint math, quantization report, and negative control."""
    # Asymmetric channel permutation to catch any R-vs-B order error immediately
    n = 17
    axis = np.linspace(0.0, 1.0, n)
    bb, gg, rr = np.meshgrid(axis, axis, axis, indexing="ij")
    table = np.stack([gg, bb, rr], axis=-1)  # (R,G,B) -> (G,B,R)
    lut = CubeLUT(table=table, title="Swap")

    raw, qrep = encode_sl3d(lut, quantization_mode="round")
    assert qrep.total_file_bytes == 8 + 17 * 17 * 17 * 3  # 14,747 bytes
    assert qrep.ram_table_bytes == 17 * 17 * 17 * 3       # 14,739 bytes
    assert "UNVERIFIED_ON_CAMERA" in qrep.camera_compatibility_status
    assert qrep.lattice_max_abs_error_srgb <= (0.5 / 255.0 + 1e-9)

    # Pure red (255, 0, 0) -> (0, 0, 255) under (G, B, R)
    # Pure green (0, 255, 0) -> (255, 0, 0)
    # Pure blue (0, 0, 255) -> (0, 255, 0)
    test_px = np.array([[[255, 0, 0], [0, 255, 0], [0, 0, 255]]], dtype=np.uint8)
    out = apply_sl3d_exact_c_behavior(test_px, raw)
    assert np.array_equal(out[0, 0], [0, 0, 255])
    assert np.array_equal(out[0, 1], [255, 0, 0])
    assert np.array_equal(out[0, 2], [0, 255, 0])

    # Negative control: if someone mistakenly wrote R-fastest into SL3D without transposing,
    # pure red (r=16,g=0,b=0) would read the wrong entry and FAIL!
    bad_payload = np.rint(table * 255.0).astype(np.uint8).tobytes(order="C")
    bad_raw = raw[:8] + bad_payload
    bad_out = apply_sl3d_exact_c_behavior(test_px, bad_raw)
    assert not np.array_equal(bad_out, out)

    # File roundtrip
    sl_p = tmp_path / "swap_17.sl3d"
    write_sl3d(lut, sl_p)
    decoded = read_sl3d(sl_p)
    assert float(np.max(np.abs(decoded.table - table))) <= (0.5 / 255.0 + 1e-9)


def test_malformed_cube_and_sl3d_inputs(tmp_path: Path):
    """Negative controls: malformed .cube and .sl3d files must fail cleanly with ValueError."""
    bad_no_size = tmp_path / "no_size.cube"
    bad_no_size.write_text("TITLE \"Broken\"\n0.0 0.0 0.0\n", encoding="utf-8")
    with pytest.raises(ValueError, match="missing LUT_3D_SIZE"):
        read_cube(bad_no_size)

    bad_trunc = tmp_path / "trunc.cube"
    bad_trunc.write_text("LUT_3D_SIZE 3\n0.0 0.0 0.0\n1.0 1.0 1.0\n", encoding="utf-8")
    with pytest.raises(ValueError, match="expected 27"):
        read_cube(bad_trunc)

    bad_nan = tmp_path / "nan.cube"
    bad_nan.write_text("LUT_3D_SIZE 2\n" + "0.0 0.0 0.0\n" * 7 + "nan 0.0 0.0\n", encoding="utf-8")
    with pytest.raises(ValueError, match="non-finite"):
        read_cube(bad_nan)

    bad_dom = tmp_path / "dom.cube"
    bad_dom.write_text("LUT_3D_SIZE 2\nDOMAIN_MIN 1 1 1\nDOMAIN_MAX 0 0 0\n" + "0 0 0\n" * 8, encoding="utf-8")
    with pytest.raises(ValueError, match="invalid domain"):
        read_cube(bad_dom)

    with pytest.raises(ValueError, match="Invalid SL3D magic"):
        decode_sl3d(b"NOPE\x11\x00\x00\x00" + b"\x00" * (17 ** 3 * 3))

    with pytest.raises(ValueError, match="payload length mismatch"):
        decode_sl3d(b"SL3D\x11\x00\x00\x00" + b"\x00" * 100)

    # N=66 exceeds engine/src/lut3d.c limit of 65
    with pytest.raises(ValueError, match="2 <= N <= 65"):
        encode_sl3d(CubeLUT.identity(66))


def test_cross_verify_against_actual_silver_lantern_c_engine(tmp_path: Path):
    """Compile and execute the untouched Silver Lantern `engine/src/lut3d.c` via WSL gcc
    to verify bit-for-bit parity of SL3D loading, B-fastest indexing, and tetrahedral interpolation.
    """
    repo_root = Path(__file__).resolve().parents[4]
    lut3d_c = repo_root / "engine" / "src" / "lut3d.c"
    if not lut3d_c.is_file():
        pytest.skip("Silver Lantern engine/src/lut3d.c not present alongside standalone skill install.")

    wsl = shutil.which("wsl")
    if not wsl:
        pytest.skip("WSL not available for C engine cross-verification.")

    # Generate Portra 400 17^3 SL3D + an asymmetric channel-swap 17^3 SL3D
    portra = CubeLUT(table=sample_lut3d(get_stock_look("portra-400"), 17), title="Portra 400")
    sl3d_path = tmp_path / "portra_17.sl3d"
    _, _ = write_sl3d(portra, sl3d_path)

    # Create deterministic 32x32 test image including all endpoints (0, 255) and random colors
    rng = np.random.default_rng(2026)
    img = rng.integers(0, 256, size=(32, 32, 3), dtype=np.uint8)
    img[0, 0] = [0, 0, 0]
    img[0, 1] = [255, 0, 0]
    img[0, 2] = [0, 255, 0]
    img[0, 3] = [0, 0, 255]
    img[0, 4] = [255, 255, 255]
    in_bin = tmp_path / "in.raw"
    out_bin = tmp_path / "out.raw"
    in_bin.write_bytes(img.tobytes())

    harness_c = tmp_path / "verify_lut3d.c"
    harness_c.write_text(
        """
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "lut3d.h"

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    sl_lut3d_t *lut = NULL;
    if (sl_lut3d_load_file(&lut, argv[1]) != 0 || !lut) return 3;
    sl_image img;
    img.w = 32; img.h = 32;
    img.data = (uint8_t *)malloc(32 * 32 * 3);
    FILE *fi = fopen(argv[2], "rb");
    if (!fi || fread(img.data, 1, 32*32*3, fi) != 32*32*3) return 4;
    fclose(fi);
    sl_lut3d_apply_image(lut, &img);
    FILE *fo = fopen(argv[3], "wb");
    if (!fo || fwrite(img.data, 1, 32*32*3, fo) != 32*32*3) return 5;
    fclose(fo);
    free(img.data);
    sl_lut3d_free(lut);
    return 0;
}
""",
        encoding="utf-8",
    )

    def to_wsl(p: Path) -> str:
        s = str(p.resolve()).replace("\\", "/")
        if len(s) >= 2 and s[1] == ":":
            return f"/mnt/{s[0].lower()}{s[2:]}"
        return s

    exe_wsl = to_wsl(tmp_path / "verify_lut3d")
    cmd = (
        f"gcc -O2 -I'{to_wsl(repo_root / 'engine' / 'src')}' "
        f"'{to_wsl(harness_c)}' '{to_wsl(lut3d_c)}' -o '{exe_wsl}' && "
        f"'{exe_wsl}' '{to_wsl(sl3d_path)}' '{to_wsl(in_bin)}' '{to_wsl(out_bin)}'"
    )
    proc = subprocess.run([wsl, "bash", "-lc", cmd], capture_output=True, text=True, timeout=30)
    assert proc.returncode == 0, f"C harness failed: {proc.stderr}"

    c_out = np.frombuffer(out_bin.read_bytes(), dtype=np.uint8).reshape((32, 32, 3))
    py_out = apply_sl3d_exact_c_behavior(img, sl3d_path.read_bytes())
    assert np.array_equal(c_out, py_out), f"Max diff vs C engine: {np.max(np.abs(c_out.astype(int) - py_out.astype(int)))}"
