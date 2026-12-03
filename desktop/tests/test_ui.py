from __future__ import annotations

import os
import tempfile
import unittest
from pathlib import Path

from desktop.darkroom import paths
from desktop.darkroom.engine import Bridge
from desktop.darkroom.model import Exposure, MODE_SEQUENCE, Project


class UiSmokeTests(unittest.TestCase):
    def test_construct_and_close(self):
        old_home = os.environ.get("SL_DARKROOM_HOME")
        old_build = os.environ.get("SL_DARKROOM_BUILD")
        with tempfile.TemporaryDirectory() as home, tempfile.TemporaryDirectory() as build:
            os.environ["SL_DARKROOM_HOME"] = home
            os.environ["SL_DARKROOM_BUILD"] = build
            try:
                paths.ensure_dirs()
                bridge = Bridge(Path(build) / ("darkroom_bridge.exe" if os.name == "nt" else "darkroom_bridge"))
                bridge.ensure_built()
                from desktop.darkroom.app import _create_root
                from desktop.darkroom.ui import DarkroomApp
                try:
                    root, dnd = _create_root()
                except Exception as exc:
                    self.skipTest(f"no Tk display: {exc}")
                app = DarkroomApp(root, bridge, dnd)
                root.update_idletasks()
                self.assertIn("Digital Darkroom", root.title())
                self.assertTrue(hasattr(app, "tree"))
                app.close()
            finally:
                if old_home is None:
                    os.environ.pop("SL_DARKROOM_HOME", None)
                else:
                    os.environ["SL_DARKROOM_HOME"] = old_home
                if old_build is None:
                    os.environ.pop("SL_DARKROOM_BUILD", None)
                else:
                    os.environ["SL_DARKROOM_BUILD"] = old_build

    def test_before_after_split_renders_and_toggles(self):
        old_home = os.environ.get("SL_DARKROOM_HOME")
        old_build = os.environ.get("SL_DARKROOM_BUILD")
        with tempfile.TemporaryDirectory() as home, tempfile.TemporaryDirectory() as build, \
                tempfile.TemporaryDirectory() as media:
            os.environ["SL_DARKROOM_HOME"] = home
            os.environ["SL_DARKROOM_BUILD"] = build
            try:
                paths.ensure_dirs()
                bridge = Bridge(Path(build) / ("darkroom_bridge.exe" if os.name == "nt" else "darkroom_bridge"))
                bridge.ensure_built()
                from desktop.darkroom.app import _create_root
                from desktop.darkroom.ui import DarkroomApp
                try:
                    root, dnd = _create_root()
                except Exception as exc:
                    self.skipTest(f"no Tk display: {exc}")
                app = DarkroomApp(root, bridge, dnd)
                before = Path(media) / "before.ppm"
                after = Path(media) / "after.ppm"
                before.write_bytes(b"P6\n64 48\n255\n" + bytes([20, 40, 60]) * (64 * 48))
                after.write_bytes(b"P6\n64 48\n255\n" + bytes([80, 120, 160]) * (64 * 48))
                app._show_preview_file(after, before)
                root.update_idletasks()
                self.assertTrue(app._preview_has_before)
                self.assertIsNotNone(app._preview_before_item)
                self.assertIsNotNone(app._preview_divider)
                app._preview_compare.set(False)
                app._render_preview_canvas()
                self.assertIsNone(app._preview_before_item)
                app.close()
            finally:
                if old_home is None:
                    os.environ.pop("SL_DARKROOM_HOME", None)
                else:
                    os.environ["SL_DARKROOM_HOME"] = old_home
                if old_build is None:
                    os.environ.pop("SL_DARKROOM_BUILD", None)
                else:
                    os.environ["SL_DARKROOM_BUILD"] = old_build

    def test_hdr_and_advanced_controls_persist(self):
        old_home = os.environ.get("SL_DARKROOM_HOME")
        old_build = os.environ.get("SL_DARKROOM_BUILD")
        with tempfile.TemporaryDirectory() as home, tempfile.TemporaryDirectory() as build:
            os.environ["SL_DARKROOM_HOME"] = home
            os.environ["SL_DARKROOM_BUILD"] = build
            try:
                paths.ensure_dirs()
                bridge = Bridge(Path(build) / ("darkroom_bridge.exe" if os.name == "nt" else "darkroom_bridge"))
                bridge.ensure_built()
                from desktop.darkroom.app import _create_root
                from desktop.darkroom.ui import DarkroomApp
                try:
                    root, dnd = _create_root()
                except Exception as exc:
                    self.skipTest(f"no Tk display: {exc}")
                app = DarkroomApp(root, bridge, dnd)
                app.format_var.set("TIFF (16-bit, experimental)")
                app._on_format()
                app.fusion_var.set("hdr")
                app._on_fusion()
                root.update_idletasks()
                self.assertEqual(app.project.settings.fusion, "hdr")
                self.assertEqual(str(app.hdr_tonemap_box.cget("state")), "readonly")
                self.assertEqual(str(app.exposures_entry.cget("state")), "normal")
                app._on_scale("toe", "0.25")
                app.hdr_tonemap_var.set("filmic")
                app._on_hdr_tonemap()
                app._on_hdr_exposure("1.5")
                app._on_hdr_white("8.0")
                app.hdr_deghost_var.set(False)
                app._on_hdr_deghost()
                app.exposures_var.set("0.25,1,4")
                app._on_exposures()
                app._save_settings()
                loaded = Project.load()
                self.assertEqual(loaded.settings.fusion, "hdr")
                self.assertEqual(loaded.settings.format, "tiff16")
                self.assertAlmostEqual(loaded.settings.toe or 0.0, 0.25)
                self.assertEqual(loaded.settings.hdr_tonemap, "filmic")
                self.assertAlmostEqual(loaded.settings.hdr_exposure, 1.5)
                self.assertAlmostEqual(loaded.settings.hdr_white, 8.0)
                self.assertFalse(loaded.settings.hdr_deghost)
                self.assertEqual(loaded.settings.exposures, "0.25,1,4")
                app.close()
            finally:
                if old_home is None:
                    os.environ.pop("SL_DARKROOM_HOME", None)
                else:
                    os.environ["SL_DARKROOM_HOME"] = old_home
                if old_build is None:
                    os.environ.pop("SL_DARKROOM_BUILD", None)
                else:
                    os.environ["SL_DARKROOM_BUILD"] = old_build

    def test_superseded_preview_cancels_only_the_previous_preview(self):
        old_home = os.environ.get("SL_DARKROOM_HOME")
        old_build = os.environ.get("SL_DARKROOM_BUILD")
        with tempfile.TemporaryDirectory() as home, tempfile.TemporaryDirectory() as build, \
                tempfile.TemporaryDirectory() as media:
            os.environ["SL_DARKROOM_HOME"] = home
            os.environ["SL_DARKROOM_BUILD"] = build
            try:
                paths.ensure_dirs()
                bridge = Bridge(Path(build) / ("darkroom_bridge.exe" if os.name == "nt" else "darkroom_bridge"))
                bridge.ensure_built()
                from desktop.darkroom.app import _create_root
                from desktop.darkroom.ui import DarkroomApp
                try:
                    root, dnd = _create_root()
                except Exception as exc:
                    self.skipTest(f"no Tk display: {exc}")
                app = DarkroomApp(root, bridge, dnd)
                first = Path(media) / "a.ppm"
                second = Path(media) / "b.ppm"
                first.write_bytes(b"x")
                second.write_bytes(b"x")
                a = Exposure(path=first, fingerprint="a", cache_path=str(first), status="ready")
                b = Exposure(path=second, fingerprint="b", cache_path=str(second), status="ready")
                app.project.exposures = [a, b]
                app.project.settings.mode = MODE_SEQUENCE
                app.project.selected = a.fingerprint
                cancelled = []
                app.manager.cancel = lambda job_id: cancelled.append(job_id) or True
                app._preview_inflight = True
                app._preview_job_id = "preview-1"
                app._preview_current_key = "stale"
                app._request_preview(False)
                self.assertEqual(cancelled, ["preview-1"])
                self.assertIs(app._pending_inspect, False)
                app._preview_inflight = True
                app._preview_job_id = "preview-2"
                app._preview_current_key = "stale"
                cancelled.clear()
                app._request_preview(True)
                self.assertEqual(cancelled, ["preview-2"])
                self.assertIs(app._pending_inspect, True)
                app.close()
            finally:
                if old_home is None:
                    os.environ.pop("SL_DARKROOM_HOME", None)
                else:
                    os.environ["SL_DARKROOM_HOME"] = old_home
                if old_build is None:
                    os.environ.pop("SL_DARKROOM_BUILD", None)
                else:
                    os.environ["SL_DARKROOM_BUILD"] = old_build
