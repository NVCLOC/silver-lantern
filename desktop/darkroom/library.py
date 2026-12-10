"""Organised film-recipe and 3D-LUT library for the desktop darkroom.

A recipe is a named snapshot of the engine-backed film settings: the profile,
slider overrides, sequence/fusion/output choices and an optional managed LUT.
Recipes are ordinary JSON files under the user data directory and can be
exported or imported without touching any photograph, sidecar or SLN
container.

LUTs are copied into a managed library after a format check, identified by
SHA-256. The original file the user picked is never modified or removed.
Recipes refer to a library LUT by checksum, so an imported recipe can be
resolved on another machine once the LUT is in the library; a missing LUT
produces a warning and is not silently replaced.
"""

from __future__ import annotations

import hashlib
import json
import os
import re
from dataclasses import dataclass, field, replace
from datetime import datetime, timezone
from pathlib import Path
from typing import Iterable, Sequence

from . import paths
from .model import FilmSettings
from .profiles import FilmProfile, ProfileCatalog

RECIPE_SCHEMA = "silver-lantern/recipe"
RECIPE_VERSION = 1
LUT_EXTENSIONS = (".cube", ".sl3d")
MAX_LUT_BYTES = 16 * 1024 * 1024
LUT_MIN_SIZE = 2
LUT_MAX_SIZE = 65


class LibraryError(ValueError):
    """A recipe or LUT cannot be validated, imported or saved."""


def _now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _slug(text: str) -> str:
    slug = re.sub(r"[^A-Za-z0-9._-]+", "-", str(text or "")).strip("-._")
    return (slug or "recipe")[:64]


@dataclass(frozen=True)
class LutAsset:
    path: Path
    name: str
    filename: str
    sha256: str
    size: int
    title: str = ""

    @property
    def label(self) -> str:
        return self.title or Path(self.filename).stem

    @property
    def dimensions(self) -> str:
        return "3D LUT"


@dataclass(frozen=True)
class LutRef:
    name: str
    filename: str
    sha256: str
    size: int = 0
    title: str = ""

    @classmethod
    def from_asset(cls, asset: LutAsset) -> "LutRef":
        return cls(asset.name, asset.filename, asset.sha256, asset.size, asset.title)

    def to_dict(self) -> dict:
        return {
            "name": self.name,
            "filename": self.filename,
            "sha256": self.sha256,
            "size": self.size,
            "title": self.title,
        }

    @classmethod
    def from_dict(cls, data: dict) -> "LutRef":
        filename = str(data.get("filename") or data.get("name") or "")
        if not filename:
            raise LibraryError("a recipe LUT reference has no filename")
        return cls(
            name=str(data.get("name") or Path(filename).stem),
            filename=Path(filename).name,
            sha256=str(data.get("sha256") or ""),
            size=int(data.get("size") or 0),
            title=str(data.get("title") or ""),
        )


@dataclass
class Recipe:
    name: str
    settings: FilmSettings
    description: str = ""
    tags: tuple[str, ...] = ()
    lut: LutRef | None = None
    source: str = "user"                    # user | imported | engine
    path: Path | None = None
    created_at: str = field(default_factory=_now)
    modified_at: str = field(default_factory=_now)

    @property
    def key(self) -> str:
        return str(self.path) if self.path is not None else f"engine:{self.settings.profile}"

    @property
    def label(self) -> str:
        return self.name

    def to_dict(self) -> dict:
        settings = self.settings.to_dict()
        # Paths are machine-local; a recipe carries a managed LUT reference
        # and deliberately excludes the sensor calibration profile (a
        # property of the camera input, not of the look).
        settings["lut"] = ""
        settings["calibration"] = ""
        return {
            "schema": RECIPE_SCHEMA,
            "version": RECIPE_VERSION,
            "name": self.name,
            "description": self.description,
            "tags": list(self.tags),
            "created_at": self.created_at,
            "modified_at": self.modified_at,
            "settings": settings,
            "lut": self.lut.to_dict() if self.lut else None,
        }

    @classmethod
    def from_dict(cls, data: dict, *, source: str = "imported",
                  path: Path | None = None) -> "Recipe":
        if not isinstance(data, dict):
            raise LibraryError("a recipe must be a JSON object")
        schema = data.get("schema", RECIPE_SCHEMA)
        if schema != RECIPE_SCHEMA:
            raise LibraryError(f"not a Silver Lantern recipe (schema {schema!r})")
        try:
            version = int(data.get("version", RECIPE_VERSION))
        except (TypeError, ValueError):
            raise LibraryError("recipe version is not a number")
        if version != RECIPE_VERSION:
            raise LibraryError(f"recipe version {version} is not supported "
                               f"(this darkroom reads version {RECIPE_VERSION})")
        name = str(data.get("name") or "").strip()
        if not name:
            raise LibraryError("recipe has no name")
        if len(name) > 120:
            raise LibraryError("recipe name is too long")
        settings_data = data.get("settings")
        if not isinstance(settings_data, dict):
            raise LibraryError("recipe has no settings object")
        settings = FilmSettings.from_dict(settings_data)
        lut = None
        if data.get("lut"):
            if not isinstance(data["lut"], dict):
                raise LibraryError("recipe LUT reference is not an object")
            lut = LutRef.from_dict(data["lut"])
        tags = data.get("tags") or []
        if not isinstance(tags, list) or not all(isinstance(t, str) for t in tags):
            raise LibraryError("recipe tags must be a list of strings")
        return cls(
            name=name,
            settings=settings,
            description=str(data.get("description") or ""),
            tags=tuple(t.strip() for t in tags if t.strip()),
            lut=lut,
            source=source,
            path=path,
            created_at=str(data.get("created_at") or _now()),
            modified_at=str(data.get("modified_at") or _now()),
        )


