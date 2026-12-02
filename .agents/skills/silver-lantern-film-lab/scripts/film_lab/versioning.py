"""Non-destructive versioned darkroom export & history management."""

from __future__ import annotations

from pathlib import Path
from typing import Dict, List, Optional, Tuple, Any
import json
import numpy as np

from .pipeline import LookSpec, sample_lut3d, apply_look
from .lut_io import CubeLUT, write_cube, write_sl3d, inspect_lut, SL3DQuantizationReport
from .recipe import write_film_recipe, build_metadata_sidecar, write_metadata_sidecar


DEFAULT_RESOLUTIONS = (17, 33, 65)


def next_version_dir(root_dir: str | Path, slug: str) -> Tuple[Path, int]:
    """Allocate a fresh non-destructive version directory (`<root>/<slug>/v1`, `v2`, ...)."""
    base = Path(root_dir) / slug
    base.mkdir(parents=True, exist_ok=True)
    existing = []
    for p in base.iterdir():
        if p.is_dir() and p.name.startswith("v") and p.name[1:].isdigit():
            existing.append(int(p.name[1:]))
    next_v = (max(existing) + 1) if existing else 1
    vdir = base / f"v{next_v}"
    vdir.mkdir(parents=True, exist_ok=True)
    return vdir, next_v


def load_latest_look(look_dir: str | Path) -> Tuple[LookSpec, Path]:
    """Load the latest versioned LookSpec from a look directory or a direct metadata JSON path."""
    p = Path(look_dir)
    if p.is_file() and p.suffix.lower() == ".json":
        data = json.loads(p.read_text(encoding="utf-8"))
        spec_dict = data.get("look_spec", data)
        return LookSpec.from_dict(spec_dict), p
    if p.is_dir():
        # Check for latest.json pointer or highest vN directory
        latest_ptr = p / "latest.json"
        if latest_ptr.is_file():
            info = json.loads(latest_ptr.read_text(encoding="utf-8"))
            meta_p = Path(info["metadata_path"])
            if not meta_p.is_absolute():
                meta_p = p / meta_p
            if meta_p.is_file():
                data = json.loads(meta_p.read_text(encoding="utf-8"))
                return LookSpec.from_dict(data["look_spec"]), meta_p
        # Direct metadata.json in version dir
        direct_meta = p / "metadata.json"
        if direct_meta.is_file():
            data = json.loads(direct_meta.read_text(encoding="utf-8"))
            return LookSpec.from_dict(data["look_spec"]), direct_meta
        vdirs = sorted(
            [d for d in p.iterdir() if d.is_dir() and d.name.startswith("v") and d.name[1:].isdigit()],
            key=lambda d: int(d.name[1:]),
        )
        if vdirs:
            meta_p = vdirs[-1] / "metadata.json"
            if meta_p.is_file():
                data = json.loads(meta_p.read_text(encoding="utf-8"))
                return LookSpec.from_dict(data["look_spec"]), meta_p
    raise FileNotFoundError(f"Could not locate a Film Lab LookSpec / metadata.json at {p}")


def diff_look_specs(prev: LookSpec, curr: LookSpec) -> Dict[str, Any]:
    """Compute a concise, human-inspectable dictionary of changed fields between two LookSpec versions."""
    d1 = prev.to_dict()
    d2 = curr.to_dict()
    ignore = {"version", "parent_version", "change_summary"}

    def _rec(a: Any, b: Any, prefix: str = "") -> Dict[str, Any]:
        out: Dict[str, Any] = {}
        if isinstance(a, dict) and isinstance(b, dict):
            for k in sorted(set(a.keys()) | set(b.keys())):
                if not prefix and k in ignore:
                    continue
                sub = f"{prefix}.{k}" if prefix else k
                out.update(_rec(a.get(k), b.get(k), sub))
        elif a != b:
            out[prefix] = {"before": a, "after": b}
        return out

    return _rec(d1, d2)


def export_look_bundle(
    look: LookSpec,
    out_dir: str | Path,
    *,
    resolutions: Tuple[int, ...] = DEFAULT_RESOLUTIONS,
    export_sl3d_sizes: Tuple[int, ...] = (17, 33),
    validation_summary: Optional[Dict[str, Any]] = None,
    previous_look: Optional[LookSpec] = None,
) -> Dict[str, Any]:
    """Export the complete LUT suite (.cube 17/33/65, .sl3d 17/33, .film recipes, metadata.json)."""
    vdir = Path(out_dir)
    vdir.mkdir(parents=True, exist_ok=True)
    slug = look.slug

    exported_files: Dict[str, str] = {}
    sl3d_reports: Dict[str, SL3DQuantizationReport] = {}
    lut_health: Dict[str, Any] = {}

    # Sample every resolution from the exact same continuous transformation
    for size in resolutions:
        table = sample_lut3d(look, size)
        lut = CubeLUT(
            table=table,
            title=f"{look.name} ({size}x{size}x{size})",
            input_space=look.input_space.name,
            output_space=look.output_space.name,
            comments=[
                f"Intended look: {look.intended_stock_or_look or look.description}",
                f"Version: v{look.version}",
                f"Confidence: {look.approximation_confidence}",
            ],
        )
        cube_name = f"{slug}_{size}.cube"
        cube_path = write_cube(lut, vdir / cube_name, precision=6)
        exported_files[f"cube_{size}"] = str(cube_path)
        lut_health[f"cube_{size}"] = inspect_lut(lut)

        if size in export_sl3d_sizes and size <= 65:
            sl3d_name = f"{slug}_{size}.sl3d"
            sl3d_path, qreport = write_sl3d(lut, vdir / sl3d_name, quantization_mode="round")
            exported_files[f"sl3d_{size}"] = str(sl3d_path)
            sl3d_reports[f"sl3d_{size}"] = qreport

    # Export Silver Lantern .film recipes (both spatial-only companion for LUT pairing AND standalone)
    spatial_recipe_path = write_film_recipe(look, vdir / f"{slug}_spatial.film", spatial_only=True)
    standalone_recipe_path = write_film_recipe(look, vdir / f"{slug}_standalone.film", spatial_only=False)
    exported_files["film_recipe_spatial_companion"] = str(spatial_recipe_path)
    exported_files["film_recipe_standalone"] = str(standalone_recipe_path)

    full_val = dict(validation_summary or {})
    full_val["lut_health"] = lut_health
    if previous_look is not None:
        full_val["diff_from_previous_version"] = diff_look_specs(previous_look, look)

    meta = build_metadata_sidecar(
        look,
        exported_files=exported_files,
        lut_resolutions=list(resolutions),
        sl3d_reports=sl3d_reports,
        validation_summary=full_val,
    )
    meta_path = write_metadata_sidecar(meta, vdir / "metadata.json")
    exported_files["metadata"] = str(meta_path)

    # Update parent look folder's latest.json pointer if inside a vN directory
    if vdir.name.startswith("v") and vdir.name[1:].isdigit():
        latest_ptr = vdir.parent / "latest.json"
        latest_ptr.write_text(
            json.dumps(
                {
                    "slug": slug,
                    "latest_version": look.version,
                    "version_dir": vdir.name,
                    "metadata_path": f"{vdir.name}/metadata.json",
                },
                indent=2,
            )
            + "\n",
            encoding="utf-8",
            newline="\n",
        )

    return {
        "output_dir": str(vdir),
        "exported_files": exported_files,
        "sl3d_reports": {k: v.to_dict() for k, v in sl3d_reports.items()},
        "lut_health": lut_health,
        "metadata_path": str(meta_path),
    }
