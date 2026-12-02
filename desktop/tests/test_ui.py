from __future__ import annotations

import os
import tempfile
import unittest
from pathlib import Path

from desktop.darkroom import paths
from desktop.darkroom.engine import Bridge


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
