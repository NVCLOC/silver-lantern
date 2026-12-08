"""Shared development planning for single exports and the persistent batch queue.

This module owns the rules that decide whether a job may run and how its
native bridge arguments are built. The UI, the batch runner and tests use the
same code, so a job accepted in the queue has the same plan as the one the
bridge receives. It never processes pixels and never changes the bridge.
"""

from __future__ import annotations

import math
import re
import zlib
from dataclasses import dataclass, field, replace
from pathlib import Path
from typing import Sequence

from . import processing
from .capabilities import UnavailableError
from .engine import Bridge
from .model import (
    DESKTOP_MAX_EXPOSURES, FORMATS, HIGH_PRECISION_FORMATS, MODE_SEQUENCE,
    OUTPUT_DEVELOP, OUTPUT_SLN, SOURCE_CR2, SOURCE_SLN, FilmSettings,
)


class DevelopError(ValueError):
    """A job cannot be planned; the message is user-facing."""


@dataclass(frozen=True)
class DevelopInput:
    """One source exposure, read-only."""

    path: Path
    entry: int | None = None
    name: str = ""
    exif: dict = field(default_factory=dict)
    fingerprint: str = ""

    @property
    def filename(self) -> str:
        return self.name or self.path.name

    @property
    def key(self) -> str:
        return str(self.path) if self.entry is None else f"{self.path}#{self.entry}"


@dataclass(frozen=True)
class DevelopSpec:
    """A complete, immutable development plan for one output file."""

    inputs: tuple[DevelopInput, ...]
    source_kind: str
    settings: FilmSettings
    output: Path
    project_seed: int = 1
    profile_path: Path | None = None
    container: Path | None = None
    preview_out: Path | None = None
    preview_w: int = 1200
    preview_h: int = 900
    work_root: Path | None = None
    reference: int = 0
    calibration_args: tuple[str, ...] = ()

    @property
    def high_precision(self) -> bool:
        return self.settings.format in HIGH_PRECISION_FORMATS

    @property
    def mode(self) -> str:
        return self.settings.mode

    @property
    def fusion(self) -> str:
        """Fusion the bridge will run; single-mode jobs always blend."""
        if self.mode != MODE_SEQUENCE:
            return "blend"
        return self.settings.fusion

    @property
    def count(self) -> int:
        return len(self.inputs)

    def cleanup(self) -> list[Path]:
        out = [Path(str(self.output) + ".part")]
        if self.preview_out is not None:
            out.append(Path(str(self.preview_out) + ".part"))
        return out

    def source_names(self) -> list[str]:
        return [i.filename for i in self.inputs]


def seed_for(settings: FilmSettings, inputs: Sequence[DevelopInput],
             fusion: str = "") -> int:
    """Stable grain seed for an immutable job snapshot."""
    material = "|".join([settings.profile, settings.blend,
                         *[i.fingerprint or i.key for i in inputs]])
    selected = fusion or (settings.fusion if len(inputs) > 1 else "blend")
    if selected != "blend":
        material += "|" + selected
    return zlib.crc32(material.encode("utf-8", "surrogatepass")) & 0xFFFFFFFF


_DECIMAL = re.compile(r"[+-]?(?:[0-9]+\.?[0-9]*|\.[0-9]+)(?:[eE][+-]?[0-9]+)?")


def exposures_error(text: str, count: int) -> str:
    """Why the HDR exposure override cannot be sent for ``count`` exposures ("" if it can).

    The bridge takes exactly one positive finite linear value per exposure.
    An empty override means "no override" and is valid.
    """
    text = (text or "").strip()
    if not text:
        return ""
    values = [v.strip(" \t") for v in text.split(",")]
    if len(values) != count:
        return (f"The exposure override lists {len(values)} value(s), but this sequence has "
                f"{count} accepted exposure(s). Enter one value per exposure, or clear it.")
    for number, value in enumerate(values, 1):
        if not _DECIMAL.fullmatch(value) or not (0.0 < float(value) < math.inf):
            return (f"Exposure override value #{number} ({value or 'empty'}) must be a "
                    "positive number.")
    return ""


