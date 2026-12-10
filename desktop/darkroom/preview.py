"""Preview proxy identity, cached registration and output naming.

Registration is a property of the cached proxy pixels, the reference frame and
the estimator's working bound, not of the film recipe. Keeping the key here
means a film slider change reuses transforms while a regenerated proxy
invalidates them. The native bridge validates the cache again against the
proxy content it actually reads.
"""

from __future__ import annotations

import hashlib
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable

REGISTRATION_MAX_DIM = 640
REGISTRATION_VERSION = "sl-preview-reg-v1"


def _proxy_identity(path: Path) -> str:
    try:
        stat = path.stat()
        return f"{path.resolve()}|{stat.st_size}|{stat.st_mtime_ns}"
    except OSError:
        return f"{path.resolve()}|missing"


def registration_key(proxies: Iterable[Path], reference: int,
                     max_dim: int = REGISTRATION_MAX_DIM) -> str:
    h = hashlib.sha256()   # sha256 here and sha1 below name existing cache files: keep both
    h.update(REGISTRATION_VERSION.encode("utf-8"))
    h.update(b"\0")
    h.update(f"{int(reference)}\0{int(max_dim)}\0".encode("utf-8"))
    for path in proxies:
        h.update(_proxy_identity(Path(path)).encode("utf-8", "surrogatepass"))
        h.update(b"\0")
    return h.hexdigest()[:32]


def registration_cache_path(cache_dir: Path, proxies: Iterable[Path], reference: int,
                            max_dim: int = REGISTRATION_MAX_DIM) -> Path:
    return Path(cache_dir) / f"reg-{registration_key(proxies, reference, max_dim)}.txt"


@dataclass(frozen=True)
class PreviewFiles:
    after: Path
    before: Path
    mask: Path


def preview_files(cache_dir: Path, seed: int, mode: str,
                  inspect: str | None = None) -> PreviewFiles:
    """Stable PPM names for the current recipe or a single-exposure inspection."""
    if inspect:
        # Fingerprints contain ':' (size:mtime:path-hash), which is illegal in
        # a Windows file name; hash it into a safe stem.
        ident = hashlib.sha1(inspect.encode("utf-8", "surrogatepass")).hexdigest()[:16]
        stem = f"inspect-{ident}"
    else:
        stem = f"preview-{seed:08x}-{mode}"
    return PreviewFiles(
        after=Path(cache_dir) / f"{stem}.ppm",
        before=Path(cache_dir) / f"{stem}-before.ppm",
        mask=Path(cache_dir) / f"{stem}-mask.ppm",
    )
