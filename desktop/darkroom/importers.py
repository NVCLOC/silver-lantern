"""Importer interface: CR2 exposures and Silver Lantern SLN containers.

An SLN container (engine/experimental/sln) holds 2..64 byte-exact CR2
exposures with per-entry SHA-256. It is read in place: the container is never
written, and an entry is only extracted (checksum-verified, to a temporary
file) when the engine develops it.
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
    entry: int | None = None        # SLN entry number; None for a CR2 file
    name: str = ""                  # original file name of an SLN entry
    sha256: str = ""                # SLN entry payload checksum


class IncompleteContainerError(ValueError):
    """The container was not committed (torn write); it can be recovered."""

    def __init__(self, path: Path, recoverable: int):
        super().__init__(
            f"{path.name} is incomplete (interrupted write); {recoverable} exposure(s) can be recovered "
            "into a new container"
        )
        self.path = path
        self.recoverable = recoverable


class Importer(Protocol):
    id: str
    label: str
    extensions: tuple[str, ...]
    availability: Availability

    def probe(self, path: Path) -> ImportedExposure:
        ...

    def iter_exposures(self, path: Path) -> Iterable[ImportedExposure]:
        """Yield every exposure in a source file or container.

        A single CR2 yields one exposure. An SLN container yields several;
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
    """Silver Lantern SLN container: every entry becomes one exposure.

    The engine verifies the container (structure and every checksum) before
    anything is listed. EXIF is parsed in place from each embedded CR2."""

    id = "sln"
    label = "Silver Lantern SLN container"
    extensions = (".sln",)
    availability = Availability.yes()

    def __init__(self, bridge: engine_mod.Bridge):
        self.bridge = bridge

    def probe(self, path: Path) -> ImportedExposure:
        for imported in self.iter_exposures(path):
            return imported
        raise ValueError(f"{path.name} holds no exposures")

    def iter_exposures(self, path: Path) -> Iterable[ImportedExposure]:
        path = path.resolve()
        if not path.is_file():
            raise FileNotFoundError(str(path))
        info = self.bridge.sln_info(path)
        status = info.get("status")
        if status == "incomplete":
            raise IncompleteContainerError(path, int(info.get("recoverable", 0)))
        if status != "complete":
            raise ValueError(f"{path.name} is not a valid SLN container ({status})")
        stat = path.stat()
        out = []
        for e in info.get("entries", []):
            out.append(ImportedExposure(
                path=path,
                importer_id=self.id,
                exif=read_exif(path, base=int(e["offset"]), size=int(e["size"])),
                engine={"model": e.get("model", ""), "container": str(path)},
                size=int(e["size"]),
                mtime_ns=stat.st_mtime_ns,
                entry=int(e["index"]),
                name=str(e.get("name") or f"exposure-{int(e['index']) + 1}.CR2"),
                sha256=str(e.get("sha256", "")),
            ))
        return out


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
    return ImporterRegistry([Cr2Importer(bridge), SlnImporter(bridge)])


def expand_input_paths(paths: Iterable[str | Path], extensions: Iterable[str]) -> list[Path]:
    """Expand files and folders into candidate files.

    Arguments keep their order; each folder's files are added in sorted order.
    """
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
    for found in out:
        key = str(found)
        if key not in seen:
            seen.add(key)
            unique.append(found)
    return unique
