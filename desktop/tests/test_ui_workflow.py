from __future__ import annotations

import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from desktop.darkroom import batch, paths
from desktop.darkroom.engine import Bridge
from desktop.darkroom.model import Exposure, FilmSettings, MODE_SEQUENCE


def _job_args(args):
    """Bridge arguments without the per-job paths: the queue has no preview and its own work folder."""
    drop = {"--out", "--work-root", "--preview", "--preview-max-w", "--preview-max-h"}
    kept, skip = [], False
    for token in args:
        if skip:
            skip = False
        elif token in drop:
            skip = True
        else:
            kept.append(token)
    return kept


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

    def test_thumbnail_is_built_by_a_manager_job_not_the_tk_thread(self):
        e = self._exposures(1)[0]
        cache, thumb, _ = self.app._cache_paths(e)
        cache.parent.mkdir(parents=True, exist_ok=True)
        cache.write_bytes(b"P6\n1 1\n255\n\x00\x00\x00")
        self.app.bridge = Bridge(self.media / "unused-bridge")
        with mock.patch.object(self.app.manager, "submit",
                               return_value=mock.Mock(id="t1")) as submit:
            self.app._make_thumb(e)
        submit.assert_called_once()
        self.assertEqual(submit.call_args[0][0], "thumb")
        self.assertEqual(submit.call_args[0][2][:3], ["thumb", str(cache), str(thumb)])
        self.assertEqual(self.app._job_meta["t1"]["kind"], "thumb")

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

    def test_batch_preview_names_the_first_queued_file(self):
        self._exposures(1)      # a single frame is developed with "blend" fusion
        self.app.project.settings.fusion = "denoise"
        captured = []
        self.app.batch_runner.add = lambda jobs, start=True: captured.extend(jobs)
        panel = self.app.batch_panel
        panel.output_dir_var.set(str(self.media / "exports"))
        panel.recipe_var.set("")
        panel.pattern_var.set("{name}_{recipe}_{fusion}_{frames}_{total}")
        panel.queue(per_frame=False)
        panel._update_preview()
        self.assertEqual(len(captured), 1)
        self.assertEqual(panel.preview_var.get(), "e.g. " + Path(captured[0].output).name)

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

    def _export(self, saved_path):
        """Press Export with the save dialog answering ``saved_path``.

        Returns the submitted bridge commands and the dialog mocks.
        """
        from desktop.darkroom import ui as ui_module

        # The fake bridge above drops options; Export must produce real bridge commands.
        self.app.bridge = Bridge(self.media / "unused-bridge")
        submitted = []

        class Job:
            id = "test-export"

        def submit(kind, label, args, cleanup=()):
            submitted.append(list(args))
            return Job()

        with mock.patch.object(self.app.manager, "submit", side_effect=submit), \
                mock.patch.object(ui_module.filedialog, "asksaveasfilename",
                                  return_value=str(saved_path)) as ask, \
                mock.patch.object(ui_module.messagebox, "showerror") as showerror:
            self.app.export()
        return submitted, ask, showerror

    def test_export_suffix_matches_the_chosen_format(self):
        self._exposures(2)
        s = self.app.project.settings
        s.mode = MODE_SEQUENCE
        s.fusion = "blend"
        cases = (("jpeg", "shot.tif", ".jpg"), ("tiff", "shot.jpg", ".tif"),
                 ("tiff16", "shot.jpg", ".tif"), ("dng", "shot.tif", ".dng"),
                 ("jpeg", "shot.jpeg", ".jpeg"))
        for fmt, typed, expected in cases:
            with self.subTest(format=fmt, typed=typed):
                s.format = fmt
                submitted, _, showerror = self._export(self.media / typed)
                showerror.assert_not_called()
                self.assertEqual(len(submitted), 1)
                out = Path(submitted[0][submitted[0].index("--out") + 1])
                self.assertEqual(out.suffix.lower(), expected)

    def test_recovery_refuses_the_damaged_source_and_forces_sln(self):
        from desktop.darkroom import ui as ui_module
        from desktop.darkroom.importers import IncompleteContainerError
        src = self.media / "torn.sln"
        src.write_bytes(b"x")
        exc = IncompleteContainerError(src, 3)
        self.app.bridge = Bridge(self.media / "unused-bridge")
        for answer, refused, expected in ((src, True, None),
                                          (self.media / "fixed.bin", False, "fixed.sln")):
            with self.subTest(answer=answer.name), \
                    mock.patch.object(ui_module.messagebox, "askyesno", return_value=True), \
                    mock.patch.object(ui_module.filedialog, "asksaveasfilename",
                                      return_value=str(answer)), \
                    mock.patch.object(ui_module.messagebox, "showerror") as showerror, \
                    mock.patch.object(self.app.manager, "submit",
                                      return_value=mock.Mock(id="r1")) as submit:
                self.app._offer_recovery(exc)
                self.assertEqual(showerror.called, refused)
                self.assertEqual(submit.called, not refused)
                if expected:
                    self.assertEqual(Path(self.app._job_meta["r1"]["output"]).name, expected)

    def test_export_validates_the_plan_like_the_queue(self):
        self._exposures(2)
        s = self.app.project.settings
        s.format = "dng"
        s.lut = str(self.media / "look.cube")
        Path(s.lut).write_text("LUT_3D_SIZE 2\n")
        submitted, _, showerror = self._export(self.media / "out.dng")
        showerror.assert_called_once()
        self.assertIn("LUT", showerror.call_args[0][1])
        self.assertEqual(submitted, [])

    def test_export_refuses_a_calibration_that_cannot_load(self):
        self._exposures(2)
        self.app.project.settings.calibration = str(self.media / "missing-profile.json")
        submitted, ask, showerror = self._export(self.media / "out.jpg")
        showerror.assert_called_once()
        ask.assert_not_called()
        self.assertEqual(submitted, [])

    def test_hdr_exposure_override_is_checked_before_the_save_dialog(self):
        self._exposures(3)
        s = self.app.project.settings
        s.mode = MODE_SEQUENCE
        s.fusion = "hdr"
        s.format = "jpeg"
        for bad in ("1,2", "1,x,3", "1,2,3,4", "1,0,3"):
            with self.subTest(override=bad):
                s.exposures = bad
                submitted, ask, showerror = self._export(self.media / "hdr.jpg")
                showerror.assert_called_once()
                ask.assert_not_called()
                self.assertEqual(submitted, [])
        s.exposures = "1, 2.5 ,0.75"
        submitted, ask, showerror = self._export(self.media / "hdr.jpg")
        showerror.assert_not_called()
        self.assertEqual(len(submitted), 1)
        self.assertEqual(submitted[0][submitted[0].index("--exposures") + 1], "1, 2.5 ,0.75")

    def test_hdr_preview_refuses_a_bad_override_without_a_job(self):
        exposures = self._exposures(3)
        s = self.app.project.settings
        s.fusion = "hdr"
        s.exposures = "1,2"
        with mock.patch.object(self.app.manager, "submit") as submit:
            self.app._submit_preview(exposures, False, "override-key")
        submit.assert_not_called()

    def test_session_save_failure_is_reported_not_raised(self):
        from desktop.darkroom import ui as ui_module

        self._exposures(2)
        with mock.patch.object(self.app.project, "save", side_effect=OSError("disk full")), \
                mock.patch.object(ui_module.messagebox, "showerror") as showerror:
            self.app.toggle_reject()
        showerror.assert_called_once()
        self.assertIn("disk full", showerror.call_args.args[1])

    def test_queue_arguments_match_export_for_the_same_settings(self):
        exposures = self._exposures(2)
        for e in exposures:
            e.exif.update(exposure_seconds=0.01, fnumber=4.0)
        cases = {
            "8-bit": dict(format="jpeg", film_engine="legacy", look="warm",
                          grain_intensity=0.3, ram_budget_mb=256, hdr_tonemap="filmic",
                          hdr_exposure=0.5, exposures="1, 2.5"),
            "16-bit": dict(format="tiff16", film_engine="advanced", look="slide",
                           grain_intensity=0.2, hdr_tonemap="linear", exposures="1,2"),
        }
        for name, values in cases.items():
            with self.subTest(case=name):
                s = self.app.project.settings
                s.mode = MODE_SEQUENCE
                s.fusion = "hdr"
                for key, value in values.items():
                    setattr(s, key, value)
                export_args, _, showerror = self._export(self.media / f"parity-{name}.tif")
                showerror.assert_not_called()
                self.assertEqual(len(export_args), 1)
                settings = FilmSettings.from_dict(s.to_dict())
                planned = batch.plan_jobs(
                    self.app.bridge, [batch.BatchExposure.from_exposure(e) for e in exposures],
                    settings=settings, recipe_name="Current settings", source_kind="cr2",
                    container=None, sequence_name=self.app.project.name,
                    output_dir=self.media / "exports", naming_pattern="{name}",
                    selected_key=exposures[0].fingerprint,
                    profile_path=self.app.profile_path_for(settings))
                self.assertEqual(_job_args(export_args[0]), _job_args(planned[0].args))


if __name__ == "__main__":
    unittest.main()
