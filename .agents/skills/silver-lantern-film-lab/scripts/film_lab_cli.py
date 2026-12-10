#!/usr/bin/env python3
"""Silver Lantern Film Lab CLI — darkroom LUT generation, evaluation, refinement, and export."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import List, Optional

# Allow running directly as `python scripts/film_lab_cli.py ...` without prior pip install
_THIS_DIR = Path(__file__).resolve().parent
if str(_THIS_DIR) not in sys.path:
    sys.path.insert(0, str(_THIS_DIR))

import numpy as np

from film_lab.pipeline import LookSpec
from film_lab.lut_io import (
    read_cube,
    write_cube,
    read_sl3d,
    write_sl3d,
    apply_lut_tetrahedral,
    inspect_lut,
)
from film_lab.stocks import (
    list_stocks,
    get_stock_look,
    look_from_description,
    refine_look_nl,
)
from film_lab.analyze import (
    load_image_rgb_float,
    load_image_rgb_uint8,
    save_image_rgb_uint8,
    analyze_image,
    aggregate_reference_analyses,
)
from film_lab.optimize import (
    fit_paired_look,
    fit_unpaired_reference_look,
    iterative_evaluate_and_refine,
)
from film_lab.versioning import (
    next_version_dir,
    load_latest_look,
    export_look_bundle,
)
from film_lab.visuals import generate_visual_deliverables


def _parse_resolutions(spec: str) -> tuple[int, ...]:
    vals = tuple(int(x.strip()) for x in spec.split(",") if x.strip())
    for v in vals:
        if v < 2 or v > 256:
            raise ValueError(f"Invalid LUT resolution: {v}")
    return vals


def _run_export_and_visuals(
    look: LookSpec,
    out_root: Path,
    *,
    photos: Optional[List[str]] = None,
    resolutions: tuple[int, ...] = (17, 33, 65),
    sl3d_sizes: tuple[int, ...] = (17, 33),
    validation_summary: Optional[dict] = None,
    optimization_summary: Optional[dict] = None,
    previous_look: Optional[LookSpec] = None,
) -> dict:
    vdir, ver = next_version_dir(out_root, look.slug)
    look.version = ver
    bundle = export_look_bundle(
        look,
        vdir,
        resolutions=resolutions,
        export_sl3d_sizes=sl3d_sizes,
        validation_summary=validation_summary,
        previous_look=previous_look,
    )
    lut33 = read_cube(bundle["exported_files"].get("cube_33") or next(iter(bundle["exported_files"].values())))
    visuals = generate_visual_deliverables(
        look,
        lut33,
        vdir,
        source_photo_paths=photos,
        bundle_info=bundle,
        optimization_summary=optimization_summary,
    )
    return {
        "look_name": look.name,
        "slug": look.slug,
        "version": look.version,
        "mood": look.mood,
        "output_dir": str(vdir),
        "exported_files": bundle["exported_files"],
        "sl3d_reports": bundle["sl3d_reports"],
        "visuals": visuals,
    }


def cmd_list_stocks(_args: argparse.Namespace) -> int:
    rows = []
    for slug in list_stocks():
        spec = get_stock_look(slug)
        rows.append(
            {
                "slug": slug,
                "name": spec.name,
                "intended": spec.intended_stock_or_look,
                "mood": spec.mood,
                "confidence": spec.approximation_confidence,
            }
        )
    print(json.dumps(rows, indent=2))
    return 0


def cmd_stock(args: argparse.Namespace) -> int:
    look = get_stock_look(args.stock)
    if args.name:
        look.name = args.name
    val_imgs = [load_image_rgb_float(p, max_dim=512) for p in (args.photos or []) if Path(p).is_file()]
    opt = iterative_evaluate_and_refine(look, validation_images=val_imgs, max_iterations=args.max_iter)
    res = _run_export_and_visuals(
        opt.best_look,
        Path(args.out),
        photos=args.photos,
        resolutions=_parse_resolutions(args.sizes),
        validation_summary={"iterations": [r.__dict__ for r in opt.iterations], "warnings": opt.warnings},
        optimization_summary={
            "solver_backend": opt.solver_backend,
            "best_iteration": opt.best_iteration,
            "total_iterations": len(opt.iterations),
        },
    )
    print(json.dumps(res, indent=2))
    return 0


def cmd_describe(args: argparse.Namespace) -> int:
    look = look_from_description(args.prompt, name=args.name)
    val_imgs = [load_image_rgb_float(p, max_dim=512) for p in (args.photos or []) if Path(p).is_file()]
    opt = iterative_evaluate_and_refine(look, validation_images=val_imgs, max_iterations=args.max_iter)
    res = _run_export_and_visuals(
        opt.best_look,
        Path(args.out),
        photos=args.photos,
        resolutions=_parse_resolutions(args.sizes),
        validation_summary={"iterations": [r.__dict__ for r in opt.iterations], "warnings": opt.warnings},
        optimization_summary={
            "solver_backend": opt.solver_backend,
            "best_iteration": opt.best_iteration,
            "total_iterations": len(opt.iterations),
        },
    )
    print(json.dumps(res, indent=2))
    return 0


def cmd_match(args: argparse.Namespace) -> int:
    if args.before and args.after:
        orig = load_image_rgb_float(args.before, max_dim=768)
        grad = load_image_rgb_float(args.after, max_dim=768)
        opt = fit_paired_look(
            orig,
            grad,
            name=args.name or "Matched Paired Look",
            slug=(args.slug or "matched-paired-look"),
            max_rounds=args.max_iter,
        )
        photos = list(args.photos or [])
        if args.before not in photos:
            photos.insert(0, args.before)
        opt_summary = {
            "mode": "paired_before_after",
            "solver_backend": opt.solver_backend,
            "best_iteration": opt.best_iteration,
            "mean_delta_e00": round(opt.metrics["mean_delta_e00"], 3),
            "p95_delta_e00": round(opt.metrics["p95_delta_e00"], 3),
            "luminance_rmse": round(opt.metrics["luminance_rmse"], 5),
            "ssim_luma": round(opt.metrics["ssim_luma"], 4),
        }
    elif args.references:
        ref_imgs = [load_image_rgb_float(p, max_dim=768) for p in args.references]
        val_imgs = [load_image_rgb_float(p, max_dim=512) for p in (args.photos or []) if Path(p).is_file()]
        opt = fit_unpaired_reference_look(
            ref_imgs,
            validation_images=val_imgs or None,
            name=args.name or "Reference-Inspired Look",
            slug=(args.slug or "reference-inspired-look"),
            max_rounds=args.max_iter,
        )
        photos = list(args.photos or [])
        opt_summary = {
            "mode": "unpaired_reference_generalization",
            "reference_count": len(ref_imgs),
            "solver_backend": opt.solver_backend,
            "best_iteration": opt.best_iteration,
            "note": "Unpaired statistical fit — visual consistency guide only, not exact film calibration proof.",
        }
    else:
        raise SystemExit("Provide either --before and --after, or one or more --reference paths.")

    res = _run_export_and_visuals(
        opt.best_look,
        Path(args.out),
        photos=photos,
        resolutions=_parse_resolutions(args.sizes),
        validation_summary={
            "iterations": [r.__dict__ for r in opt.iterations],
            "metrics": opt.metrics,
            "warnings": opt.warnings,
        },
        optimization_summary=opt_summary,
    )
    print(json.dumps(res, indent=2))
    return 0


def cmd_refine(args: argparse.Namespace) -> int:
    prev_look, meta_path = load_latest_look(args.source)
    updated, changes = refine_look_nl(prev_look, args.instruction)
    val_imgs = [load_image_rgb_float(p, max_dim=512) for p in (args.photos or []) if Path(p).is_file()]
    opt = iterative_evaluate_and_refine(updated, validation_images=val_imgs, max_iterations=2)

    vdir = meta_path.parent
    if args.out:
        out_root = Path(args.out)
    elif vdir.name.startswith("v") and vdir.name[1:].isdigit():
        out_root = vdir.parent.parent          # <root>/<slug>/vN/metadata.json
    else:
        out_root = vdir                        # a flat folder: export beside it, never above
    res = _run_export_and_visuals(
        opt.best_look,
        out_root,
        photos=args.photos,
        resolutions=_parse_resolutions(args.sizes),
        validation_summary={
            "refined_from": str(meta_path),
            "instruction": args.instruction,
            "applied_changes": changes,
            "iterations": [r.__dict__ for r in opt.iterations],
        },
        optimization_summary={
            "refined_from_version": prev_look.version,
            "changes": "; ".join(changes),
        },
        previous_look=prev_look,
    )
    res["applied_changes"] = changes
    print(json.dumps(res, indent=2))
    return 0


def cmd_apply(args: argparse.Namespace) -> int:
    lut_p = Path(args.lut)
    lut = read_sl3d(lut_p) if lut_p.suffix.lower() == ".sl3d" else read_cube(lut_p)
    img_u8 = load_image_rgb_uint8(args.image)
    arr = img_u8.astype(np.float64) / 255.0
    out_arr = apply_lut_tetrahedral(
        arr,
        lut,
        input_space=args.input_space,
        allow_space_mismatch=args.allow_space_mismatch,
    )
    out_u8 = np.rint(np.clip(out_arr, 0.0, 1.0) * 255.0).astype(np.uint8)
    saved = save_image_rgb_uint8(out_u8, args.output)
    print(json.dumps({"input": str(args.image), "lut": str(lut_p), "output": str(saved)}, indent=2))
    return 0


def cmd_convert(args: argparse.Namespace) -> int:
    src = Path(args.input)
    dst = Path(args.output)
    if src.suffix.lower() == ".cube" and dst.suffix.lower() == ".sl3d":
        lut = read_cube(src)
        out_p, report = write_sl3d(lut, dst, quantization_mode=args.quantization)
        print(json.dumps({"output": str(out_p), "quantization_report": report.to_dict()}, indent=2))
        return 0
    if src.suffix.lower() == ".sl3d" and dst.suffix.lower() == ".cube":
        lut = read_sl3d(src)
        out_p = write_cube(lut, dst, precision=6)
        print(
            json.dumps(
                {
                    "output": str(out_p),
                    "warning": "Source was 8-bit SL3D; converted .cube reflects 8-bit quantized lattice.",
                },
                indent=2,
            )
        )
        return 0
    raise SystemExit("Supported conversions: .cube -> .sl3d or .sl3d -> .cube")


def cmd_analyze(args: argparse.Namespace) -> int:
    analyses = [analyze_image(load_image_rgb_float(p, max_dim=1024), label=Path(p).name) for p in args.images]
    if len(analyses) == 1:
        print(json.dumps(analyses[0], indent=2))
    else:
        print(json.dumps({"per_image": analyses, "aggregate": aggregate_reference_analyses(analyses)}, indent=2))
    return 0


def cmd_inspect(args: argparse.Namespace) -> int:
    p = Path(args.lut)
    lut = read_sl3d(p) if p.suffix.lower() == ".sl3d" else read_cube(p)
    print(json.dumps(inspect_lut(lut), indent=2))
    return 0


def cmd_demo(args: argparse.Namespace) -> int:
    """Generate 3 complete demonstration looks showcasing all 3 Film Lab workflows."""
    out_root = Path(args.out)
    photos = [p for p in (args.photos or []) if Path(p).is_file()]
    results = []

    # 1. Named film stock emulation: Kodak Portra 400
    portra = get_stock_look("portra-400")
    opt1 = iterative_evaluate_and_refine(portra, max_iterations=2)
    results.append(
        _run_export_and_visuals(
            opt1.best_look,
            out_root,
            photos=photos,
            optimization_summary={"workflow": "film_stock_emulation", "stock": "Kodak Portra 400"},
        )
    )

    # 2. Natural-language creative brief: "Muted greens, warm highlights and soft shadows"
    nl_look = look_from_description(
        "Muted greens, warm highlights and soft shadows with a gentle nostalgic summer feel",
        name="Warm Summer Sage",
    )
    opt2 = iterative_evaluate_and_refine(nl_look, max_iterations=2)
    results.append(
        _run_export_and_visuals(
            opt2.best_look,
            out_root,
            photos=photos,
            optimization_summary={"workflow": "natural_language_creation"},
        )
    )

    # 3. Tungsten night film stock + conversational refinement demo (v1 -> v2)
    cs800 = get_stock_look("cinestill-800t")
    opt3 = iterative_evaluate_and_refine(cs800, max_iterations=2)
    r3_v1 = _run_export_and_visuals(
        opt3.best_look,
        out_root,
        photos=photos,
        optimization_summary={"workflow": "film_stock_emulation", "stock": "CineStill 800T"},
    )
    results.append(r3_v1)

    # Also demonstrate non-destructive refinement on v1 -> v2
    v2_look, changes = refine_look_nl(opt3.best_look, "make the shadows cooler without affecting the highlights")
    r3_v2 = _run_export_and_visuals(
        v2_look,
        out_root,
        photos=photos,
        previous_look=opt3.best_look,
        optimization_summary={"workflow": "conversational_refinement", "changes": "; ".join(changes)},
    )
    results.append(r3_v2)

    print(json.dumps({"demos_generated": len(results), "results": results}, indent=2))
    return 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="film_lab_cli.py",
        description="Silver Lantern Film Lab — Photographic 3D LUT generator, evaluator, and Silver Lantern exporter.",
    )
    sub = p.add_subparsers(dest="command", required=True)

    sp = sub.add_parser("list-stocks", help="List built-in researched film stocks.")
    sp.set_defaults(func=cmd_list_stocks)

    sp = sub.add_parser("stock", help="Generate a LUT suite for a named film stock.")
    sp.add_argument("stock", help="Film stock name or slug (e.g. 'Portra 400', 'velvia-50', 'cinestill-800t').")
    sp.add_argument("-o", "--out", default="./film_lab_out", help="Output workspace directory.")
    sp.add_argument("--name", help="Optional custom display title.")
    sp.add_argument("--photo", dest="photos", action="append", help="Optional real test photograph(s) for visual proofs.")
    sp.add_argument("--sizes", default="17,33,65", help="Comma-separated .cube sizes (default: 17,33,65).")
    sp.add_argument("--max-iter", type=int, default=3, help="Maximum refinement iterations.")
    sp.set_defaults(func=cmd_stock)

    sp = sub.add_parser("describe", help="Generate a LUT suite from a natural-language creative description.")
    sp.add_argument("prompt", help="Expressive photographic look description.")
    sp.add_argument("-o", "--out", default="./film_lab_out", help="Output workspace directory.")
    sp.add_argument("--name", help="Optional display title.")
    sp.add_argument("--photo", dest="photos", action="append", help="Optional real test photograph(s) for visual proofs.")
    sp.add_argument("--sizes", default="17,33,65", help="Comma-separated .cube sizes (default: 17,33,65).")
    sp.add_argument("--max-iter", type=int, default=3, help="Maximum refinement iterations.")
    sp.set_defaults(func=cmd_describe)

    sp = sub.add_parser("match", help="Match one or more reference photographs or a before/after pair.")
    sp.add_argument("--before", help="Ungraded original image (for paired fitting).")
    sp.add_argument("--after", help="Graded target image (for paired fitting).")
    sp.add_argument("--reference", dest="references", action="append", help="Unpaired reference photograph(s).")
    sp.add_argument("--photo", dest="photos", action="append", help="Validation/proof photograph(s).")
    sp.add_argument("-o", "--out", default="./film_lab_out", help="Output workspace directory.")
    sp.add_argument("--name", help="Look title.")
    sp.add_argument("--slug", help="Output folder slug.")
    sp.add_argument("--sizes", default="17,33,65", help="Comma-separated .cube sizes.")
    sp.add_argument("--max-iter", type=int, default=3, help="Maximum bounded optimization rounds.")
    sp.set_defaults(func=cmd_match)

    sp = sub.add_parser("refine", help="Iteratively refine an existing Film Lab look, preserving prior versions.")
    sp.add_argument("source", help="Path to existing look folder or metadata.json.")
    sp.add_argument("instruction", help="Natural-language refinement (e.g. 'a little warmer', 'more subdued greens').")
    sp.add_argument("-o", "--out", help="Optional alternate output root directory.")
    sp.add_argument("--photo", dest="photos", action="append", help="Optional test photograph(s) for visual proofs.")
    sp.add_argument("--sizes", default="17,33,65", help="Comma-separated .cube sizes.")
    sp.set_defaults(func=cmd_refine)

    sp = sub.add_parser("apply", help="Apply a .cube or .sl3d LUT to an image using tetrahedral interpolation.")
    sp.add_argument("lut", help="Path to .cube or .sl3d LUT file.")
    sp.add_argument("image", help="Input photograph path.")
    sp.add_argument("-o", "--output", required=True, help="Output image path.")
    sp.add_argument("--input-space", default="sRGB", help="Explicit input image color space (default: sRGB).")
    sp.add_argument("--allow-space-mismatch", action="store_true", help="Override transfer-function mismatch guard.")
    sp.set_defaults(func=cmd_apply)

    sp = sub.add_parser("convert", help="Convert between high-precision .cube and 8-bit Silver Lantern .sl3d.")
    sp.add_argument("input", help="Input .cube or .sl3d path.")
    sp.add_argument("output", help="Output .sl3d or .cube path.")
    sp.add_argument("--quantization", choices=("round", "truncate"), default="round")
    sp.set_defaults(func=cmd_convert)

    sp = sub.add_parser("analyze", help="Analyze pixel tone, chroma, hue sectors, and clipping of image(s).")
    sp.add_argument("images", nargs="+", help="One or more photograph paths.")
    sp.set_defaults(func=cmd_analyze)

    sp = sub.add_parser("inspect", help="Inspect a .cube or .sl3d LUT for monotonicity, gamut bounds, and smoothness.")
    sp.add_argument("lut", help="Path to .cube or .sl3d file.")
    sp.set_defaults(func=cmd_inspect)

    sp = sub.add_parser("demo", help="Generate complete demonstration looks and visual deliverables.")
    sp.add_argument("-o", "--out", default="./demo_outputs", help="Output directory for demonstration looks.")
    sp.add_argument("--photo", dest="photos", action="append", help="Genuine source photograph(s) to grade in demos.")
    sp.set_defaults(func=cmd_demo)

    return p


def main(argv: Optional[List[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    missing = [p for p in (getattr(args, "photos", None) or []) if not Path(p).is_file()]
    if missing:
        parser.error("--photo not found: " + ", ".join(missing))
    try:
        return int(args.func(args))
    except (OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
