"""End-to-end CLI, metadata sidecar schema, visual deliverables, and Silver Lantern .film parser tests."""

from __future__ import annotations

import json
import shutil
import subprocess
import sys
from pathlib import Path
import numpy as np
import pytest
from PIL import Image

SKILL_ROOT = Path(__file__).resolve().parents[1]
CLI_SCRIPT = SKILL_ROOT / "scripts" / "film_lab_cli.py"


def _run_cli(*args: str) -> dict:
    proc = subprocess.run(
        [sys.executable, str(CLI_SCRIPT), *args],
        capture_output=True,
        text=True,
        timeout=90,
    )
    assert proc.returncode == 0, f"CLI failed ({args}):\nSTDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}"
    return json.loads(proc.stdout)


def test_cli_stock_refine_convert_inspect_and_apply_end_to_end(tmp_path: Path):
    # Create a real synthetic PNG test fixture for CLI photo proof & apply
    sys.path.insert(0, str(SKILL_ROOT / "scripts"))
    from film_lab.charts import generate_colorchecker_image

    chart_path = tmp_path / "fixture_chart.png"
    Image.fromarray(generate_colorchecker_image(patch_size=36, gutter=6)).save(chart_path)

    # 1. list-stocks
    stocks = _run_cli("list-stocks")
    assert any(s["slug"] == "portra-400" for s in stocks)

    # 2. stock generation (17/33/65 .cube + 17/33 .sl3d + .film + metadata + visuals)
    out_root = tmp_path / "lab_out"
    res = _run_cli("stock", "Portra 400", "-o", str(out_root), "--photo", str(chart_path), "--sizes", "17,33,65")
    v1_dir = Path(res["output_dir"])
    assert (v1_dir / "portra-400_17.cube").is_file()
    assert (v1_dir / "portra-400_33.cube").is_file()
    assert (v1_dir / "portra-400_65.cube").is_file()
    assert (v1_dir / "portra-400_17.sl3d").is_file()
    assert (v1_dir / "portra-400_33.sl3d").is_file()
    assert (v1_dir / "portra-400_spatial.film").is_file()
    assert (v1_dir / "portra-400_standalone.film").is_file()
    assert (v1_dir / "REPORT.md").is_file()

    # Check visual deliverables
    vis = res["visuals"]
    for key in ("contact_sheet", "color_chart", "tone_response", "color_distribution", "report"):
        assert Path(vis[key]).is_file(), f"Missing visual deliverable: {key}"
    assert len(vis["comparisons"]) == 1 and Path(vis["comparisons"][0]).is_file()

    # Verify required metadata sidecar fields
    meta = json.loads((v1_dir / "metadata.json").read_text(encoding="utf-8"))
    required_keys = [
        "lut_name",
        "intended_film_stock_or_description",
        "input_color_space",
        "output_color_space",
        "lut_resolutions",
        "processing_assumptions",
        "research_sources",
        "approximation_confidence",
        "known_limitations",
        "recommended_exposure_and_wb",
        "recommended_spatial_film_effects",
        "silver_lantern_sl3d_reports",
    ]
    for rk in required_keys:
        assert rk in meta, f"Missing required metadata sidecar field: {rk}"
    assert meta["lut_resolutions"] == [17, 33, 65]
    assert meta["silver_lantern_sl3d_reports"]["sl3d_17"]["total_file_bytes"] == 14747
    assert meta["silver_lantern_sl3d_reports"]["sl3d_33"]["total_file_bytes"] == 107819

    # 3. inspect & convert & apply
    insp = _run_cli("inspect", str(v1_dir / "portra-400_33.cube"))
    assert insp["healthy"] is True and insp["size"] == 33

    conv_sl3d = tmp_path / "converted_17.sl3d"
    conv = _run_cli("convert", str(v1_dir / "portra-400_17.cube"), str(conv_sl3d))
    assert conv["quantization_report"]["total_file_bytes"] == 14747

    graded_out = tmp_path / "graded.png"
    _run_cli("apply", str(v1_dir / "portra-400_33.cube"), str(chart_path), "-o", str(graded_out))
    assert graded_out.is_file()

    # 4. refine v1 -> v2 preserving v1
    ref = _run_cli(
        "refine",
        str(out_root / "portra-400"),
        "a little warmer with more subdued greens",
        "--sizes",
        "17,33",
    )
    assert ref["version"] == 2
    assert (v1_dir / "portra-400_33.cube").is_file()
    assert (Path(ref["output_dir"]) / "portra-400_33.cube").is_file()

    # 5. refine from a flat folder holding only metadata.json: the export stays inside it
    flat = tmp_path / "flat"
    flat.mkdir()
    shutil.copy(v1_dir / "metadata.json", flat / "metadata.json")
    ref_flat = _run_cli("refine", str(flat), "a little cooler", "--sizes", "17")
    assert Path(ref_flat["output_dir"]).parent.parent == flat


