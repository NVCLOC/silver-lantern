from __future__ import annotations

import os
import tempfile
import unittest
from pathlib import Path

from desktop.darkroom import batch, paths
from desktop.darkroom.model import Exposure, FilmSettings, MODE_SEQUENCE


class FakeBridge:
    def profile_info(self, path):
        return {"name": Path(path).stem.replace("_", " ").title(),
                "grain_intensity": 0.2, "grain_size": 1.1, "halation_intensity": 0.1,
                "saturation": 0.95, "contrast": 0.9, "bloom": 0.0, "push_pull": 0.0}

    def develop_args(self, raws, out, fmt, quality, profile, blend, weight, seed,
                     preview_out, preview_w=1200, preview_h=900, overrides=None, **kw):
        args = ["develop", "--out", str(out), "--format", str(fmt)]
        args += ["--", *[str(r) for r in raws]]
        return args

    def develop16_args(self, raws, out, fmt, blend, weight, **kw):
        return ["develop16", "--out", str(out), "--", *[str(r) for r in raws]]


class WorkflowUiTests(unittest.TestCase):
    def setUp(self):
        self.td = tempfile.TemporaryDirectory()
        self.home = Path(self.td.name) / "home"
        self.media = Path(self.td.name) / "media"
        self.media.mkdir()
        self.old_home = os.environ.get("SL_DARKROOM_HOME")
        self.old_build = os.environ.get("SL_DARKROOM_BUILD")
        os.environ["SL_DARKROOM_HOME"] = str(self.home)
        os.environ["SL_DARKROOM_BUILD"] = str(Path(self.td.name) / "build")
        paths.ensure_dirs()
        try:
            from desktop.darkroom.app import _create_root
            from desktop.darkroom.ui import DarkroomApp
            self.root, dnd = _create_root()
            self.app = DarkroomApp(self.root, FakeBridge(), dnd)
            self.root.update_idletasks()
        except Exception as exc:
            self.tearDown()
            self.skipTest(f"no Tk display: {exc}")

    def tearDown(self):
        try:
            self.app.close()
        except Exception:
            pass
        if self.old_home is None:
            os.environ.pop("SL_DARKROOM_HOME", None)
        else:
            os.environ["SL_DARKROOM_HOME"] = self.old_home
        if self.old_build is None:
            os.environ.pop("SL_DARKROOM_BUILD", None)
        else:
            os.environ["SL_DARKROOM_BUILD"] = self.old_build
        self.td.cleanup()

    def _exposures(self, n=2):
        out = []
        for i in range(n):
            p = self.media / f"IMG_{i:04d}.CR2"
            p.write_bytes(b"raw")
            out.append(Exposure(path=p, fingerprint=f"fp{i}", status="ready",
                                exif={"captured_at": f"2026-11-30T09:4{i}:22",
                                      "iso": 400, "model": "Canon EOS 30D"}))
        self.app.project.exposures = out
        self.app.project.settings.mode = MODE_SEQUENCE
        self.app.project.selected = out[0].fingerprint
        return out

    def _pending_after(self):
        tk = self.root.tk
        return [str(tk.splitlist(tk.call("after", "info", a))[0])
                for a in tk.splitlist(tk.call("after", "info"))]

    def test_direct_save_cancels_the_debounced_save(self):
        # An orphaned debounce timer outlives close() and fires on a destroyed
        # root ("invalid command name ..._save_settings").
        self.app._save_settings_soon()
        self.assertTrue(any("_save_settings" in p for p in self._pending_after()))
        self.app._save_settings()
        self.assertFalse(any("_save_settings" in p for p in self._pending_after()))

    def test_library_and_queue_panels_are_present(self):
        self.app.show_library()
        self.root.update()
        panel = self.app.library_panel
        self.assertIsNotNone(panel)
        self.assertIsNotNone(self.app.batch_panel)
        self.assertGreater(len(panel._recipes), 0)
        self.assertTrue(self.app.batch_panel.summary_var.get())

    def test_recipe_save_apply_and_lut_library(self):
        cube = self.media / "look.cube"
        lines = ["TITLE \"Unit look\"", "LUT_3D_SIZE 2"]
        for b in range(2):
            for g in range(2):
                for r in range(2):
                    lines.append(f"{r} {g} {b}")
        cube.write_text("\n".join(lines) + "\n", encoding="utf-8")
        asset = self.app.import_lut(cube)
        self.assertIsNotNone(asset)
        self.app.use_lut(asset)
        self.assertEqual(Path(self.app.project.settings.lut), asset.path)
        recipe = self.app.save_current_recipe("Unit recipe", tags=["test"])
        self.assertIsNotNone(recipe)
        self.assertEqual(recipe.lut.sha256, asset.sha256)
        self.app.apply_recipe(recipe)
        self.assertEqual(Path(self.app.project.settings.lut), asset.path)
        self.assertIn("Unit recipe", [r.name for r in self.app.recipe_store.user_recipes()])

    def test_queue_panel_plans_per_frame_jobs_with_a_recipe_snapshot(self):
        self._exposures(3)
        captured = []
        self.app.batch_runner.add = lambda jobs, start=True: captured.extend(jobs)
        self.app.batch_panel.output_dir_var.set(str(self.media / "exports"))
        self.app.batch_panel.pattern_var.set("{name}_{recipe}")
        self.app.batch_panel.recipe_var.set("Current session settings")
        self.app.batch_panel.format_var.set("JPEG")
        self.app.batch_panel.queue(per_frame=True)
        self.assertEqual(len(captured), 3)
        self.assertTrue(all(j.count == 1 for j in captured))
        self.assertTrue(all(j.settings.mode == "single" for j in captured))
        self.assertTrue(all("--out" in j.args for j in captured))

    def test_queue_table_lists_a_persisted_job(self):
        exposures = self._exposures(2)
        self.app.batch_panel.output_dir_var.set(str(self.media / "exports"))
        settings = FilmSettings.from_dict(self.app.project.settings.to_dict())
        jobs = batch.plan_jobs(
            self.app.bridge, [batch.BatchExposure.from_exposure(e) for e in exposures],
            settings=settings, recipe_name="Current settings", source_kind="cr2",
            container=None, sequence_name=self.app.project.name,
            output_dir=self.media / "exports", naming_pattern="{name}_{recipe}",
            profile_path=self.app.profile_path_for(settings),
        )
        self.app.batch_store.add(jobs)
        self.app.batch_panel.refresh()
        rows = self.app.batch_panel.tree.get_children("")
        self.assertEqual(len(rows), 1)
        self.assertIn("Queued", self.app.batch_panel.tree.item(rows[0], "values")[2])


if __name__ == "__main__":
    unittest.main()
