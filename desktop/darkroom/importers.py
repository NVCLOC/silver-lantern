"""Importer interface and the implemented CR2 importer.

The upcoming SLN container gets a first-class importer contract here. It is
registered as unavailable: callers can discover it, describe it and refuse it
cleanly, but no code path pretends to read a container that does not exist yet.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable, Protocol, Sequence

from .capabilities import Availability, UnavailableError
from .exif import ExifInfo, read_exif
from . import engine as engine_mod


@dataclass
class ImportedExposure:
    path: Path
    importer_id: str
    exif: ExifInfo
    engine: dict = field(default_factory=dict)
    size: int = 0
    mtime_ns: int = 0


class Importer(Protocol):
    id: str
    label: str
    extensions: tuple[str, ...]
    availability: Availability

    def probe(self, path: Path) -> ImportedExposure:
        ...

    def iter_exposures(self, path: Path) -> Iterable[ImportedExposure]:
        """Yield every exposure in a source file or container.

        A single CR2 yields one exposure. A future SLN container may yield many;
        callers must treat each yielded exposure as read-only.
        """
        ...


class Cr2Importer:
    id = "cr2"
    label = "Canon CR2 exposure"
    extensions = (".cr2",)
    availability = Availability.yes()

    def __init__(self, bridge: engine_mod.Bridge):
        self.bridge = bridge

    def probe(self, path: Path) -> ImportedExposure:
        path = path.resolve()
        if not path.is_file():
            raise FileNotFoundError(str(path))
        if path.suffix.lower() not in self.extensions:
            raise ValueError(f"not a CR2 file: {path.name}")
        meta = self.bridge.probe(path)
        if not meta.get("valid"):
            raise ValueError(f"engine rejected CR2: {path.name}")
        stat = path.stat()
        return ImportedExposure(
            path=path,
            importer_id=self.id,
            engine=meta,
            exif=read_exif(path),
            size=stat.st_size,
            mtime_ns=stat.st_mtime_ns,
        )

    def iter_exposures(self, path: Path) -> Iterable[ImportedExposure]:
        yield self.probe(path)


class SlnImporter:
    """Reserved interface for the upcoming SLN container.

    A future implementation must supply random-access reads of embedded
    exposures without copying or rewriting the source container. Until that
    format is specified, this class stays unavailable and every operation
    fails loudly.
    """

    id = "sln"
    label = "Silver Lantern SLN container (reserved)"
    extensions = (".sln",)
    availability = Availability.no(
        "SLN container importer is reserved; the container format is not implemented in this build."
    )

    def probe(self, path: Path) -> ImportedExposure:
        raise UnavailableError(self.availability.reason)

    def iter_exposures(self, path: Path) -> Iterable[ImportedExposure]:
        raise UnavailableError(self.availability.reason)


class ImporterRegistry:
    def __init__(self, importers: Sequence[Importer] | None = None):
        self._importers: list[Importer] = list(importers or [])

    def register(self, importer: Importer) -> None:
        self._importers.append(importer)

    @property
    def importers(self) -> tuple[Importer, ...]:
        return tuple(self._importers)

    def for_path(self, path: Path) -> Importer | None:
        suffix = path.suffix.lower()
        for importer in self._importers:
            if suffix in importer.extensions:
                return importer
        return None

    def available(self) -> tuple[Importer, ...]:
        return tuple(i for i in self._importers if i.availability.available)

    def iter_exposures(self, path: Path) -> Iterable[ImportedExposure]:
        importer = self.for_path(path)
        if importer is None:
            raise ValueError(f"no importer for {path.suffix or path.name}")
        if not importer.availability.available:
            raise UnavailableError(importer.availability.reason)
        return importer.iter_exposures(path)

    def describe(self) -> list[dict]:
        return [
            {
                "id": i.id,
                "label": i.label,
                "extensions": list(i.extensions),
                "available": i.availability.available,
                "reason": i.availability.reason,
            }
            for i in self._importers
        ]


def default_registry(bridge: engine_mod.Bridge) -> ImporterRegistry:
    return ImporterRegistry([Cr2Importer(bridge), SlnImporter()])


def expand_input_paths(paths: Iterable[str | Path], extensions: Iterable[str]) -> list[Path]:
    """Expand files and folders into candidate files, sorted deterministically."""
    wanted = {e.lower() for e in extensions}
    out: list[Path] = []
    for item in paths:
        p = Path(item).expanduser()
        if p.is_dir():
            for child in sorted(p.rglob("*")):
                if child.is_file() and child.suffix.lower() in wanted:
                    out.append(child.resolve())
        elif p.is_file() and p.suffix.lower() in wanted:
            out.append(p.resolve())
    # Stable de-duplication by resolved path.
    seen: set[str] = set()
    unique: list[Path] = []
    for p in out:
        key = str(p)
        if key not in seen:
            seen.add(key)
            unique.append(p)
    return unique
