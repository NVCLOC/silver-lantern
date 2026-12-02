"""Interfaces for the upcoming alignment, denoise and fusion stages.

The current desktop pipeline is::

    CR2 -> engine RAW development -> optional linear-light exposure blend
        -> engine film render -> JPEG/TIFF

No alignment, denoise or fusion stage is applied in this build. The classes
below define the contract a future module must satisfy, and register the three
stages as explicitly unavailable so the UI can say so instead of silently
pretending they ran.

Contract for a real module:
  * it receives ``ProcessingRequest`` and returns a ``ProcessingPlan``;
  * it must be deterministic for a given seed and input list;
  * it must not mutate source files or the caller's cached PPM inputs;
  * it reports its own progress and honours cancellation in the host pipeline;
  * an unavailable module must raise ``UnavailableError`` rather than return
    an identity result that would look like a successful stage.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from enum import Enum
from pathlib import Path
from typing import Protocol

from .capabilities import Availability, UnavailableError


class Stage(str, Enum):
    ALIGN = "align"
    DENOISE = "denoise"
    FUSE = "fuse"


@dataclass(frozen=True)
class ProcessingRequest:
    exposures: tuple[Path, ...]
    caches: tuple[Path, ...] = ()
    seed: int = 0
    settings: dict = field(default_factory=dict)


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


DEFAULT_MODULES: tuple[ProcessingModule, ...] = (
    UnavailableModule(
        "align.translation",
        "Frame alignment",
        Stage.ALIGN,
        "Reserved for a new alignment module. Not present in this build; no alignment is applied.",
    ),
    UnavailableModule(
        "denoise.stage",
        "Denoise stage",
        Stage.DENOISE,
        "Reserved for a new denoise module. Not present in this build; no separate denoise pass is applied.",
    ),
    UnavailableModule(
        "fusion.sequence",
        "Fusion",
        Stage.FUSE,
        "Reserved for the fusion module. Not present in this build; only the existing linear-light exposure blend is available.",
    ),
)


def modules() -> tuple[ProcessingModule, ...]:
    return DEFAULT_MODULES


def available_modules() -> tuple[ProcessingModule, ...]:
    return tuple(m for m in DEFAULT_MODULES if m.availability.available)


def describe() -> list[dict]:
    return [
        {
            "id": m.id,
            "label": m.label,
            "stage": m.stage.value,
            "available": m.availability.available,
            "reason": m.availability.reason,
        }
        for m in DEFAULT_MODULES
    ]


def skipped_notes() -> tuple[str, ...]:
    return tuple(
        f"{m.label}: skipped ({m.availability.reason})"
        for m in DEFAULT_MODULES
        if not m.availability.available
    )
