#!/usr/bin/env python3
"""Compare C GUI PPM screenshots against Python GUI PNG references.

Host-only verification: pixel-exact parity where renderer logic matches.
"""
from __future__ import annotations
import sys
from pathlib import Path
try:
    from PIL import Image
except Exception as e:
    print(f"PIL not available: {e}")
    sys.exit(2)

ROOT = Path(__file__).resolve().parents[1]
ref_dir = ROOT / "docs" / "evidence" / "gui"
c_dir = ROOT / "docs" / "evidence" / "gui_c"
names = [
    "01_home","02_home_live_view_focused","03_live_view_unavailable","04_emulsion",
    "05_emulsion_film_grain_help","06_emulsion_halation_help","07_emulsion_highlight_bloom_help",
    "08_emulsion_push_pull_adjusted","09_fusion_gated","10_fusion_super_resolution_unavailable",
    "11_fusion_frame_alignment_unavailable","12_exposure","13_exposure_ev_comp_adjusted",
    "14_exposure_zebras_help","15_low_light","16_low_light_chroma_nr_help",
    "17_low_light_multi_frame_merge_help","18_develop","19_develop_tone_curve_help",
    "20_develop_white_balance_adjusted","21_system","22_system_host_only_help",
    "23_system_live_view_capability",
]

ok = 0
mismatch = 0
missing = 0
for name in names:
    ref = ref_dir / f"{name}.png"
    cpath = c_dir / f"{name}.ppm"
    if not ref.exists() or not cpath.exists():
        print(f"MISSING {name} ref={ref.exists()} c={cpath.exists()}")
        missing += 1
        continue
    a = Image.open(ref).convert("RGB")
    b = Image.open(cpath).convert("RGB")
    if a.size != b.size:
        print(f"SIZE {name} {a.size} != {b.size}")
        mismatch += 1
        continue
    da = list(a.get_flattened_data())
    db = list(b.get_flattened_data())
    if da == db:
        print(f"OK {name}")
        ok += 1
    else:
        diff = sum(1 for x,y in zip(da,db) if x!=y)
        print(f"DIFF {name} pixels={diff} of {len(da)}")
        mismatch += 1
print(f"\n== {ok} ok, {mismatch} diff, {missing} missing ==")
sys.exit(0 if mismatch == 0 and missing == 0 else 1)
