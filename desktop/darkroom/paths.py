"""Filesystem locations for the desktop darkroom.

All generated state (session sidecar, preview caches, bridge build) lives
outside the repository by default and never beside the original CR2 files.
Originals are opened read-only.
"""

from __future__ import annotations

import hashlib
import os
import re
import sys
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


def ensure_dirs() -> None:
    for d in (build_dir(), data_dir(), cache_dir(), sessions_dir()):
        d.mkdir(parents=True, exist_ok=True)


def safe_stem(text: str, limit: int = 48) -> str:
    stem = re.sub(r"[^A-Za-z0-9._-]+", "-", text).strip("-._")
    return (stem or "darkroom")[:limit]


def cache_key(path: Path) -> str:
    """Stable cache name from an absolute path and its current identity."""
    try:
        stat = path.stat()
        ident = f"{path.resolve()}:{stat.st_size}:{stat.st_mtime_ns}"
    except OSError:
        ident = str(path.resolve())
    return hashlib.sha256(ident.encode("utf-8", "surrogatepass")).hexdigest()[:24]


def ppm_paths_for(path: Path) -> tuple[Path, Path, Path]:
    key = cache_key(path)
    c = cache_dir()
    return c / f"{key}.cache.ppm", c / f"{key}.thumb.ppm", c / f"{key}.preview.ppm"
