"""Non-destructive darkroom session model and JSON sidecar persistence.

Settings and rejection flags live in a small JSON sidecar under the user data
directory. Original CR2 files and SLN containers are opened read-only and never
rewritten. A session holds CR2 files or the entries of one SLN container.
"""

from __future__ import annotations

import hashlib
import json
import math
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

# Camera output policy, mirroring engine/experimental/sequence/sl_seq_policy
# (tests compare this mirror with the bridge's `policy`). It governs the
# camera; the desktop is not bound by its eight-exposure limit.
CAMERA_MAX_EXPOSURES = 8
SLN_MIN_EXPOSURES = 2
SLN_MAX_EXPOSURES = 64
OUTPUT_CAMERA = "camera"            # camera-policy development (mirror only)
OUTPUT_SLN = "sln"                  # SLN container export
# Desktop policy: ordinary CR2 development takes 1..64 exposures (the module
# limit of registration, multi-frame fusion and SLN), with SLN export optional.
DESKTOP_MAX_EXPOSURES = SLN_MAX_EXPOSURES
OUTPUT_DEVELOP = "develop"          # desktop development of CR2 sources
OUTPUTS = (OUTPUT_DEVELOP, OUTPUT_SLN)
FUSIONS = ("blend", "denoise", "superres", "hdr")
FILM_ENGINES = ("advanced", "legacy")
LOOKS = ("neutral", "warm", "tungsten", "slide", "mono")
HDR_TONEMAPS = ("reinhard", "filmic", "linear")
SR_SCALES = ("native", "1.5x", "2x", "3x")
FORMATS = ("jpeg", "tiff", "tiff16", "dng")
HIGH_PRECISION_FORMATS = ("tiff16", "dng")
SOURCE_CR2 = "cr2"
SOURCE_SLN = "sln"


def allowed_outputs(n: int) -> tuple[str, ...]:
    out = []
    if 1 <= n <= CAMERA_MAX_EXPOSURES:
        out.append(OUTPUT_CAMERA)
    if SLN_MIN_EXPOSURES <= n <= SLN_MAX_EXPOSURES:
        out.append(OUTPUT_SLN)
    return tuple(out)


def required_output(n: int) -> str | None:
    """SLN export above the camera limit (while a container can hold it)."""
    return OUTPUT_SLN if CAMERA_MAX_EXPOSURES < n <= SLN_MAX_EXPOSURES else None


def desktop_outputs(n: int) -> tuple[str, ...]:
    """Outputs the desktop offers for n CR2 exposures (none is mandatory)."""
    out = []
    if 1 <= n <= DESKTOP_MAX_EXPOSURES:
        out.append(OUTPUT_DEVELOP)
    if SLN_MIN_EXPOSURES <= n <= SLN_MAX_EXPOSURES:
        out.append(OUTPUT_SLN)
    return tuple(out)


