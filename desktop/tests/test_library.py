from __future__ import annotations

import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from desktop.darkroom import paths
from desktop.darkroom.library import (
    LibraryError, LutLibrary, LutRef, Recipe, RecipeStore, RECIPE_SCHEMA,
)
from desktop.darkroom.model import FilmSettings
from desktop.darkroom.profiles import ProfileCatalog


class FakeBridge:
    def profile_info(self, path):
        return {"name": Path(path).stem.replace("_", " ").title(),
                "grain_intensity": 0.2, "grain_size": 1.1, "halation_intensity": 0.1,
                "saturation": 0.95, "contrast": 0.9, "bloom": 0.0, "push_pull": 0.0}


def _cube(path: Path, n: int = 2, title: str = "Test look") -> Path:
    lines = [f"TITLE \"{title}\"", f"LUT_3D_SIZE {n}",
             "# Input Color Space: sRGB", "# Output Color Space: sRGB"]
    for b in range(n):
        for g in range(n):
            for r in range(n):
                lines.append(f"{r / (n - 1):.6f} {g / (n - 1):.6f} {b / (n - 1):.6f}")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return path


class LibraryTests(unittest.TestCase):
    def setUp(self):
        self.td = tempfile.TemporaryDirectory()
        self.root = Path(self.td.name)
        self.catalog = ProfileCatalog(FakeBridge())
        self.luts = LutLibrary(self.root / "luts")
        self.store = RecipeStore(self.catalog, self.luts, root=self.root / "recipes")

    def tearDown(self):
        self.td.cleanup()

    def test_builtins_are_engine_recipes_and_user_recipes_are_separate(self):
        builtins = self.store.builtins()
        self.assertGreaterEqual(len(builtins), 10)
        self.assertTrue(all(r.source == "engine" for r in builtins))
        self.assertTrue(all(r.path is None for r in builtins))
        self.assertEqual(self.store.user_recipes(), [])

    def test_recipe_roundtrip_is_portable_and_preserves_calibration(self):
        settings = FilmSettings(profile="portra400.film", grain_intensity=0.31,
                                contrast=1.12, lut=str(_cube(self.root / "look.cube")))
        settings.calibration = str(self.root / "camera-profile.json")
        recipe = self.store.save("Fine grain", settings, description="Test",
                                 tags=("portrait", "test"))
        self.assertIsNotNone(recipe.path)
        self.assertTrue(recipe.path.is_file())
        self.assertEqual(recipe.lut.title, "Test look")
        self.assertEqual(len(self.luts.list()), 1)
        data = json.loads(recipe.path.read_text(encoding="utf-8"))
        self.assertEqual(data["schema"], RECIPE_SCHEMA)
        self.assertEqual(data["settings"]["lut"], "")
        self.assertEqual(data["settings"]["calibration"], "")
        self.assertEqual(data["lut"]["sha256"], self.luts.list()[0].sha256)
        current = FilmSettings(calibration=str(self.root / "camera-profile.json"))
        applied, warnings = self.store.apply(recipe, current)
        self.assertEqual(warnings, [])
        self.assertEqual(applied.grain_intensity, 0.31)
        self.assertEqual(applied.calibration, current.calibration)
        self.assertEqual(Path(applied.lut), self.luts.list()[0].path)

    def test_duplicate_names_get_a_suffix_without_replacing(self):
        first = self.store.save("Look", FilmSettings())
        second = self.store.save("Look", FilmSettings(contrast=1.2))
        self.assertNotEqual(first.path, second.path)
        self.assertEqual(second.name, "Look (2)")
        first_path = first.path
        updated = self.store.save("Look", FilmSettings(contrast=1.1), existing=first)
        self.assertEqual(updated.path, first_path)
        self.assertEqual(updated.name, "Look")
        self.assertEqual(len(self.store.user_recipes()), 2)

    def test_export_and_import_roundtrip_with_lut(self):
        settings = FilmSettings(profile="ektar100.film", saturation=1.2,
                                lut=str(_cube(self.root / "ektar.cube", title="Ektar")))
        recipe = self.store.save("Ektar look", settings)
        exported = self.store.export(recipe, self.root / "exported")
        self.assertTrue(exported.is_file())
        self.assertEqual(exported.suffix, ".json")

        other_root = self.root / "other"
        other = RecipeStore(ProfileCatalog(FakeBridge()), LutLibrary(other_root / "luts"),
                            root=other_root / "recipes")
        imported, warnings = other.import_file(exported)
        self.assertEqual(imported.name, "Ektar look")
        self.assertEqual(imported.lut.title, "Ektar")
        self.assertTrue(any("not in this library" in w for w in warnings))

        # The LUT is not copied by the recipe; importing it makes the recipe apply.
        other.luts.import_file(self.root / "ektar.cube")
        applied, warnings = other.apply(imported)
        self.assertEqual(warnings, [])
        self.assertTrue(Path(applied.lut).is_file())

    def test_missing_lut_warns_and_does_not_silently_apply_another(self):
        recipe = Recipe.from_dict({
            "schema": RECIPE_SCHEMA,
            "version": 1,
            "name": "Missing LUT",
            "settings": FilmSettings().to_dict(),
            "lut": {"name": "gone", "filename": "gone.cube", "sha256": "0" * 64},
        })
        applied, warnings = self.store.apply(recipe)
        self.assertEqual(applied.lut, "")
        self.assertTrue(warnings)

    def test_bad_recipe_and_bad_lut_are_refused(self):
        with self.assertRaises(LibraryError):
            Recipe.from_dict({"schema": "something-else", "name": "x"})
        bad = self.root / "bad.cube"
        bad.write_text("TITLE nope\n", encoding="utf-8")
        with self.assertRaises(LibraryError):
            self.luts.import_file(bad)
        wrong = self.root / "wrong.sl3d"
        wrong.write_bytes(b"SL3D\x02\x00\x00\x00" + b"\x00" * 3)
        with self.assertRaises(LibraryError):
            self.luts.import_file(wrong)

    def test_builtin_recipe_is_read_only(self):
        builtin = self.store.builtins()[0]
        with self.assertRaises(LibraryError):
            self.store.delete(builtin)
        with self.assertRaises(LibraryError):
            self.store.save("copy", FilmSettings(), existing=builtin)

    def test_lut_library_deduplicates_by_checksum(self):
        cube = _cube(self.root / "a.cube")
        first = self.luts.import_file(cube)
        second = self.luts.import_file(cube, name="another name")
        self.assertEqual(first.path, second.path)
        self.assertEqual(len(self.luts.list()), 1)
        self.assertTrue(second.sha256)

    def test_checksum_match_wins_over_a_stale_filename(self):
        # Regression (N-002): find() returned the first name match, so a recipe whose
        # recorded filename still matched an older LUT got a false checksum warning.
        old = self.luts.import_file(_cube(self.root / "a.cube", title="Old"))
        new = self.luts.import_file(_cube(self.root / "b.cube", title="New"))
        self.assertNotEqual(old.sha256, new.sha256)
        found = self.luts.find(new.sha256, "a.cube")
        self.assertEqual(found.path, new.path)
        resolved, warning = self.luts.resolve_ref(
            LutRef(name="New", filename="a.cube", sha256=new.sha256, title="New"))
        self.assertEqual(resolved, new.path)
        self.assertEqual(warning, "")

    def test_non_srgb_cube_declarations_are_refused_at_import(self):
        # Same rule as engine sl_cube.c: a declared input or output space must be sRGB.
        body = "LUT_3D_SIZE 2\n" + "\n".join("0 0 0" for _ in range(8)) + "\n"
        for header in ("# Input Color Space: Rec709", "# Output Color Space: linear",
                       "# Input Color Space: sRGBx"):
            bad = self.root / "non-srgb.cube"
            bad.write_text(f"{header}\n{body}", encoding="utf-8")
            with self.subTest(header=header), self.assertRaises(LibraryError):
                self.luts.import_file(bad)
        good = self.root / "srgb.cube"
        good.write_text(f"# Input Color Space: sRGB\n# Output Color Space: SRGB\n{body}",
                        encoding="utf-8")
        self.assertTrue(self.luts.import_file(good).sha256)

    def test_default_paths_are_outside_the_repository(self):
        # The platform default (no SL_DARKROOM_HOME), pointed at a temp base.
        env = {k: v for k, v in os.environ.items() if k != "SL_DARKROOM_HOME"}
        env.update(LOCALAPPDATA=str(self.root), XDG_STATE_HOME=str(self.root))
        with mock.patch.dict(os.environ, env, clear=True), \
                mock.patch.object(paths.Path, "home", return_value=self.root):
            self.assertIn(self.root, paths.data_dir().parents)
            for p in (paths.library_dir(), paths.batch_queue_path()):
                self.assertNotIn(paths.repo_root(), p.parents)
            self.assertIn(paths.data_dir(), paths.batch_queue_path().parents)


if __name__ == "__main__":
    unittest.main()


class CubeTitleTests(unittest.TestCase):
    def test_title_keyword_is_matched_whole(self):
        from desktop.darkroom.library import _cube_title
        with tempfile.TemporaryDirectory() as td:
            cube = Path(td) / "look.cube"
            cube.write_text('TITLES_ARE_NOT_TITLE x\nTITLE "Real name"\nLUT_3D_SIZE 2\n',
                            encoding="utf-8")
            self.assertEqual(_cube_title(cube), "Real name")