class LutLibrary:
    """Managed LUT copies under the user data directory."""

    def __init__(self, root: Path | None = None):
        self.root = Path(root) if root else paths.luts_dir()
        self.root.mkdir(parents=True, exist_ok=True)

    # ---- inspection ------------------------------------------------------
    def list(self) -> list[LutAsset]:
        out: list[LutAsset] = []
        for path in sorted(self.root.iterdir()):
            if not path.is_file() or path.suffix.lower() not in LUT_EXTENSIONS:
                continue
            try:
                out.append(self._asset(path))
            except OSError:
                continue
        return out

    def find(self, sha256: str = "", filename: str = "") -> LutAsset | None:
        wanted_sha = str(sha256 or "").lower()
        wanted_name = Path(filename).name.casefold() if filename else ""
        assets = self.list()
        if wanted_sha:                      # a checksum match always wins over a stale name
            for asset in assets:
                if asset.sha256 == wanted_sha:
                    return asset
        if wanted_name:
            for asset in assets:
                if (asset.filename.casefold() == wanted_name
                        or Path(asset.filename).stem.casefold()
                        == Path(wanted_name).stem.casefold()):
                    return asset
        return None

    def contains(self, path: str | Path) -> bool:
        try:
            resolved = Path(path).resolve()
            return resolved.parent == self.root.resolve()
        except OSError:
            return False

    def _asset(self, path: Path) -> LutAsset:
        stat = path.stat()
        title = _cube_title(path) if path.suffix.lower() == ".cube" else ""
        return LutAsset(path=path, name=title or path.stem, filename=path.name,
                        sha256=_sha256(path), size=stat.st_size, title=title)

    # ---- mutation --------------------------------------------------------
    def import_file(self, source: str | Path, name: str = "") -> LutAsset:
        src = Path(source).expanduser()
        if not src.is_file():
            raise LibraryError(f"LUT file not found: {src}")
        suffix = src.suffix.lower()
        if suffix not in LUT_EXTENSIONS:
            raise LibraryError(f"{src.name} is not a .cube or .sl3d LUT")
        try:
            size = src.stat().st_size
        except OSError as exc:
            raise LibraryError(f"cannot read {src.name}: {exc}")
        if size <= 0 or size > MAX_LUT_BYTES:
            raise LibraryError(f"{src.name} is outside the supported LUT size "
                               f"(1 byte to {MAX_LUT_BYTES // (1 << 20)} MiB)")
        _validate_lut(src)
        digest = _sha256(src)
        for asset in self.list():
            if asset.sha256 == digest:
                return asset
        label = name.strip() or _cube_title(src) or src.stem
        base = _slug(label)
        target = self.root / f"{base}{suffix}"
        n = 2
        while target.exists():
            target = self.root / f"{base}-{n}{suffix}"
            n += 1
        tmp = target.with_name(target.name + ".part")
        try:
            with src.open("rb") as fh, tmp.open("wb") as out:
                for chunk in iter(lambda: fh.read(1 << 20), b""):
                    out.write(chunk)
            os.replace(tmp, target)
        except OSError as exc:
            try:
                tmp.unlink(missing_ok=True)
            except OSError:
                pass
            raise LibraryError(f"cannot copy the LUT into the library: {exc}")
        return self._asset(target)

    def remove(self, asset: LutAsset | str | Path) -> bool:
        path = asset.path if isinstance(asset, LutAsset) else Path(asset)
        try:
            resolved = path.resolve()
        except OSError:
            return False
        if resolved.parent != self.root.resolve() or not resolved.is_file():
            return False
        try:
            resolved.unlink()
            return True
        except OSError as exc:
            raise LibraryError(f"cannot remove {resolved.name}: {exc}")

    def resolve_ref(self, ref: LutRef | None) -> tuple[Path | None, str]:
        """Return ``(path, warning)`` for a recipe LUT reference."""
        if ref is None:
            return None, ""
        asset = self.find(ref.sha256, ref.filename)
        if asset is None:
            return None, (f"The recipe LUT {ref.title or ref.filename} is not in the library; "
                          "import it to apply the recipe's LUT.")
        if ref.sha256 and asset.sha256 != ref.sha256:
            return None, (f"The library file {asset.filename} does not match the recipe LUT "
                          f"checksum; re-import the original LUT.")
        return asset.path, ""


