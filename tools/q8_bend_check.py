"""Check Glitch in the ARM Develop Lab with a genuine 30D CR2 and test-only mutants."""
import argparse
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

from q8_lab_check import build, de2000, make_card, ppm, run, sha, to_lab


def develop(bin_dir, cr2, dest, card):
    dest.mkdir(parents=True, exist_ok=True)
    name = "IMG_8676.CR2"
    prior = make_card(card, {name: cr2, "IMG_8674.JPG": b"existing"})
    dump = dest / "preview"
    result = run(bin_dir, card, "0bckntS", photo="100-8676", dump=dump)
    assert result["status"] == 0 and result["palette_restored"] == 1, result
    dcim = card / "DCIM/100CANON"
    sl_jpg = next((card / "SL").glob("*.JPG"))
    final = dcim / "IMG_8675.JPG"
    assert sha(final) == sha(sl_jpg), "DCIM copy differs"
    assert all(sha(dcim / name) == digest for name, digest in prior.items()), "source changed"
    with Image.open(final) as im:
        assert im.size == (3504, 2334)
        tiny = im.resize((288, 170), Image.Resampling.BOX)
        tiny.save(dest / "export.png")
    return result, tiny, dump


def exercise(bin_dir, cr2, dest):
    with tempfile.TemporaryDirectory(prefix="sl-q8-bend-card-") as card:
        result, tiny, dump = develop(bin_dir, cr2, dest, Path(card))
    raw_previews = sorted(dump.glob("pv_*.ppm"))
    assert len(raw_previews) == 6, raw_previews
    clean, bridge, cross, stuck, sync, both = [ppm(p) for p in raw_previews]
    for p in [*raw_previews, *sorted(dump.glob("disp_*.ppm"))]:
        # Overlay memory is 576x170. Its horizontal samples represent 288 LCD columns.
        with Image.open(p) as im:
            im.resize((288, 170), Image.Resampling.BOX).save(p.with_suffix(".png"))
    preview_deltas = [float(de2000(to_lab(clean), to_lab(p)).mean()) for p in (bridge, cross, stuck)]
    failures = []
    if min(preview_deltas) < 8 or len({p.tobytes() for p in (bridge, cross, stuck)}) != 3:
        failures.append("chroma preview")
    if not np.array_equal(sync[0], clean[0]) or not np.array_equal(sync[34], np.roll(clean[34], -13, axis=0)):
        failures.append("sync displacement")
    if not np.array_equal(both[0], cross[0]) or np.array_equal(both[34], cross[34]):
        failures.append("independent chroma and sync")

    def blurred_lab(data):
        return to_lab(np.asarray(Image.fromarray(data).resize((36, 21), Image.Resampling.BOX)))

    export_lab = blurred_lab(np.asarray(tiny))
    expected = float(de2000(export_lab, blurred_lab(both)).mean())
    original = float(de2000(export_lab, blurred_lab(clean)).mean())
    if expected >= 10 or expected + 4 >= original:
        failures.append("committed preview exported")
    print(f"{cr2.name}: color-only ΔE00 {[round(v, 2) for v in preview_deltas]}, "
          f"export vs bent {expected:.2f}, vs clean {original:.2f}, "
          f"first {result['lab_first_ms']} ms, switch mean {result['lab_switch_avg_ms']} ms, "
          f"max {result['lab_switch_max_ms']} ms", flush=True)
    return failures


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--build", type=Path, required=True, help="module and ARM test_develop runner")
    ap.add_argument("--cr2", type=Path, required=True)
    ap.add_argument("--second-scene", type=Path)
    ap.add_argument("--out", type=Path, required=True)
    a = ap.parse_args()
    result = exercise(a.build, a.cr2, a.out / "scene1")
    if a.second_scene:
        result += exercise(a.build, a.second_scene, a.out / "scene2")
    assert not result, result
    print("PASS Glitch controls, preview and committed JPEG")
    with tempfile.TemporaryDirectory(prefix="sl-q8-bend-") as work:
        tmp = Path(work)
        for mutant, gate in (("NO_CHROMA_BEND", "chroma preview"),
                             ("NO_SYNC_BEND", "sync displacement"),
                             ("NO_BEND_EXPORT", "committed preview exported")):
            bad = build(tmp / mutant, mutant)
            failures = exercise(bad, a.cr2, tmp / f"card-{mutant}")
            assert gate in failures, (mutant, failures)
            print(f"REJECTED {mutant}: {gate}")


if __name__ == "__main__":
    main()