def test_film_recipe_parses_with_actual_silver_lantern_profile_io_c(tmp_path: Path):
    """Cross-verify exported `.film` recipes directly against untouched `engine/src/profile_io.c`."""
    repo_root = Path(__file__).resolve().parents[4]
    prof_c = repo_root / "engine" / "src" / "profile_io.c"
    film_c = repo_root / "engine" / "src" / "film.c"
    grain_c = repo_root / "engine" / "src" / "grain.c"
    color_c = repo_root / "engine" / "src" / "color.c"
    if not prof_c.is_file():
        pytest.skip("Silver Lantern engine/src/profile_io.c not present.")
    wsl = shutil.which("wsl")
    if not wsl:
        pytest.skip("WSL not available.")

    sys.path.insert(0, str(SKILL_ROOT / "scripts"))
    from film_lab.stocks import get_stock_look
    from film_lab.recipe import write_film_recipe

    cs = get_stock_look("cinestill-800t")
    recipe_path = write_film_recipe(cs, tmp_path / "cinestill_spatial.film", spatial_only=True)

    harness = tmp_path / "verify_profile.c"
    harness.write_text(
        """
#include <stdio.h>
#include "profile_io.h"
int main(int argc, char **argv) {
    sl_profile_t p;
    if (sl_profile_load_file(&p, argv[1]) != 0) return 2;
    printf("%s %.3f %.3f %.3f %.3f\\n",
        p.name,
        p.contrast / 65536.0,
        p.grain_intensity / 65536.0,
        p.halation_intensity / 65536.0,
        p.halation_radius / 65536.0);
    return 0;
}
""",
        encoding="utf-8",
    )

    def to_wsl(p: Path) -> str:
        s = str(p.resolve()).replace("\\", "/")
        return f"/mnt/{s[0].lower()}{s[2:]}" if (len(s) >= 2 and s[1] == ":") else s

    exe = to_wsl(tmp_path / "verify_profile")
    src_dir = to_wsl(repo_root / "engine" / "src")
    cmd = (
        f"gcc -O2 -I'{src_dir}' '{to_wsl(harness)}' '{to_wsl(prof_c)}' "
        f"'{to_wsl(film_c)}' '{to_wsl(grain_c)}' '{to_wsl(color_c)}' -lm -o '{exe}' && "
        f"'{exe}' '{to_wsl(recipe_path)}'"
    )
    proc = subprocess.run([wsl, "bash", "-lc", cmd], capture_output=True, text=True, timeout=30)
    assert proc.returncode == 0, f"profile_io.c harness failed: {proc.stderr}"
    parts = proc.stdout.strip().split()
    assert parts[0] == "CineStill_800T"
    assert float(parts[1]) == pytest.approx(1.0, abs=0.01)      # spatial_only contrast == 1.0
    assert float(parts[2]) == pytest.approx(0.26, abs=0.01)     # grain_intensity
    assert float(parts[3]) == pytest.approx(0.45, abs=0.01)     # halation_intensity
    assert float(parts[4]) == pytest.approx(5.20, abs=0.02)     # halation_radius
