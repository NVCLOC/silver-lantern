"""Non-destructive darkroom session model and JSON sidecar persistence.

Settings and rejection flags live in a small JSON sidecar under the user data
directory. Original CR2 files are opened read-only and never rewritten.
"""

from __future__ import annotations

import hashlib
import json
import os
import zlib
from dataclasses import dataclass, field, replace
from pathlib import Path
from typing import Any
from . import paths
from .exif import ExifInfo, read_exif
from .profiles import FilmProfile

BLEND_MODES = ("average", "add", "lighten", "darken", "weighted")
MODE_SINGLE = "single"
MODE_SEQUENCE = "sequence"


def fingerprint(path: Path) -> str:
    try:
        stat = path.stat()
        ident = hashlib.sha1(str(path.resolve()).encode("utf-8", "surrogatepass")).hexdigest()[:12]
        return f"{stat.st_size}:{stat.st_mtime_ns}:{ident}"
    except OSError:
        return "missing"


@dataclass
class FilmSettings:
    profile: str = "portra400.film"
    mode: str = MODE_SEQUENCE
    blend: str = "average"
    weight: float = 1.0
    format: str = "jpeg"
    quality: int = 92
    push_pull: float = 0.0
    grain_intensity: float = 0.0
    halation_intensity: float = 0.0
    saturation: float = 1.0
    contrast: float = 1.0
    bloom: float = 0.0
    grain_size: float = 1.0

    @classmethod
    def from_profile(cls, profile: FilmProfile) -> "FilmSettings":
        v = profile.values
        return cls(
            profile=profile.filename,
            push_pull=float(v.get("push_pull", 0.0)),
            grain_intensity=float(v.get("grain_intensity", 0.0)),
            halation_intensity=float(v.get("halation_intensity", 0.0)),
            saturation=float(v.get("saturation", 1.0)),
            contrast=float(v.get("contrast", 1.0)),
            bloom=float(v.get("bloom", 0.0)),
            grain_size=float(v.get("grain_size", 1.0)),
        )

    def validate(self) -> "FilmSettings":
        s = replace(self)
        s.mode = s.mode if s.mode in (MODE_SINGLE, MODE_SEQUENCE) else MODE_SEQUENCE
        s.blend = s.blend if s.blend in BLEND_MODES else "average"
        s.format = "tiff" if str(s.format).lower() == "tiff" else "jpeg"
        s.weight = _clamp(s.weight, 0.0, 1.0)
        s.quality = int(_clamp(s.quality, 1, 100))
        s.push_pull = _clamp(s.push_pull, -3.0, 3.0)
        s.grain_intensity = _clamp(s.grain_intensity, 0.0, 1.5)
        s.halation_intensity = _clamp(s.halation_intensity, 0.0, 1.5)
        s.saturation = _clamp(s.saturation, 0.25, 1.75)
        s.contrast = _clamp(s.contrast, 0.4, 1.6)
        s.bloom = _clamp(s.bloom, 0.0, 0.6)
        s.grain_size = _clamp(s.grain_size, 0.5, 2.5)
        return s

    def overrides(self) -> dict[str, float]:
        return {
            "push_pull": self.push_pull,
            "grain_intensity": self.grain_intensity,
            "grain_size": self.grain_size,
            "halation_intensity": self.halation_intensity,
            "saturation": self.saturation,
            "contrast": self.contrast,
            "bloom": self.bloom,
        }

    def to_dict(self) -> dict[str, Any]:
        return {
            "profile": self.profile,
            "mode": self.mode,
            "blend": self.blend,
            "weight": self.weight,
            "format": self.format,
            "quality": self.quality,
            "push_pull": self.push_pull,
            "grain_intensity": self.grain_intensity,
            "halation_intensity": self.halation_intensity,
            "saturation": self.saturation,
            "contrast": self.contrast,
            "bloom": self.bloom,
            "grain_size": self.grain_size,
        }

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> "FilmSettings":
        base = cls()
        for key in base.to_dict():
            if key in data:
                setattr(base, key, data[key])
        return base.validate()


def _clamp(v: float, lo: float, hi: float) -> float:
    try:
        f = float(v)
    except (TypeError, ValueError):
        f = lo
    return max(lo, min(hi, f))


