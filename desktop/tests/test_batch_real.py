"""Real-engine batch tests (fixture gated).

These use the actual native bridge, a genuine EOS 30D CR2 and a real SLN
container. They skip when ``SL_TEST_CR2`` is absent, matching the rest of the
desktop suite. They are the evidence that the queue drives the real bridge,
that originals survive byte-for-byte, and that a cancelled registered job
resumes its journal instead of restarting.
"""

from __future__ import annotations

import hashlib
import os
import tempfile
import time
import unittest
from pathlib import Path

from desktop.darkroom import batch, paths
from desktop.darkroom.batch import (
    BatchExposure, BatchRunner, BatchStore, CANCELLED, DONE, INTERRUPTED, QUEUED,
)
from desktop.darkroom.engine import Bridge
from desktop.darkroom.jobs import JobManager
from desktop.darkroom.model import FilmSettings


def _sha(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _wait(predicate, timeout=300.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if predicate():
            return True
        time.sleep(0.05)
    return False


@unittest.skipUnless(os.environ.get("SL_TEST_CR2"), "SL_TEST_CR2 fixture not set")
class RealBatchTests(unittest.TestCase):
    def setUp(self):
        self.td = tempfile.TemporaryDirectory()
        self.root = Path(self.td.name)
        self.fixture = Path(os.environ["SL_TEST_CR2"]).resolve()
        if not self.fixture.is_file():
            self.skipTest("SL_TEST_CR2 is not a file")
        self.bridge = Bridge()
        self.bridge.ensure_built()
        self.managers: list[JobManager] = []
        self.runners: list[BatchRunner] = []

    def tearDown(self):
        for runner in self.runners:
            try:
                runner.close()
            except Exception:
                pass
        for manager in self.managers:
            try:
                manager.shutdown(timeout=5.0)
            except Exception:
                pass
        self.td.cleanup()

    def _runner(self, store_path: Path):
        box = {}
        manager = JobManager(
            self.bridge,
            on_event=lambda job: box["r"].handle_event(job) if box.get("r") else None)
        store = BatchStore(store_path)
        runner = BatchRunner(self.bridge, manager, store)
        box["r"] = runner
        self.managers.append(manager)
        self.runners.append(runner)
        return manager, runner, store

    def _plan(self, *, inputs, settings, output_dir, container=None):
        return batch.plan_jobs(
            self.bridge, inputs, settings=settings, recipe_name="Real test",
            source_kind="sln" if container else "cr2", container=container,
            sequence_name="Real", output_dir=output_dir,
            naming_pattern="{sequence}_{recipe}",
            profile_path=paths.profiles_dir() / settings.profile,
        )

    def test_real_blend_batch_writes_output_and_preserves_the_original(self):
        before = _sha(self.fixture)
        inputs = [BatchExposure(path=str(self.fixture), name=f"IMG_{i}.CR2",
                                fingerprint=f"real{i}") for i in range(2)]
        settings = FilmSettings(profile="portra400.film", mode="sequence",
                                fusion="blend", format="jpeg", quality=85)
        job = self._plan(inputs=inputs, settings=settings,
                         output_dir=self.root / "out")[0]
        manager, runner, store = self._runner(self.root / "queue.json")
        runner.add([job])
        self.assertTrue(_wait(lambda: store.get(job.id).status == DONE))
        manager.shutdown(timeout=5.0)
        self.assertTrue(Path(job.output).is_file())
        self.assertGreater(Path(job.output).stat().st_size, 10000)
        self.assertEqual(_sha(self.fixture), before)
        self.assertEqual(store.get(job.id).result["frames"], 2)
        self.assertEqual(store.get(job.id).result["fusion"], "blend")

    def test_real_sln_entries_develop_and_the_container_is_unchanged(self):
        sln = self.root / "pair.sln"
        info = self.bridge.collect(
            ["sln-export", "--out", str(sln), "--", str(self.fixture), str(self.fixture)])
        self.assertEqual(info.get("count"), 2)
        sln_hash = _sha(sln)
        inputs = [BatchExposure(path=str(sln), entry=i, name=f"IMG_{i}.CR2",
                                fingerprint=f"sln{i}") for i in range(2)]
        settings = FilmSettings(profile="portra400.film", mode="sequence",
                                fusion="blend", format="jpeg", quality=85)
        job = self._plan(inputs=inputs, settings=settings, output_dir=self.root / "out",
                         container=sln)[0]
        self.assertIn("--sln", job.args)
        manager, runner, store = self._runner(self.root / "queue.json")
        runner.add([job])
        self.assertTrue(_wait(lambda: store.get(job.id).status == DONE))
        manager.shutdown(timeout=5.0)
        self.assertTrue(Path(job.output).is_file())
        self.assertEqual(_sha(sln), sln_hash)
        self.assertEqual(store.get(job.id).result["frames"], 2)

    def test_real_interruption_keeps_the_journal_and_retry_resumes_bands(self):
        before = _sha(self.fixture)
        inputs = [BatchExposure(path=str(self.fixture), name=f"IMG_{i}.CR2",
                                fingerprint=f"int{i}") for i in range(2)]
        settings = FilmSettings(profile="portra400.film", mode="sequence",
                                fusion="denoise", format="tiff", quality=90)
        job = self._plan(inputs=inputs, settings=settings,
                         output_dir=self.root / "out")[0]
        manager, runner, store = self._runner(self.root / "queue.json")
        runner.add([job])
        interrupted = _wait(
            lambda: store.get(job.id).status == "running"
            and (store.get(job.id).progress or 0.0) >= 0.55, 300.0)
        self.assertTrue(interrupted, "the denoise job never reached a fusion band")
        self.assertTrue(runner.cancel(job.id))
        self.assertTrue(_wait(lambda: store.get(job.id).status in (CANCELLED, "failed"), 120.0))
        self.assertEqual(store.get(job.id).status, CANCELLED)
        self.assertFalse(Path(job.output).exists())
        self.assertFalse(Path(job.output + ".part").exists())
        work_root = Path(job.work_root)
        self.assertTrue(work_root.exists())
        self.assertTrue(any(work_root.rglob("*.jnl")), "no resumable journal was kept")
        args_before = list(store.get(job.id).args)

        runner.retry(job.id)
        self.assertTrue(_wait(lambda: store.get(job.id).status == DONE, 300.0),
                        f"retry failed: {store.get(job.id).error}")
        manager.shutdown(timeout=5.0)
        result = store.get(job.id).result or {}
        self.assertEqual(list(store.get(job.id).args), args_before)
        self.assertGreaterEqual(int(result.get("bands_resumed") or 0), 1)
        self.assertTrue(Path(job.output).is_file())
        self.assertEqual(_sha(self.fixture), before)


if __name__ == "__main__":
    unittest.main()
