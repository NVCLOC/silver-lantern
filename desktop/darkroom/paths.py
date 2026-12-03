"""Filesystem locations for the desktop darkroom.

All generated state (session sidecar, preview caches, bridge build) lives
outside the repository by default and never beside the original CR2 files.
Originals are opened read-only.
"""

from __future__ import annotations

import hashlib
import os
import re
import shutil
import sys
import time
from pathlib import Path

APP_NAME = "SilverLanternDarkroom"


def repo_root() -> Path:
    return Path(__file__).resolve().parents[2]


def engine_dir() -> Path:
    return repo_root() / "engine"


def profiles_dir() -> Path:
    return engine_dir() / "profiles"


def desktop_dir() -> Path:
    return repo_root() / "desktop"


def build_dir() -> Path:
    override = os.environ.get("SL_DARKROOM_BUILD")
    return Path(override).resolve() if override else desktop_dir() / "build"


def bridge_path() -> Path:
    override = os.environ.get("SL_DARKROOM_BRIDGE")
    if override:
        return Path(override).resolve()
    name = "darkroom_bridge.exe" if sys.platform == "win32" else "darkroom_bridge"
    return build_dir() / name


def data_dir() -> Path:
    override = os.environ.get("SL_DARKROOM_HOME")
    if override:
        return Path(override).resolve()
    if sys.platform == "win32":
        base = os.environ.get("LOCALAPPDATA") or os.environ.get("APPDATA")
        root = Path(base) if base else Path.home() / "AppData" / "Local"
        return root / APP_NAME
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support" / APP_NAME
    base = os.environ.get("XDG_STATE_HOME")
    root = Path(base) if base else Path.home() / ".local" / "state"
    return root / "silver-lantern" / "darkroom"


def cache_dir() -> Path:
    return data_dir() / "cache"


def sessions_dir() -> Path:
    return data_dir() / "sessions"


def jobs_dir() -> Path:
    """Parent of resumable sequence-development job directories."""
    return data_dir() / "jobs"


def library_dir() -> Path:
    """User recipe and managed LUT library."""
    return data_dir() / "library"


def recipes_dir() -> Path:
    return library_dir() / "recipes"


def luts_dir() -> Path:
    return library_dir() / "luts"


def batch_dir() -> Path:
    """Persistent development-queue state (one JSON document)."""
    return data_dir() / "batch"


def batch_queue_path() -> Path:
    return batch_dir() / "queue.json"


def exports_dir() -> Path:
    """Default batch output folder; originals are never written beside."""
    return data_dir() / "exports"


def ensure_dirs() -> None:
    for d in (build_dir(), data_dir(), cache_dir(), sessions_dir(), jobs_dir(),
              library_dir(), recipes_dir(), luts_dir(), batch_dir(), exports_dir()):
        d.mkdir(parents=True, exist_ok=True)


def prune_jobs(max_age_days: float = 7.0) -> int:
    """Remove job directories and stray temporaries older than ``max_age_days``.

    A failed or cancelled job keeps its journal so it can resume; one that has
    not been resumed within the window is discarded."""
    root = jobs_dir()
    if not root.is_dir():
        return 0
    cutoff = time.time() - max_age_days * 86400.0
    removed = 0
    for child in root.iterdir():
        try:
            if child.stat().st_mtime >= cutoff:
                continue
            if child.is_dir():
                shutil.rmtree(child)
            else:
                child.unlink()
            removed += 1
        except OSError:
            continue
    return removed


def safe_stem(text: str, limit: int = 48) -> str:
    stem = re.sub(r"[^A-Za-z0-9._-]+", "-", text).strip("-._")
    return (stem or "darkroom")[:limit]


# v2: slice-correct CR2 frames with the active-area crop (v1 proxies were
# developed from the tiled decode, R-72) and the calibration identity.
CACHE_VERSION = "sl-cache-v2"


def cache_key(path: Path, entry: int | None = None, variant: str = "") -> str:
    """Stable cache name from an absolute path (and SLN entry), its current
    identity, the decode version and a calibration variant."""
    try:
        stat = path.stat()
        ident = f"{path.resolve()}:{stat.st_size}:{stat.st_mtime_ns}"
    except OSError:
        ident = str(path.resolve())
    if entry is not None:
        ident += f"#{entry}"
    ident += f"|{CACHE_VERSION}|{variant}"
    return hashlib.sha256(ident.encode("utf-8", "surrogatepass")).hexdigest()[:24]


def ppm_paths_for(path: Path, entry: int | None = None,
                  variant: str = "") -> tuple[Path, Path, Path]:
    key = cache_key(path, entry, variant)
    c = cache_dir()
    return c / f"{key}.cache.ppm", c / f"{key}.thumb.ppm", c / f"{key}.preview.ppm"