def entry_fingerprint(entry: int, sha256: str) -> str:
    """Content identity of an SLN entry: its verified payload checksum."""
    return f"sln:{entry}:{sha256[:24]}"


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
    film_engine: str = "advanced"   # advanced (sl_fx) | legacy (frozen engine film)
    look: str = "neutral"           # advanced film look preset
    # Advanced film controls. None means "use the .film profile value"; an
    # explicit number is a non-destructive override stored in the sidecar.
    toe: float | None = None
    shoulder: float | None = None
    pivot: float | None = None
    hue_shift: float | None = None
    grain_shadow_boost: float | None = None
    grain_highlight_falloff: float | None = None
    halation_threshold: float | None = None
    halation_red_shift: float | None = None
    bloom_radius: float | None = None
    bloom_threshold: float | None = None
    bloom_veil: float | None = None
    bloom_veil_radius: float | None = None
    bloom_veil_threshold: float | None = None
    shadow_strength: float | None = None
    highlight_strength: float | None = None
    shadow_tint_r: float | None = None
    shadow_tint_g: float | None = None
    shadow_tint_b: float | None = None
    highlight_tint_r: float | None = None
    highlight_tint_g: float | None = None
    highlight_tint_b: float | None = None
    output: str = OUTPUT_DEVELOP    # CR2 sessions: desktop development or SLN export
    fusion: str = "blend"           # blend | denoise | superres | hdr
    hdr_tonemap: str = "reinhard"
    hdr_exposure: float = 0.0       # EV gain before tone mapping
    hdr_white: float = 4.0          # linear white point for Reinhard/filmic
    hdr_deghost: bool = True
    exposures: str = ""             # optional comma-separated linear exposure override
    sr_scale: str = "native"
    ram_budget_mb: int = 512
    lut: str = ""                   # .cube/.sl3d graded on display sRGB, before the film stage
    calibration: str = ""           # tools/sensor_calibration profile.json

    @classmethod
    def from_profile(cls, profile: FilmProfile) -> "FilmSettings":
        v = profile.values

        def opt(key: str) -> float | None:
            value = v.get(key)
            return float(value) if isinstance(value, (int, float)) else None

        return cls(
            profile=profile.filename,
            push_pull=float(v.get("push_pull", 0.0)),
            grain_intensity=float(v.get("grain_intensity", 0.0)),
            halation_intensity=float(v.get("halation_intensity", 0.0)),
            saturation=float(v.get("saturation", 1.0)),
            contrast=float(v.get("contrast", 1.0)),
            bloom=float(v.get("bloom", 0.0)),
            grain_size=float(v.get("grain_size", 1.0)),
            toe=opt("toe"),
            shoulder=opt("shoulder"),
            pivot=opt("pivot"),
            hue_shift=opt("hue_shift"),
            grain_shadow_boost=opt("grain_shadow_boost"),
            grain_highlight_falloff=opt("grain_highlight_falloff"),
            halation_threshold=opt("halation_threshold"),
            halation_red_shift=opt("halation_red_shift"),
            bloom_radius=opt("bloom_radius"),
            bloom_threshold=opt("bloom_threshold"),
            bloom_veil=opt("bloom_veil"),
            bloom_veil_radius=opt("bloom_veil_radius"),
            bloom_veil_threshold=opt("bloom_veil_threshold"),
            shadow_strength=opt("shadow_strength"),
            highlight_strength=opt("highlight_strength"),
            shadow_tint_r=opt("shadow_tint_r"),
            shadow_tint_g=opt("shadow_tint_g"),
            shadow_tint_b=opt("shadow_tint_b"),
            highlight_tint_r=opt("highlight_tint_r"),
            highlight_tint_g=opt("highlight_tint_g"),
            highlight_tint_b=opt("highlight_tint_b"),
        )

    def validate(self) -> "FilmSettings":
        s = replace(self)
        s.mode = s.mode if s.mode in (MODE_SINGLE, MODE_SEQUENCE) else MODE_SEQUENCE
        s.blend = s.blend if s.blend in BLEND_MODES else "average"
        s.format = str(s.format).lower()
        if s.format not in FORMATS:
            s.format = "jpeg"
        if s.format in HIGH_PRECISION_FORMATS and s.fusion not in ("blend", "hdr"):
            # Denoise/super-resolution remain 8-bit; 16-bit output supports the
            # linear blend and the HDR reconstruction path.
            s.fusion = "blend"
        s.weight = _clamp(s.weight, 0.0, 1.0)
        s.quality = int(_clamp(s.quality, 1, 100))
        s.push_pull = _clamp(s.push_pull, -3.0, 3.0)
        s.grain_intensity = _clamp(s.grain_intensity, 0.0, 1.5)
        s.halation_intensity = _clamp(s.halation_intensity, 0.0, 1.5)
        s.saturation = _clamp(s.saturation, 0.25, 1.75)
        s.contrast = _clamp(s.contrast, 0.4, 1.6)
        s.bloom = _clamp(s.bloom, 0.0, 0.6)
        s.grain_size = _clamp(s.grain_size, 0.5, 2.5)
        s.film_engine = s.film_engine if s.film_engine in FILM_ENGINES else "advanced"
        s.look = s.look if s.look in LOOKS else "neutral"
        for key, lo, hi in (
            ("toe", 0.0, 1.0), ("shoulder", 0.0, 1.0), ("pivot", 0.02, 0.50),
            ("hue_shift", -1.0, 1.0),
            ("grain_shadow_boost", 0.0, 1.0), ("grain_highlight_falloff", 0.0, 1.0),
            ("halation_threshold", 0.0, 0.999), ("halation_red_shift", 0.0, 1.0),
            ("bloom_radius", 0.0, 32.0), ("bloom_threshold", 0.0, 0.999),
            ("bloom_veil", 0.0, 1.0), ("bloom_veil_radius", 0.0, 32.0),
            ("bloom_veil_threshold", 0.0, 0.999),
            ("shadow_strength", 0.0, 1.0), ("highlight_strength", 0.0, 1.0),
            ("shadow_tint_r", 0.5, 1.5), ("shadow_tint_g", 0.5, 1.5),
            ("shadow_tint_b", 0.5, 1.5),
            ("highlight_tint_r", 0.5, 1.5), ("highlight_tint_g", 0.5, 1.5),
            ("highlight_tint_b", 0.5, 1.5),
        ):
            value = getattr(s, key)
            setattr(s, key, None if value is None else _clamp(value, lo, hi))
        # Projects saved before the desktop policy stored "camera" for development.
        s.output = s.output if s.output in OUTPUTS else OUTPUT_DEVELOP
        s.fusion = s.fusion if s.fusion in FUSIONS else "blend"
        s.hdr_tonemap = s.hdr_tonemap if s.hdr_tonemap in HDR_TONEMAPS else "reinhard"
        s.hdr_exposure = _clamp(s.hdr_exposure, -6.0, 6.0)
        s.hdr_white = _clamp(s.hdr_white, 0.25, 64.0)
        s.hdr_deghost = bool(s.hdr_deghost)
        s.exposures = s.exposures.strip() if isinstance(s.exposures, str) else ""
        s.sr_scale = s.sr_scale if s.sr_scale in SR_SCALES else "native"
        s.ram_budget_mb = int(_clamp(s.ram_budget_mb, 64, 16384))
        s.lut = s.lut if isinstance(s.lut, str) else ""
        s.calibration = s.calibration if isinstance(s.calibration, str) else ""
        return s

    def overrides(self) -> dict[str, float]:
        out: dict[str, float] = {
            "push_pull": self.push_pull,
            "grain_intensity": self.grain_intensity,
            "grain_size": self.grain_size,
            "halation_intensity": self.halation_intensity,
            "saturation": self.saturation,
            "contrast": self.contrast,
            "bloom": self.bloom,
        }
        for key in (
            "toe", "shoulder", "pivot", "hue_shift",
            "grain_shadow_boost", "grain_highlight_falloff",
            "halation_threshold", "halation_red_shift",
            "bloom_radius", "bloom_threshold",
            "bloom_veil", "bloom_veil_radius", "bloom_veil_threshold",
            "shadow_strength", "highlight_strength",
            "shadow_tint_r", "shadow_tint_g", "shadow_tint_b",
            "highlight_tint_r", "highlight_tint_g", "highlight_tint_b",
        ):
            value = getattr(self, key)
            if value is not None:
                out[key] = float(value)
        return out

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
            "film_engine": self.film_engine,
            "look": self.look,
            "toe": self.toe,
            "shoulder": self.shoulder,
            "pivot": self.pivot,
            "hue_shift": self.hue_shift,
            "grain_shadow_boost": self.grain_shadow_boost,
            "grain_highlight_falloff": self.grain_highlight_falloff,
            "halation_threshold": self.halation_threshold,
            "halation_red_shift": self.halation_red_shift,
            "bloom_radius": self.bloom_radius,
            "bloom_threshold": self.bloom_threshold,
            "bloom_veil": self.bloom_veil,
            "bloom_veil_radius": self.bloom_veil_radius,
            "bloom_veil_threshold": self.bloom_veil_threshold,
            "shadow_strength": self.shadow_strength,
            "highlight_strength": self.highlight_strength,
            "shadow_tint_r": self.shadow_tint_r,
            "shadow_tint_g": self.shadow_tint_g,
            "shadow_tint_b": self.shadow_tint_b,
            "highlight_tint_r": self.highlight_tint_r,
            "highlight_tint_g": self.highlight_tint_g,
            "highlight_tint_b": self.highlight_tint_b,
            "output": self.output,
            "fusion": self.fusion,
            "hdr_tonemap": self.hdr_tonemap,
            "hdr_exposure": self.hdr_exposure,
            "hdr_white": self.hdr_white,
            "hdr_deghost": self.hdr_deghost,
            "exposures": self.exposures,
            "sr_scale": self.sr_scale,
            "ram_budget_mb": self.ram_budget_mb,
            "lut": self.lut,
            "calibration": self.calibration,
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
    if not math.isfinite(f):        # NaN would otherwise clamp to hi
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
    entry: int | None = None         # SLN entry number; None for a CR2 file
    name: str = ""                   # original file name of an SLN entry
    sha256: str = ""

    @property
    def key(self) -> str:
        """Unique within a session: the CR2 path, or container path#entry."""
        return str(self.path) if self.entry is None else f"{self.path}#{self.entry}"

    @property
    def source(self) -> str:
        return SOURCE_CR2 if self.entry is None else SOURCE_SLN

    @property
    def filename(self) -> str:
        return self.name or self.path.name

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
            "entry": self.entry,
            "name": self.name,
            "sha256": self.sha256,
        }

    @classmethod
    def from_imported(cls, imported) -> "Exposure":
        entry = getattr(imported, "entry", None)
        sha = getattr(imported, "sha256", "")
        return cls(
            path=imported.path,
            fingerprint=entry_fingerprint(entry, sha) if entry is not None else fingerprint(imported.path),
            engine=imported.engine,
            exif=imported.exif.to_dict(),
            size=imported.size,
            mtime_ns=imported.mtime_ns,
            entry=entry,
            name=getattr(imported, "name", ""),
            sha256=sha,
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
            entry=None if data.get("entry") is None else int(data["entry"]),
            name=str(data.get("name") or ""),
            sha256=str(data.get("sha256") or ""),
        )