def _cube_title(path: Path) -> str:
    try:
        with path.open("r", encoding="utf-8-sig", errors="replace") as fh:
            for _ in range(20):
                line = fh.readline()
                if not line:
                    break
                stripped = line.strip()
                if stripped.upper().startswith("TITLE"):
                    return stripped[len("TITLE"):].strip().strip('"')[:120]
    except OSError:
        pass
    return ""


def _cube_colour_space_is_srgb(comment: str) -> bool:
    """The rule of engine/experimental/film/sl_cube.c (cube_space_ok), per comment line."""
    for key in ("Input Color Space:", "Output Color Space:"):
        at = comment.find(key)
        if at >= 0 and re.match(r"\s*sRGB(?![A-Za-z_-])", comment[at + len(key):],
                                re.IGNORECASE) is None:
            return False
    return True


def _validate_lut(path: Path) -> None:
    suffix = path.suffix.lower()
    size = path.stat().st_size
    if suffix == ".sl3d":
        try:
            with path.open("rb") as fh:
                head = fh.read(8)
        except OSError as exc:
            raise LibraryError(f"cannot read {path.name}: {exc}")
        if len(head) < 8 or head[:4] != b"SL3D":
            raise LibraryError(f"{path.name} is not a Silver Lantern .sl3d LUT")
        n = head[4] | (head[5] << 8)
        if not LUT_MIN_SIZE <= n <= LUT_MAX_SIZE:
            raise LibraryError(f"{path.name} declares {n}³ entries; the engine accepts "
                               f"{LUT_MIN_SIZE}..{LUT_MAX_SIZE}")
        expected = 8 + n * n * n * 3
        if size != expected:
            raise LibraryError(f"{path.name} is {size} bytes; a {n}³ .sl3d is {expected} bytes")
        return
    # .cube: the engine reads at most 16 MiB and requires LUT_3D_SIZE 2..65.
    try:
        text = path.read_text(encoding="utf-8-sig", errors="replace")
    except OSError as exc:
        raise LibraryError(f"cannot read {path.name}: {exc}")
    match = re.search(r"^\s*LUT_3D_SIZE\s+([0-9]+)\s*$", text, re.MULTILINE)
    if match is None:
        raise LibraryError(f"{path.name} has no LUT_3D_SIZE declaration")
    n = int(match.group(1))
    if not LUT_MIN_SIZE <= n <= LUT_MAX_SIZE:
        raise LibraryError(f"{path.name} declares LUT_3D_SIZE {n}; the engine accepts "
                           f"{LUT_MIN_SIZE}..{LUT_MAX_SIZE}")
    for line in text.splitlines():
        if line.lstrip().startswith("#") and not _cube_colour_space_is_srgb(line.lstrip()):
            raise LibraryError(f"{path.name} declares a colour space other than sRGB; Silver "
                               "Lantern applies LUTs to display sRGB only")
    data_lines = sum(1 for line in text.splitlines()
                     if line.strip() and not line.lstrip().startswith("#")
                     and not re.match(r"^\s*(TITLE|LUT_3D_SIZE|DOMAIN_MIN|DOMAIN_MAX)\b",
                                      line, re.IGNORECASE))
    if data_lines < n * n * n:
        raise LibraryError(f"{path.name} has {data_lines} LUT entries; {n}³ needs {n * n * n}")