def validate(spec: DevelopSpec, *, batch: bool = False) -> None:
    """Raise DevelopError unless the bridge will accept the plan."""
    n = len(spec.inputs)
    if n < 1:
        raise DevelopError("no exposures are selected for development")
    if n > DESKTOP_MAX_EXPOSURES:
        raise DevelopError(
            f"{n} exposures exceed the desktop limit of {DESKTOP_MAX_EXPOSURES}. "
            "Split the batch into groups of at most 64 or reject exposures.")
    if spec.source_kind not in (SOURCE_CR2, SOURCE_SLN):
        raise DevelopError(f"unknown source kind {spec.source_kind!r}")
    if spec.settings.format not in FORMATS:
        raise DevelopError(f"unknown output format {spec.settings.format!r}")
    if spec.settings.output == OUTPUT_SLN:
        if batch:
            raise DevelopError("batch jobs develop images; SLN export is a single-session action")
        raise DevelopError("this plan is for image development, not SLN export")
    if spec.settings.output not in (OUTPUT_DEVELOP, ""):
        raise DevelopError("the job output is not desktop development")
    if spec.settings.lut:
        if spec.settings.format == "dng":
            raise DevelopError("a 3D LUT cannot be applied to linear DNG; remove the LUT "
                               "or choose TIFF 16-bit / JPEG")
        if not Path(spec.settings.lut).is_file():
            raise DevelopError(f"the selected LUT is missing: {Path(spec.settings.lut).name}")
    if spec.source_kind == SOURCE_SLN:
        if spec.container is None:
            raise DevelopError("the SLN container is missing")
        if any(i.entry is None for i in spec.inputs):
            raise DevelopError("an SLN job must address container entries")
        if any(i.path != spec.inputs[0].path for i in spec.inputs):
            raise DevelopError("an SLN job develops entries from one container")
    else:
        if any(i.entry is not None for i in spec.inputs):
            raise DevelopError("a CR2 job cannot contain SLN entries")

    high = spec.high_precision
    if high:
        if spec.source_kind != SOURCE_CR2:
            raise DevelopError(
                "The experimental 16-bit export reads CR2 files directly and does not "
                "develop SLN container entries. Use JPEG / 8-bit TIFF, or open the "
                "original CR2 files.")
        if spec.mode == MODE_SEQUENCE and spec.settings.fusion not in ("blend", "hdr"):
            raise DevelopError(
                "The experimental 16-bit export supports linear-light blending and HDR "
                "reconstruction. Choose blend or HDR, or JPEG / 8-bit TIFF for registered "
                "denoise or super-resolution.")
    else:
        if spec.profile_path is None or not Path(spec.profile_path).is_file():
            raise DevelopError("the film profile is missing; choose another profile")
        try:
            processing.plan_for(processing.ProcessingRequest(
                exposures=tuple(i.path for i in spec.inputs),
                settings={"source": spec.source_kind, "fusion": spec.fusion},
            ))
        except (ValueError, UnavailableError) as exc:
            raise DevelopError(str(exc))
    if spec.fusion == "hdr":
        message = exposures_error(spec.settings.exposures, n)
        if message:
            raise DevelopError(message)

    out = _resolved(spec.output)
    for item in spec.inputs:
        source = _resolved(item.path)
        if out == source or _resolved(Path(str(spec.output) + ".part")) == source:
            raise DevelopError("an output would replace one of its own sources; "
                               "choose a different output folder or name")
    if spec.source_kind == SOURCE_SLN and spec.container is not None:
        if out == _resolved(spec.container):
            raise DevelopError("an output would replace the SLN container")
    try:
        if spec.output.exists() and spec.output.is_dir():
            raise DevelopError(f"{spec.output} is a folder, not an output file")
    except OSError:
        pass


def _resolved(path: Path) -> str:
    try:
        return str(Path(path).resolve()).casefold()
    except OSError:
        return str(path).casefold()


def validate_and_raise(spec: DevelopSpec, *, batch: bool = False) -> DevelopSpec:
    validate(spec, batch=batch)
    return spec


def build_args(bridge: Bridge, spec: DevelopSpec) -> list[str]:
    """The exact bridge command for ``spec``; raises DevelopError if invalid."""
    validate_and_raise(spec, batch=True)
    return bridge_args(bridge, spec)


