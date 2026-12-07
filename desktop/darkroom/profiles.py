"""Film profile catalog for the desktop UI.

Profiles are the engine's existing ``.film`` files. The catalog asks the
bridge for the engine's effective profile values so the desktop sliders start
from the same numbers the renderer will use.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

from . import engine as engine_mod
from . import paths

NEUTRAL_VALUES: dict[str, float] = {
    "push_pull": 0.0,
    "grain_intensity": 0.0,
    "grain_size": 1.0,
    "halation_intensity": 0.0,
    "saturation": 1.0,
    "contrast": 1.0,
    "bloom": 0.0,
}


@dataclass(frozen=True)
class FilmProfile:
    path: Path
    filename: str
    name: str
    values: dict[str, float]

    @property
    def label(self) -> str:
        return f"{self.name}  ({self.filename})"


class ProfileCatalog:
    def __init__(self, bridge: engine_mod.Bridge):
        self.bridge = bridge
        self._cache: dict[str, FilmProfile] = {}
        self._files = sorted(paths.profiles_dir().glob("*.film"))

    def filenames(self) -> list[str]:
        return [p.name for p in self._files]

    def get(self, filename: str) -> FilmProfile:
        if filename in self._cache:
            return self._cache[filename]
        path = paths.profiles_dir() / filename
        if not path.is_file():
            raise FileNotFoundError(f"film profile not found: {filename}")
        values = dict(NEUTRAL_VALUES)
        name = path.stem.replace("_", " ").title()
        try:
            info = self.bridge.profile_info(path)
            name = str(info.get("name") or name)
            for key in NEUTRAL_VALUES:
                if key in info and isinstance(info[key], (int, float)):
                    values[key] = float(info[key])
        except engine_mod.EngineError:
            # The engine remains authoritative at render time. A failed probe
            # only means the UI cannot prefill values; it does not fake them.
            pass
        profile = FilmProfile(path=path, filename=filename, name=name, values=values)
        self._cache[filename] = profile
        return profile

    def first(self) -> FilmProfile:
        if not self._files:
            raise FileNotFoundError("no .film profiles found under engine/profiles")
        preferred = "portra400.film"
        filename = preferred if (paths.profiles_dir() / preferred).exists() else self._files[0].name
        return self.get(filename)
