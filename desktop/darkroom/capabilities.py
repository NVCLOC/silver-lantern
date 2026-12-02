"""Capability descriptions shared by importers and processing modules.

The desktop darkroom must never present unimplemented processing as working.
Every extension point therefore carries an explicit availability object that
the UI renders as available or unavailable, with the reason.
"""

from __future__ import annotations

from dataclasses import dataclass


@dataclass(frozen=True)
class Availability:
    available: bool
    reason: str = ""

    @classmethod
    def yes(cls) -> "Availability":
        return cls(True, "")

    @classmethod
    def no(cls, reason: str) -> "Availability":
        return cls(False, reason)


class UnavailableError(RuntimeError):
    """Raised when a caller tries to use an unavailable extension point."""
