"""Alignment, denoise and fusion stages of the desktop pipeline.

The pipelines are::

    CR2 (camera development, <= 8)  -> engine RAW development
        -> linear-light exposure blend, registration + multi-frame denoise,
           or exposure-normalized HDR reconstruction + tone mapping
        -> engine film render -> JPEG/TIFF

    SLN container (2..64)  -> checksum-verified entry extraction
        -> engine RAW development into storage-backed frame tiles
        -> registration -> multi-frame denoise or super-resolution, one
           journaled (resumable) band at a time
        -> engine film render -> JPEG/TIFF

Every stage runs in the native bridge (desktop/native/sequence.c composing
engine/experimental/{registration,multiframe,superresolution,scratch,sln}).
This module only describes the stages and validates a request before it is
submitted, with the same rules the bridge enforces, so the UI can refuse an
impossible plan before starting a job. Nothing here processes pixels.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from enum import Enum
from pathlib import Path
from typing import Protocol

from .capabilities import Availability, UnavailableError
from .model import DESKTOP_MAX_EXPOSURES, SOURCE_SLN


class Stage(str, Enum):
    ALIGN = "align"
    DENOISE = "denoise"
    FUSE = "fuse"


@dataclass(frozen=True)
class ProcessingRequest:
    exposures: tuple[Path, ...]
    caches: tuple[Path, ...] = ()
    seed: int = 0
    settings: dict = field(default_factory=dict)   # "source": cr2|sln, "fusion", "sr_scale"


@dataclass(frozen=True)
class PlanStep:
    stage: Stage
    module_id: str
    description: str


@dataclass(frozen=True)
class ProcessingPlan:
    steps: tuple[PlanStep, ...] = ()
    notes: tuple[str, ...] = ()


class ProcessingModule(Protocol):
    id: str
    label: str
    stage: Stage
    availability: Availability

    def plan(self, request: ProcessingRequest) -> ProcessingPlan:
        ...


class UnavailableModule:
    def __init__(self, module_id: str, label: str, stage: Stage, reason: str):
        self.id = module_id
        self.label = label
        self.stage = stage
        self.availability = Availability.no(reason)

    def plan(self, request: ProcessingRequest) -> ProcessingPlan:
        raise UnavailableError(self.availability.reason)


class SequenceModule:
    """A stage the bridge runs for registered multi-frame development."""

    def __init__(self, module_id: str, label: str, stage: Stage, description: str,
                 sln_only: bool = False):
        self.id = module_id
        self.label = label
        self.stage = stage
        self.description = description
        self.sln_only = sln_only
        self.availability = Availability.yes()

    def plan(self, request: ProcessingRequest) -> ProcessingPlan:
        n = len(request.exposures)
        sln = request.settings.get("source") == SOURCE_SLN
        if n < 2:
            raise ValueError(f"{self.label} needs at least two exposures")
        if self.sln_only and not sln:
            raise ValueError(f"{self.label} reads an SLN container")
        if n > DESKTOP_MAX_EXPOSURES:
            raise ValueError(f"{self.label}: {n} exposures exceed the desktop limit of "
                             f"{DESKTOP_MAX_EXPOSURES}")
        return ProcessingPlan(steps=(PlanStep(self.stage, self.id, self.description),))


ALIGN = SequenceModule(
    "align.subpixel", "Sub-pixel registration", Stage.ALIGN,
    "Translation + rotation against the reference exposure (engine/experimental/registration); "
    "exposures below its confidence or local-motion thresholds are excluded and reported.",
)
DENOISE = SequenceModule(
    "denoise.multiframe", "Multi-frame denoise", Stage.DENOISE,
    "Robust linear-light merge of the registered exposures (engine/experimental/multiframe); "
    "desktop development (CR2 or SLN) uses the 64-frame desktop policy; the 8-frame camera "
    "policy applies to the camera only.",
)
SUPERRES = SequenceModule(
    "fusion.superres", "Super-resolution", Stage.FUSE,
    "Multi-frame reconstruction at native, 1.5x, 2x or experimental 3x "
    "(engine/experimental/superresolution). Desktop only: CR2 sequences or SLN containers.",
)
HDR = SequenceModule(
    "fusion.hdr", "HDR reconstruction", Stage.FUSE,
    "Exposure-normalized bracketed fusion (engine/experimental/hdr) with sub-pixel "
    "registration, motion rejection and adjustable tone mapping; ends in C2 sRGB "
    "for 8-bit or 16-bit output, or scene-linear C1 for a linear DNG.",
)

DEFAULT_MODULES: tuple[ProcessingModule, ...] = (ALIGN, DENOISE, SUPERRES, HDR)


def modules() -> tuple[ProcessingModule, ...]:
    return DEFAULT_MODULES


def available_modules() -> tuple[ProcessingModule, ...]:
    return tuple(m for m in DEFAULT_MODULES if m.availability.available)


def plan_for(request: ProcessingRequest) -> ProcessingPlan:
    """Stages a develop request will run; raises ValueError for one the bridge refuses."""
    fusion = request.settings.get("fusion", "blend")
    if fusion == "blend":
        return ProcessingPlan(notes=("Linear-light exposure blend; no registration.",))
    if fusion not in ("denoise", "superres", "hdr"):
        raise ValueError(f"unknown fusion {fusion!r}")
    second = DENOISE if fusion == "denoise" else (SUPERRES if fusion == "superres" else HDR)
    steps = ALIGN.plan(request).steps + second.plan(request).steps
    return ProcessingPlan(steps=steps)


def describe() -> list[dict]:
    return [
        {
            "id": m.id,
            "label": m.label,
            "stage": m.stage.value,
            "available": m.availability.available,
            "reason": getattr(m, "description", "") or m.availability.reason,
        }
        for m in DEFAULT_MODULES
    ]