@dataclass
class Project:
    settings: FilmSettings = field(default_factory=FilmSettings)
    exposures: list[Exposure] = field(default_factory=list)
    selected: str = ""
    name: str = "Untitled sequence"
    sidecar: Path = field(default_factory=lambda: paths.sessions_dir() / "session.json")

    # ---- exposure list ---------------------------------------------------
    @property
    def source_kind(self) -> str | None:
        return self.exposures[0].source if self.exposures else None

    @property
    def container(self) -> Path | None:
        return self.exposures[0].path if self.source_kind == SOURCE_SLN else None

    def add(self, imported) -> Exposure:
        e = Exposure.from_imported(imported)
        e.path = e.path.resolve()
        if self.exposures:
            if e.source != self.source_kind:
                raise ValueError("a session holds CR2 exposures or one SLN container, not both; "
                                 "start a new sequence")
            if e.source == SOURCE_SLN and e.path != self.container.resolve():
                raise ValueError("a session develops one SLN container; start a new sequence")
        for i, existing in enumerate(self.exposures):
            if existing.key == e.key:
                if existing.fingerprint == e.fingerprint:
                    e.rejected, e.status, e.cache_path, e.thumb_path = (
                        existing.rejected, existing.status, existing.cache_path, existing.thumb_path)
                self.exposures[i] = e
                return e
        self.exposures.append(e)
        self.sort()
        return e

    def effective_output(self) -> str | None:
        """The one output a CR2 session uses: desktop development (1..64) or SLN
        export (2..64). SLN sessions are developed on the desktop (None)."""
        if self.source_kind != SOURCE_CR2:
            return None
        allowed = desktop_outputs(len(self.active()))
        if self.settings.output in allowed:
            return self.settings.output
        return allowed[0] if allowed else None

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
        if self.settings.fusion != "blend":
            material += "|" + self.settings.fusion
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
            if e.entry is None:
                e.fingerprint = fingerprint(e.path)
            elif e.path.stat().st_mtime_ns != e.mtime_ns:
                # The container was replaced since import: its entries (and their
                # checksums) are no longer known; the container must be re-imported.
                continue
            project.exposures.append(e)
        project.sort()
        if project.selected and project.get(project.selected) is None:
            project.selected = project.exposures[0].fingerprint if project.exposures else ""
        return project


def new_project(profile: FilmProfile) -> Project:
    p = Project(settings=FilmSettings.from_profile(profile))
    return p


def refresh_exif(exposure: Exposure) -> None:
    # SLN entries are read in place at import (their offsets come from the
    # verified container index); only stand-alone CR2 files are re-read here.
    if exposure.entry is not None or not exposure.path.is_file():
        return
    info: ExifInfo = read_exif(exposure.path)
    exposure.exif = info.to_dict()