class RecipeStore:
    """Engine built-ins plus user recipes, with portable JSON import/export."""

    def __init__(self, catalog: ProfileCatalog, lut_library: LutLibrary | None = None,
                 root: Path | None = None):
        self.catalog = catalog
        self.luts = lut_library or LutLibrary()
        self.root = Path(root) if root else paths.recipes_dir()
        self.root.mkdir(parents=True, exist_ok=True)
        self.warnings: list[str] = []

    # ---- reads -----------------------------------------------------------
    def builtins(self) -> list[Recipe]:
        out: list[Recipe] = []
        for filename in self.catalog.filenames():
            try:
                profile = self.catalog.get(filename)
            except Exception:
                continue
            out.append(self._builtin(profile))
        return out

    def _builtin(self, profile: FilmProfile) -> Recipe:
        return Recipe(
            name=profile.label,
            settings=FilmSettings.from_profile(profile),
            description="Built-in engine film profile (uncalibrated approximation).",
            tags=("engine", "built-in"),
            source="engine",
            created_at="",
            modified_at="",
        )

    def user_recipes(self) -> list[Recipe]:
        out: list[Recipe] = []
        self.warnings = []
        for path in sorted(self.root.glob("*.json")):
            try:
                data = json.loads(path.read_text(encoding="utf-8"))
                out.append(Recipe.from_dict(data, source="user", path=path))
            except (OSError, json.JSONDecodeError, LibraryError) as exc:
                self.warnings.append(f"{path.name}: {exc}")
        out.sort(key=lambda r: (r.name.casefold(), r.name))
        return out

    def all(self) -> list[Recipe]:
        return self.builtins() + self.user_recipes()

    def get(self, key: str) -> Recipe | None:
        for recipe in self.all():
            if recipe.key == key:
                return recipe
        return None

    def find_name(self, name: str) -> Recipe | None:
        wanted = str(name or "").strip().casefold()
        for recipe in self.all():
            if recipe.name.casefold() == wanted:
                return recipe
        return None

    # ---- writes ----------------------------------------------------------
    def save(self, name: str, settings: FilmSettings, *, description: str = "",
             tags: Sequence[str] = (), existing: Recipe | None = None) -> Recipe:
        clean_name = str(name or "").strip()
        if not clean_name:
            raise LibraryError("the recipe needs a name")
        if len(clean_name) > 120:
            raise LibraryError("the recipe name is too long")
        # Copy a managed LUT into the library and record its checksum. An
        # external LUT is imported once; the session keeps its own path.
        lut_ref = None
        if settings.lut:
            try:
                asset = self.luts.import_file(settings.lut)
                lut_ref = LutRef.from_asset(asset)
            except LibraryError as exc:
                raise LibraryError(f"the recipe LUT cannot be stored: {exc}")
        now = _now()
        if existing is not None and existing.source == "engine":
            raise LibraryError("built-in engine recipes are read-only; use Save current as recipe")
        if existing is not None and existing.path is not None:
            clean_name = self._unique_name(clean_name, ignore=existing.path)
            recipe = Recipe(
                name=clean_name, settings=settings.validate(),
                description=description, tags=tuple(tags), lut=lut_ref,
                source="user", path=existing.path,
                created_at=existing.created_at or now, modified_at=now,
            )
        else:
            clean_name = self._unique_name(clean_name)
            slug = _slug(clean_name)
            path = self.root / f"{slug}.json"
            n = 2
            while path.exists():
                path = self.root / f"{slug}-{n}.json"
                n += 1
            recipe = Recipe(
                name=clean_name, settings=settings.validate(),
                description=description, tags=tuple(tags), lut=lut_ref,
                source="user", path=path, created_at=now, modified_at=now,
            )
        self._write(recipe.path, recipe.to_dict())
        return recipe

    def _unique_name(self, name: str, ignore: Path | None = None) -> str:
        names = {r.name.casefold() for r in self.user_recipes()
                 if r.path is None or ignore is None or r.path != ignore}
        candidate = name
        n = 2
        while candidate.casefold() in names:
            candidate = f"{name} ({n})"
            n += 1
        return candidate

    def _write(self, path: Path, data: dict) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        tmp = path.with_name(path.name + ".tmp")
        try:
            tmp.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n",
                           encoding="utf-8")
            os.replace(tmp, path)
        except OSError as exc:
            try:
                tmp.unlink(missing_ok=True)
            except OSError:
                pass
            raise LibraryError(f"cannot write the recipe: {exc}")

    def delete(self, recipe: Recipe) -> bool:
        if recipe.source == "engine" or recipe.path is None:
            raise LibraryError("built-in engine recipes cannot be deleted")
        try:
            resolved = recipe.path.resolve()
        except OSError:
            return False
        if resolved.parent != self.root.resolve():
            raise LibraryError("refusing to delete a file outside the recipe library")
        try:
            resolved.unlink()
            return True
        except OSError as exc:
            raise LibraryError(f"cannot delete {resolved.name}: {exc}")

    # ---- portability -----------------------------------------------------
    def export(self, recipe: Recipe, destination: str | Path) -> Path:
        out = Path(destination).expanduser()
        if out.suffix.lower() != ".json":
            out = out.with_suffix(".json")
        try:
            out.parent.mkdir(parents=True, exist_ok=True)
        except OSError as exc:
            raise LibraryError(f"cannot create the export folder: {exc}")
        tmp = out.with_name(out.name + ".tmp")
        try:
            tmp.write_text(json.dumps(recipe.to_dict(), indent=2, ensure_ascii=False) + "\n",
                           encoding="utf-8")
            os.replace(tmp, out)
        except OSError as exc:
            try:
                tmp.unlink(missing_ok=True)
            except OSError:
                pass
            raise LibraryError(f"cannot export the recipe: {exc}")
        return out

    def import_file(self, source: str | Path) -> tuple[Recipe, list[str]]:
        src = Path(source).expanduser()
        if not src.is_file():
            raise LibraryError(f"recipe file not found: {src}")
        try:
            data = json.loads(src.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as exc:
            raise LibraryError(f"cannot read {src.name}: {exc}")
        recipe = Recipe.from_dict(data, source="imported")
        warnings: list[str] = []
        if recipe.lut is not None:
            asset = self.luts.find(recipe.lut.sha256, recipe.lut.filename)
            if asset is None:
                warnings.append(
                    f"{recipe.name} refers to the LUT {recipe.lut.title or recipe.lut.filename}, "
                    "which is not in this library. The recipe imports without applying it; "
                    "import the LUT to complete the look.")
            elif recipe.lut.sha256 and asset.sha256 != recipe.lut.sha256:
                warnings.append(
                    f"The library file {asset.filename} does not match the recipe's LUT "
                    "checksum; import the original LUT file.")
        saved = self.save(recipe.name, recipe.settings, description=recipe.description,
                          tags=recipe.tags)
        # ``save`` imports the LUT only if settings.lut was external; keep the
        # imported recipe's descriptor so a missing LUT is still recorded.
        if recipe.lut is not None and saved.lut is None:
            saved.lut = recipe.lut
            self._write(saved.path, saved.to_dict())
        return saved, warnings

    def apply(self, recipe: Recipe, current: FilmSettings | None = None) -> tuple[FilmSettings, list[str]]:
        """Settings for the session, resolving the managed LUT.

        The sensor calibration is a property of the camera input, not of the
        look, so the current session's calibration is preserved.
        """
        warnings: list[str] = []
        settings = FilmSettings.from_dict(replace(recipe.settings).to_dict())
        settings.calibration = (current.calibration if current is not None else "")
        if recipe.lut is not None:
            path, warning = self.luts.resolve_ref(recipe.lut)
            if path is None:
                settings.lut = ""
                if warning:
                    warnings.append(warning)
            else:
                settings.lut = str(path)
        else:
            settings.lut = ""
        return settings.validate(), warnings


def recipe_summary(recipe: Recipe) -> str:
    bits = [recipe.settings.profile]
    if recipe.settings.fusion != "blend":
        bits.append(recipe.settings.fusion)
    if recipe.lut is not None:
        bits.append("LUT")
    return " · ".join(bits)


def recipe_ids(recipes: Iterable[Recipe]) -> list[str]:
    return [r.key for r in recipes]
