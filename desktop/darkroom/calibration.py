"""Sensor calibration profile -> bridge arguments.

Reads the profile.json written by tools/sensor_calibration (schema
``silver-lantern.sensor-calibration``) and turns it into the bridge's
``--cal-black`` / ``--cal-defects`` options. The active-area crop is not taken
from here: the bridge applies the CR2's own SensorInfo crop.

The profile is user-supplied input, so it is validated before use. A measured
black level is used only when every source shares one ISO with a measurement;
defect coordinates are the tool's stored-frame (slice-corrected) coordinates.
"""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
from typing import Any, Iterable

MAX_DEFECTS = 4096   # bridge limit


class CalibrationError(ValueError):
    pass


def load(path: str | Path) -> dict[str, Any]:
    try:
        data = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise CalibrationError(f"cannot read calibration profile: {exc}") from exc
    if not isinstance(data, dict) or "sensor-calibration" not in str(data.get("schema", "")):
        raise CalibrationError("not a Silver Lantern sensor calibration profile")
    return data


def _black_for_iso(profile: dict[str, Any], iso: int) -> int | None:
    rows = profile.get("measurements", {}).get("black_level", {}).get("per_iso", [])
    for row in rows if isinstance(rows, list) else []:
        if isinstance(row, dict) and row.get("iso") == iso:
            median = (row.get("black_level_dn") or {}).get("median")
            if isinstance(median, (int, float)) and 0 < median < 65535:
                return int(round(median))
    return None


def _defects(profile: dict[str, Any]) -> list[tuple[int, int]]:
    points = profile.get("measurements", {}).get("defects", {}).get("points", [])
    out = []
    for p in points if isinstance(points, list) else []:
        if not isinstance(p, dict):
            continue
        x, y = p.get("x"), p.get("y")
        if isinstance(x, int) and isinstance(y, int) and 0 <= x < 65536 and 0 <= y < 65536:
            out.append((x, y))
    if len(out) > MAX_DEFECTS:
        raise CalibrationError(f"profile lists {len(out)} defects; the limit is {MAX_DEFECTS}")
    return out


def bridge_options(profile: dict[str, Any] | None, isos: Iterable[int | None]) -> list[str]:
    """Bridge options for sources with these ISO values ([] without a profile)."""
    if not profile:
        return []
    args: list[str] = []
    distinct = {i for i in isos}
    if len(distinct) == 1:
        iso = next(iter(distinct))
        black = _black_for_iso(profile, iso) if isinstance(iso, int) else None
        if black is not None:
            args += ["--cal-black", str(black)]
    defects = _defects(profile)
    if defects:
        args += ["--cal-defects", ";".join(f"{x},{y}" for x, y in defects)]
    return args


def identity(args: list[str]) -> str:
    """Short stable identity of calibration arguments, for cache names."""
    if not args:
        return ""
    return hashlib.sha256("\0".join(args).encode("utf-8")).hexdigest()[:12]