@dataclass
class Exposure:
    path: Path
    fingerprint: str
    engine: dict[str, Any] = field(default_factory=dict)
    exif: dict[str, Any] = field(default_factory=dict)
    size: int = 0
    mtime_ns: int = 0
    rejected: bool = False
    status: str = "pending"          # pending | ready | error
    error: str = ""
    cache_path: str = ""
    thumb_path: str = ""

    @property
    def filename(self) -> str:
        return self.path.name

    @property
    def directory(self) -> str:
        return str(self.path.parent)

    @property
    def captured_display(self) -> str:
        text = str(self.exif.get("captured_at") or "")
        return text or "unknown time"

    @property
    def sort_time(self) -> float:
        text = str(self.exif.get("captured_at") or "")
        if text:
            try:
                from datetime import datetime
                return datetime.fromisoformat(text).timestamp()
            except ValueError:
                pass
        try:
            return self.path.stat().st_mtime
        except OSError:
            return 0.0

    def to_dict(self) -> dict[str, Any]:
        return {
            "path": str(self.path),
            "fingerprint": self.fingerprint,
            "engine": self.engine,
            "exif": self.exif,
            "size": self.size,
            "mtime_ns": self.mtime_ns,
            "rejected": self.rejected,
        }

    @classmethod
    def from_imported(cls, imported) -> "Exposure":
        return cls(
            path=imported.path,
            fingerprint=fingerprint(imported.path),
            engine=imported.engine,
            exif=imported.exif.to_dict(),
            size=imported.size,
            mtime_ns=imported.mtime_ns,
        )

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> "Exposure":
        return cls(
            path=Path(data["path"]),
            fingerprint=str(data.get("fingerprint", "")),
            engine=dict(data.get("engine") or {}),
            exif=dict(data.get("exif") or {}),
            size=int(data.get("size", 0)),
            mtime_ns=int(data.get("mtime_ns", 0)),
            rejected=bool(data.get("rejected", False)),
        )


@dataclass
class Project:
    settings: FilmSettings = field(default_factory=FilmSettings)
    exposures: list[Exposure] = field(default_factory=list)
    selected: str = ""
    name: str = "Untitled sequence"
    sidecar: Path = field(default_factory=lambda: paths.sessions_dir() / "session.json")

    # ---- exposure list ---------------------------------------------------
    def add(self, imported) -> Exposure:
        path = imported.path.resolve()
        for existing in self.exposures:
            if existing.path.resolve() == path:
                existing.engine = imported.engine
                existing.exif = imported.exif.to_dict()
                existing.size = imported.size
                existing.mtime_ns = imported.mtime_ns
                existing.fingerprint = fingerprint(path)
                return existing
        e = Exposure.from_imported(imported)
        self.exposures.append(e)
        self.sort()
        return e

    def sort(self) -> None:
        self.exposures.sort(key=lambda e: (e.sort_time, e.filename.lower()))

    def get(self, fp: str) -> Exposure | None:
        for e in self.exposures:
            if e.fingerprint == fp:
                return e
        return None

    def selected_exposure(self) -> Exposure | None:
        e = self.get(self.selected)
        if e is not None:
            return e
        accepted = self.accepted()
        return accepted[0] if accepted else (self.exposures[0] if self.exposures else None)

    def accepted(self) -> list[Exposure]:
        return [e for e in self.exposures if not e.rejected]

    def active(self) -> list[Exposure]:
        """Exposures that the current mode will develop."""
        if self.settings.mode == MODE_SINGLE:
            e = self.selected_exposure()
            return [e] if e and not e.rejected else []
        return self.accepted()

    def toggle_reject(self, fp: str | None = None) -> Exposure | None:
        e = self.get(fp or self.selected)
        if e is None:
            return None
        e.rejected = not e.rejected
        return e

    def seed(self) -> int:
        material = "|".join(
            [self.settings.profile, self.settings.blend, *[e.fingerprint for e in self.active()]]
        )
        return zlib.crc32(material.encode("utf-8")) & 0xFFFFFFFF

    @property
    def ready(self) -> bool:
        return bool(self.active()) and all(e.cache_path and Path(e.cache_path).is_file() for e in self.active())

    # ---- persistence -----------------------------------------------------
    def to_dict(self) -> dict[str, Any]:
        return {
            "version": 1,
            "name": self.name,
            "settings": self.settings.to_dict(),
            "selected": self.selected,
            "exposures": [e.to_dict() for e in self.exposures],
        }

    def save(self) -> None:
        self.sidecar.parent.mkdir(parents=True, exist_ok=True)
        tmp = self.sidecar.with_suffix(self.sidecar.suffix + ".tmp")
        tmp.write_text(json.dumps(self.to_dict(), indent=2) + "\n", encoding="utf-8")
        os.replace(tmp, self.sidecar)

    @classmethod
    def load(cls, sidecar: Path | None = None) -> "Project":
        path = sidecar or (paths.sessions_dir() / "session.json")
        if not path.is_file():
            return cls(sidecar=path)
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            return cls(sidecar=path)
        project = cls(
            settings=FilmSettings.from_dict(dict(data.get("settings") or {})),
            name=str(data.get("name") or "Untitled sequence"),
            selected=str(data.get("selected") or ""),
            sidecar=path,
        )
        for entry in data.get("exposures") or []:
            try:
                e = Exposure.from_dict(entry)
            except (KeyError, TypeError, ValueError):
                continue
            if not e.path.is_file():
                continue
            e.fingerprint = fingerprint(e.path)
            project.exposures.append(e)
        project.sort()
        if project.selected and project.get(project.selected) is None:
            project.selected = project.exposures[0].fingerprint if project.exposures else ""
        return project


def new_project(profile: FilmProfile) -> Project:
    p = Project(settings=FilmSettings.from_profile(profile))
    return p


def refresh_exif(exposure: Exposure) -> None:
    if not exposure.path.is_file():
        return
    info: ExifInfo = read_exif(exposure.path)
    exposure.exif = info.to_dict()