def bridge_args(bridge: Bridge, spec: DevelopSpec) -> list[str]:
    """Bridge command for ``spec`` without re-validating it.

    The single mapping from settings to bridge options, used by the queue
    (through build_args) and by the UI Export, so the same settings always
    produce the same options. Callers validate the spec first.
    """
    settings = spec.settings.validate()
    inputs = spec.inputs
    reference = min(max(spec.reference, 0), len(inputs) - 1)
    fusion = spec.fusion
    blend = "single" if spec.mode != MODE_SEQUENCE else settings.blend
    raws: list[str | int]
    if spec.source_kind == SOURCE_SLN:
        raws = [int(i.entry) for i in inputs if i.entry is not None]
    else:
        raws = [str(i.path) for i in inputs]
    exposures = settings.exposures if fusion == "hdr" else ""
    if spec.high_precision:
        ref = inputs[reference]
        exif = ref.exif or {}
        return bridge.develop16_args(
            raws, spec.output, settings.format, blend, settings.weight,
            profile=spec.profile_path if settings.format == "tiff16" else None,
            push_pull=settings.push_pull,
            exposure_seconds=exif.get("exposure_seconds"),
            fnumber=exif.get("fnumber"),
            iso=exif.get("iso"),
            captured_at=_exif_datetime(exif.get("captured_at", "")),
            source_name=ref.filename,
            lut=(settings.lut or None) if settings.format == "tiff16" else None,
            calibration=spec.calibration_args,
            fusion=fusion,
            sln=spec.container if spec.source_kind == SOURCE_SLN else None,
            reference=reference,
            ram_budget_mb=settings.ram_budget_mb,
            work_root=spec.work_root,
            preview_out=spec.preview_out,
            preview_w=spec.preview_w,
            preview_h=spec.preview_h,
            seed=spec.project_seed,
            overrides=settings.overrides(),
            film_engine=settings.film_engine,
            look="neutral" if settings.format == "dng" else settings.look,
            hdr_tonemap=settings.hdr_tonemap,
            hdr_exposure=settings.hdr_exposure,
            hdr_white=settings.hdr_white,
            hdr_deghost=settings.hdr_deghost,
            exposures=exposures,
        )
    return bridge.develop_args(
        raws, spec.output, settings.format, settings.quality, spec.profile_path,
        blend, settings.weight, spec.project_seed,
        spec.preview_out, spec.preview_w, spec.preview_h, settings.overrides(),
        fusion=fusion,
        sln=spec.container if spec.source_kind == SOURCE_SLN else None,
        sr_scale=settings.sr_scale,
        reference=reference,
        ram_budget_mb=settings.ram_budget_mb,
        work_root=spec.work_root,
        lut=settings.lut or None,
        calibration=spec.calibration_args,
        film_engine=settings.film_engine,
        look=settings.look,
        hdr_tonemap=settings.hdr_tonemap,
        hdr_exposure=settings.hdr_exposure,
        hdr_white=settings.hdr_white,
        hdr_deghost=settings.hdr_deghost,
        exposures=exposures,
    )


def _exif_datetime(text: str) -> str:
    text = str(text or "").strip()
    if len(text) >= 19:
        return text[:10].replace("-", ":") + " " + text[11:19]
    return ""


def prepare_output_dir(path: Path) -> None:
    """Create/check the output folder with a real write probe."""
    out = Path(path)
    try:
        out.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        raise DevelopError(f"cannot create the output folder {out}: {exc}")
    if not out.is_dir():
        raise DevelopError(f"the output path is not a folder: {out}")
    probe = out / ".silver-lantern-write-test"
    try:
        probe.write_text("ok", encoding="utf-8")
        probe.unlink()
    except OSError as exc:
        raise DevelopError(f"the output folder is not writable ({out}): {exc}")


def with_output(spec: DevelopSpec, output: Path) -> DevelopSpec:
    return replace(spec, output=Path(output))


def with_work_root(spec: DevelopSpec, work_root: Path) -> DevelopSpec:
    return replace(spec, work_root=Path(work_root))
