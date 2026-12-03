"""Deterministic, user-controlled output names for batch development.

The pattern is a plain filename stem, never a path: the batch job owns its
output folder. Tokens are substituted, each component is sanitised for the
host filesystem, the extension is appended, and collisions are resolved
without replacing an existing file unless the caller explicitly asked for
that. No third-party dependencies.
"""

from __future__ import annotations

import os
import re
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path
from typing import Iterable, Mapping

DEFAULT_PATTERN = "{name}_{recipe}"

#: ``token -> short explanation``. The UI builds its help text from this.
TOKENS: dict[str, str] = {
    "name": "first source file name (no extension)",
    "sequence": "session name",
    "recipe": "recipe name",
    "profile": "engine .film profile stem",
    "format": "output extension (jpg, tif, dng)",
    "date": "capture date (YYYYMMDD), or today",
    "time": "capture time (HHMMSS), or now",
    "index": "job number in the batch (001…)",
    "total": "number of jobs in the batch (001…)",
    "frames": "exposure count in this job",
    "fusion": "blend, denoise or superres",
    "camera": "camera model",
    "iso": "ISO of the first exposure",
}

_TOKEN_RE = re.compile(r"\{([A-Za-z_][A-Za-z0-9_]*)\}")
_ILLEGAL = re.compile(r'[<>:"/\\|?*\x00-\x1f]')
_RESERVED = {
    "CON", "PRN", "AUX", "NUL",
    *(f"COM{i}" for i in range(1, 10)),
    *(f"LPT{i}" for i in range(1, 10)),
}


class NamingError(ValueError):
    """The pattern cannot produce a safe, unique output name."""


@dataclass(frozen=True)
class NamingContext:
    """Values available to a naming pattern for one development job."""

    name: str = "sequence"
    sequence: str = ""
    recipe: str = "recipe"
    profile: str = ""
    format: str = "jpg"
    date: str = ""
    time: str = ""
    index: int = 1
    total: int = 1
    frames: int = 1
    fusion: str = "blend"
    camera: str = ""
    iso: str = ""

    @classmethod
    def from_values(
        cls,
        *,
        name: str,
        recipe: str,
        format: str,
        sequence: str = "",
        profile: str = "",
        captured_at: str = "",
        index: int = 1,
        total: int = 1,
        frames: int = 1,
        fusion: str = "blend",
        camera: str = "",
        iso: object = "",
    ) -> "NamingContext":
        date, clock = _date_parts(captured_at)
        return cls(
            name=str(name or "sequence"),
            sequence=str(sequence or ""),
            recipe=str(recipe or "recipe"),
            profile=str(profile or ""),
            format=str(format or "jpg"),
            date=date,
            time=clock,
            index=max(1, int(index)),
            total=max(1, int(total)),
            frames=max(0, int(frames)),
            fusion=str(fusion or "blend"),
            camera=str(camera or ""),
            iso="" if iso in (None, "") else str(iso),
        )

    def tokens(self) -> dict[str, str]:
        return {
            "name": self.name,
            "sequence": self.sequence,
            "recipe": self.recipe,
            "profile": self.profile,
            "format": self.format,
            "date": self.date,
            "time": self.time,
            "index": f"{self.index:03d}",
            "total": f"{self.total:03d}",
            "frames": str(self.frames),
            "fusion": self.fusion,
            "camera": self.camera,
            "iso": self.iso,
        }


def _date_parts(text: str) -> tuple[str, str]:
    text = str(text or "").strip()
    if len(text) >= 19:
        digits = re.sub(r"[^0-9]", "", text[:19])
        if len(digits) >= 14:
            return digits[:8], digits[8:14]
    now = datetime.now()
    return now.strftime("%Y%m%d"), now.strftime("%H%M%S")


def unknown_tokens(pattern: str) -> list[str]:
    """Tokens in ``pattern`` that the naming engine does not know."""
    masked = pattern.replace("{{", "\x00").replace("}}", "\x01")
    return sorted({m.group(1) for m in _TOKEN_RE.finditer(masked)
                   if m.group(1) not in TOKENS})


def validate_pattern(pattern: str) -> str:
    """Validate a filename-stem pattern and return it stripped.

    A path separator is refused because the output folder is a separate
    job setting; silently flattening ``a/b`` would hide a mistake.
    """
    text = str(pattern or "").strip()
    if not text:
        raise NamingError("the output name pattern is empty")
    if "/" in text or "\\" in text:
        raise NamingError("the output name pattern cannot contain path separators; "
                          "choose the output folder separately")
    unknown = unknown_tokens(text)
    if unknown:
        raise NamingError("unknown naming token(s): " + ", ".join("{%s}" % t for t in unknown)
                          + ". Known tokens: " + ", ".join("{%s}" % t for t in TOKENS))
    return text


def safe_component(text: str, limit: int = 96) -> str:
    """One safe filename component (no extension logic)."""
    cleaned = _ILLEGAL.sub("-", str(text or ""))
    cleaned = re.sub(r"\s+", "-", cleaned)
    cleaned = re.sub(r"-{2,}", "-", cleaned).strip(" .-")
    if not cleaned:
        cleaned = "untitled"
    if cleaned.upper() in _RESERVED:
        cleaned += "_"
    return cleaned[:limit].rstrip(" .") or "untitled"


def extension_for_format(fmt: str) -> str:
    return {"jpeg": "jpg", "jpg": "jpg", "tiff": "tif", "tif": "tif",
            "tiff16": "tif", "dng": "dng"}.get(str(fmt).lower(), "jpg")


def render_name(pattern: str, context: NamingContext) -> str:
    """Render the safe filename stem (no extension) for ``context``."""
    text = validate_pattern(pattern)
    masked = text.replace("{{", "\x00").replace("}}", "\x01")
    values = context.tokens()
    rendered = _TOKEN_RE.sub(lambda m: values.get(m.group(1), m.group(0)), masked)
    rendered = rendered.replace("\x00", "{").replace("\x01", "}")
    stem = safe_component(rendered, 140)
    return stem or "darkroom"


def render_filename(pattern: str, context: NamingContext) -> str:
    """Render a full file name including the format extension exactly once."""
    stem = render_name(pattern, context)
    ext = extension_for_format(context.format)
    # ``{format}`` may already be the tail; do not double the extension.
    if not stem.lower().endswith("." + ext):
        stem += "." + ext
    return stem


def _same_path(a: Path, b: Path) -> bool:
    if os.name == "nt":
        return str(a).casefold() == str(b).casefold()
    return str(a) == str(b)


def unique_path(path: Path, taken: Iterable[Path | str] = (), overwrite: bool = False) -> Path:
    """Return ``path`` if free, else ``-2``, ``-3``… appended to its stem.

    With ``overwrite`` the requested path is returned unchanged. The caller
    must tell the bridge to replace it; the bridge stages to ``.part`` first.
    """
    requested = Path(path)
    if overwrite:
        return requested
    taken_set = {Path(p) for p in taken}
    candidate = requested
    n = 2
    while candidate.exists() or any(_same_path(candidate, p) for p in taken_set):
        candidate = requested.with_name(f"{requested.stem}-{n}{requested.suffix}")
        n += 1
        if n > 9999:
            raise NamingError(f"cannot find a free output name for {requested.name}")
    return candidate


def preview(pattern: str, context: NamingContext) -> str:
    """UI preview; returns the rendered file name or raises NamingError."""
    return render_filename(pattern, context)


def token_help() -> str:
    return "\n".join(f"{{{name}}}  {text}" for name, text in TOKENS.items())


def tokens_mapping() -> Mapping[str, str]:
    return dict(TOKENS)
