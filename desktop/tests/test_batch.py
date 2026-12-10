from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

from desktop.darkroom import batch, naming, paths
from desktop.darkroom.batch import (
    BatchExposure, BatchRunner, BatchStore, CANCELLED, DONE, FAILED,
    INTERRUPTED, QUEUED, RUNNING,
)
from desktop.darkroom.engine import Bridge
from desktop.darkroom.jobs import JobManager
from desktop.darkroom.model import FilmSettings, MODE_SEQUENCE, MODE_SINGLE


def _exposures(n: int, root: Path, entry=None) -> list[BatchExposure]:
    out = []
    for i in range(n):
        out.append(BatchExposure(
            path=str(root / (f"sequence.sln" if entry is not None else f"IMG_{i:04d}.CR2")),
            entry=entry if entry is not None else None,
            name=f"IMG_{i:04d}.CR2",
            fingerprint=f"fp{i}",
            exif={"captured_at": "2026-11-30T09:41:22", "iso": 400,
                  "model": "Canon EOS 30D"},
        ))
    return out


class PlanTests(unittest.TestCase):
    def setUp(self):
        self.td = tempfile.TemporaryDirectory()
        self.root = Path(self.td.name)
        self.bridge = Bridge(self.root / "unused")
        self.settings = FilmSettings(profile="portra400.film")
        self.profile = paths.profiles_dir() / "portra400.film"

    def tearDown(self):
        self.td.cleanup()

    def _plan(self, exposures, **kw):
        options = dict(
            settings=self.settings, recipe_name="Portra 400",
            source_kind="cr2", container=None, sequence_name="Roll",
            output_dir=self.root / "exports", naming_pattern="{name}_{recipe}",
            profile_path=self.profile,
        )
        options.update(kw)
        return batch.plan_jobs(self.bridge, exposures, **options)

    def test_groups_respect_64_and_keep_the_desktop_policy(self):
        exposures = _exposures(130, self.root)
        jobs = self._plan(exposures, group_size=64)
        self.assertEqual([j.count for j in jobs], [64, 64, 2])
        self.assertTrue(all(j.settings.mode == MODE_SEQUENCE for j in jobs))
        self.assertTrue(all(j.args for j in jobs))
        self.assertEqual(len({j.output for j in jobs}), 3)
        self.assertTrue(all(j.output.endswith(".jpg") for j in jobs))
        # 64 independent of the camera's 8: no job was split at 8.
        self.assertNotIn(8, [j.count for j in jobs])

    def test_per_frame_jobs_are_single_exposure(self):
        jobs = self._plan(_exposures(3, self.root), per_frame=True)
        self.assertEqual([j.count for j in jobs], [1, 1, 1])
        self.assertTrue(all(j.settings.mode == MODE_SINGLE for j in jobs))
        self.assertTrue(all(j.fusion == "blend" for j in jobs))

    def test_existing_output_gets_a_free_name(self):
        out_dir = self.root / "exports"
        out_dir.mkdir()
        (out_dir / "IMG_0000_Portra-400.jpg").write_bytes(b"old")
        jobs = self._plan(_exposures(1, self.root), output_dir=out_dir)
        self.assertEqual(jobs[0].output_name, "IMG_0000_Portra-400-2.jpg")

    def test_outputs_taken_by_already_queued_jobs_are_avoided(self):
        first = self._plan(_exposures(1, self.root))[0]
        second = self._plan(_exposures(1, self.root),
                            taken_outputs=[first.output])[0]
        self.assertNotEqual(first.output, second.output)
        self.assertEqual(second.output_name, "IMG_0000_Portra-400-2.jpg")

    def test_all_jobs_are_validated_before_any_are_returned(self):
        exposures = _exposures(2, self.root)
        with self.assertRaises(naming.NamingError):
            self._plan(exposures, naming_pattern="{unknown}")

    def test_sln_jobs_address_entries_and_container(self):
        container = self.root / "sequence.sln"
        jobs = self._plan(_exposures(3, self.root, entry=0), source_kind="sln",
                          container=container)
        self.assertEqual(jobs[0].source_kind, "sln")
        self.assertEqual(jobs[0].container, str(container))
        self.assertIn("--sln", jobs[0].args)
        self.assertEqual(jobs[0].inputs[0].entry, 0)


class FakeBatchBridge:
    """A subprocess that behaves like the bridge for queue tests."""

    def __init__(self, mode="ok", delay=0.05):
        self.mode = mode
        self.delay = delay
        self.starts = []

    def start(self, args):
        self.starts.append(list(args))
        out = args[args.index("--out") + 1]
        work = args[args.index("--work-root") + 1] if "--work-root" in args else ""
        if self.mode == "ok":
            code = (
                "import pathlib,time\n"
                "print('PROGRESS 0.25 develop', flush=True)\n"
                f"time.sleep({self.delay})\n"
                f"p=pathlib.Path({out!r}); p.write_bytes(b'developed')\n"
                "print('PROGRESS 1.0 done', flush=True)\n"
                "print('OK {\"width\": 10, \"height\": 20, \"frames\": 1}', flush=True)\n"
            )
        elif self.mode == "fail":
            code = "print('ERR cannot create the job directory under the work root', flush=True)\n"
        elif self.mode == "slow":
            code = (
                "import pathlib,time\n"
                "print('PROGRESS 0.15 develop', flush=True)\n"
                f"pathlib.Path({out!r} + '.part').write_bytes(b'partial')\n"
                "time.sleep(30)\n"
            )
        elif self.mode == "resume":
            marker = (Path(work) / "attempt.marker") if work else None
            if marker is not None:
                marker.parent.mkdir(parents=True, exist_ok=True)
                marker.write_text("one", encoding="utf-8")
            code = (
                "import pathlib,time\n"
                "print('PROGRESS 0.10 develop', flush=True)\n"
                f"pathlib.Path({out!r} + '.part').write_bytes(b'partial')\n"
                "time.sleep(30)\n"
            )
        else:
            raise AssertionError(self.mode)
        return subprocess.Popen([sys.executable, "-u", "-c", code],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


def _wait(predicate, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if predicate():
            return True
        time.sleep(0.02)
    return False


class QueueTests(unittest.TestCase):
    def setUp(self):
        self.td = tempfile.TemporaryDirectory()
        self.root = Path(self.td.name)
        self.bridge = Bridge(self.root / "unused")
        self.profile = paths.profiles_dir() / "portra400.film"
        self.manager = None
        self.runner = None

    def tearDown(self):
        if self.runner is not None:
            try:
                self.runner.close()
            except Exception:
                pass
        if self.manager is not None:
            try:
                self.manager.shutdown()
            except Exception:
                pass
        self.td.cleanup()

    def _jobs(self, count=1, *, output_dir=None, pattern="{name}_{recipe}"):
        settings = FilmSettings(profile="portra400.film")
        return batch.plan_jobs(
            self.bridge, _exposures(count, self.root), settings=settings,
            recipe_name="Portra 400", source_kind="cr2", container=None,
            sequence_name="Roll", output_dir=output_dir or self.root / "exports",
            naming_pattern=pattern, profile_path=self.profile,
        )

    def _runner(self, fake, store_path=None):
        runner_box = {}
        manager = JobManager(
            fake, on_event=lambda job: runner_box["r"].handle_event(job)
            if runner_box.get("r") else None)
        store = BatchStore(store_path or self.root / "queue.json")
        runner = BatchRunner(self.bridge, manager, store)
        runner_box["r"] = runner
        self.manager = manager
        self.runner = runner
        return manager, runner, store

    def test_store_roundtrip_and_running_job_becomes_interrupted(self):
        path = self.root / "queue.json"
        store = BatchStore(path)
        job = self._jobs()[0]
        store.add([job])
        reloaded = BatchStore(path)
        self.assertEqual(len(reloaded.jobs), 1)
        self.assertEqual(reloaded.jobs[0].settings.profile, "portra400.film")
        self.assertEqual(reloaded.jobs[0].args, job.args)
        reloaded.jobs[0].status = RUNNING
        reloaded.jobs[0].stage = "develop"
        reloaded.save()
        recovered = BatchStore(path)
        self.assertEqual(recovered.jobs[0].status, INTERRUPTED)
        self.assertEqual(recovered.jobs[0].stage, "interrupted")
        self.assertTrue(recovered.jobs[0].note)

    def test_success_writes_output_and_persists_done(self):
        fake = FakeBatchBridge("ok")
        manager, runner, store = self._runner(fake)
        job = self._jobs()[0]
        runner.add([job])
        self.assertTrue(_wait(lambda: store.get(job.id).status == DONE))
        self.assertTrue(manager.wait_idle(5.0))
        self.assertTrue(Path(job.output).is_file())
        self.assertEqual(store.get(job.id).attempts, 1)
        reloaded = BatchStore(store.path)
        self.assertEqual(reloaded.get(job.id).status, DONE)
        self.assertEqual(len(fake.starts), 1)

    def test_failure_reports_raw_error_and_actionable_hint(self):
        fake = FakeBatchBridge("fail")
        manager, runner, store = self._runner(fake)
        job = self._jobs()[0]
        runner.add([job])
        self.assertTrue(_wait(lambda: store.get(job.id).status == FAILED))
        self.assertIn("cannot create", store.get(job.id).error)
        self.assertTrue(store.get(job.id).error_hint)
        self.assertIn("output folder", store.get(job.id).error_hint.casefold())
        self.assertFalse(Path(job.output).exists())

    def test_adding_jobs_does_not_resume_restored_interrupted_work(self):
        fake = FakeBatchBridge("ok")
        manager, runner, store = self._runner(fake)
        old = self._jobs()[0]
        old.status = INTERRUPTED
        old.stage = "interrupted"
        old.output = str(self.root / "old-interrupted.jpg")
        store.add([old])
        new = self._jobs()[0]
        runner.add([new])
        self.assertTrue(_wait(lambda: store.get(new.id).status == DONE))
        self.assertEqual(store.get(old.id).status, INTERRUPTED)
        self.assertEqual(len(fake.starts), 1)

    def test_cancel_removes_partial_and_keeps_the_queue(self):
        fake = FakeBatchBridge("slow")
        manager, runner, store = self._runner(fake)
        job = self._jobs()[0]
        runner.add([job])
        self.assertTrue(_wait(lambda: store.get(job.id).status == RUNNING))
        self.assertTrue(_wait(lambda: Path(job.output + ".part").exists()))
        self.assertTrue(runner.cancel(job.id))
        self.assertTrue(_wait(lambda: store.get(job.id).status == CANCELLED, 10.0))
        self.assertFalse(Path(job.output).exists())
        self.assertFalse(Path(job.output + ".part").exists())
        reloaded = BatchStore(store.path)
        self.assertEqual(reloaded.get(job.id).status, CANCELLED)

    def test_interruption_survives_restart_and_retry_resumes_same_work_root(self):
        fake = FakeBatchBridge("resume")
        manager, runner, store = self._runner(fake)
        job = self._jobs()[0]
        runner.add([job])
        self.assertTrue(_wait(lambda: store.get(job.id).status == RUNNING))
        first_args = list(store.get(job.id).args)
        runner.begin_close()
        manager.shutdown(timeout=5.0)
        runner.close()
        reloaded = BatchStore(store.path)
        self.assertEqual(reloaded.get(job.id).status, INTERRUPTED)

        fake2 = FakeBatchBridge("ok")
        box = {}
        manager2 = JobManager(
            fake2, on_event=lambda job: box["r"].handle_event(job)
            if box.get("r") else None)
        runner2 = BatchRunner(self.bridge, manager2, reloaded,
                              on_change=None)
        box["r"] = runner2
        # The test's fake emits an output on the resumed attempt. Its argument
        # list is unchanged, including the native journal directory.
        reloaded.get(job.id).status = QUEUED
        reloaded.save()
        runner2.resume()
        self.assertTrue(_wait(lambda: reloaded.get(job.id).status == DONE, 10.0))
        manager2.shutdown(timeout=5.0)
        self.assertEqual(list(fake2.starts[0]), first_args)
        self.assertEqual(reloaded.get(job.id).work_root, job.work_root)

    def test_retry_of_done_job_creates_a_new_queue_entry(self):
        fake = FakeBatchBridge("ok")
        manager, runner, store = self._runner(fake)
        job = self._jobs()[0]
        runner.add([job])
        self.assertTrue(_wait(lambda: store.get(job.id).status == DONE))
        clone = runner.retry(job.id)
        self.assertIsNotNone(clone)
        self.assertNotEqual(clone.id, job.id)
        self.assertNotEqual(clone.output, job.output)
        self.assertTrue(_wait(lambda: store.get(clone.id).status == DONE))

    def test_close_saves_even_if_a_running_output_vanishes(self):
        from unittest import mock
        manager, runner, store = self._runner(FakeBatchBridge("ok"))
        job = self._jobs()[0]
        job.status = RUNNING
        store.jobs.append(job)
        runner._map["m1"] = job.id
        out = Path(job.output)
        real_stat = Path.stat

        def stat(p, *a, **kw):   # output disappears between is_file() and stat()
            if p == out:
                raise FileNotFoundError(p)
            return real_stat(p, *a, **kw)
        with mock.patch.object(Path, "is_file", lambda p: p == out or real_stat(p).st_mode & 0o100000 != 0), \
                mock.patch.object(Path, "stat", stat):
            runner.close()
        self.assertEqual(store.get(job.id).status, INTERRUPTED)
        self.assertEqual(BatchStore(store.path).get(job.id).status, INTERRUPTED)

    def test_requeue_skips_outputs_claimed_by_queued_jobs(self):
        job = self._jobs()[0]
        job.status = DONE
        claimed = Path(job.output)
        self.assertFalse(claimed.exists())
        clone = job.copy_for_requeue(self.bridge, taken=[claimed])
        self.assertNotEqual(Path(clone.output), claimed)
        self.assertEqual(Path(clone.output).name, f"{claimed.stem}-2{claimed.suffix}")
        store = BatchStore(self.root / "claims.json")
        queued = self._jobs()[0]
        store.add([queued])
        self.assertEqual(store.claimed_outputs(), [Path(queued.output)])

    def test_corrupt_queue_is_quarantined_not_destroyed(self):
        path = self.root / "queue.json"
        path.write_text("{not json", encoding="utf-8")
        store = BatchStore(path)
        self.assertEqual(store.jobs, [])
        self.assertTrue(any("kept as" in w for w in store.warnings))
        self.assertFalse(path.exists())
        self.assertEqual(len(list(self.root.glob("queue.corrupt-*.json"))), 1)

    def _store_with_one_job(self):
        path = self.root / "queue.json"
        BatchStore(path).add(self._jobs()[:1])
        return path, path.read_bytes()

    def test_unreadable_queue_is_left_in_place(self):
        # A read failure (e.g. a sharing violation that outlasts the retries)
        # is not evidence of corruption: the queue must not be quarantined.
        path, before = self._store_with_one_job()
        orig = Path.read_text
        Path.read_text = lambda self, *a, **k: (_ for _ in ()).throw(PermissionError(13, "in use"))
        try:
            store = BatchStore(path)
        finally:
            Path.read_text = orig
        self.assertTrue(store.read_only)
        self.assertTrue(any("could not be read" in w for w in store.warnings))
        self.assertEqual(path.read_bytes(), before)
        self.assertEqual(list(self.root.glob("queue.corrupt-*.json")), [])
        store.save()  # read-only: must not overwrite the unread queue with nothing
        self.assertEqual(path.read_bytes(), before)

    def test_transient_sharing_violation_is_retried(self):
        path, _ = self._store_with_one_job()
        orig, calls = Path.read_text, []

        def flaky(self, *a, **k):
            calls.append(1)
            if len(calls) <= 3:
                raise PermissionError(13, "in use")
            return orig(self, *a, **k)

        Path.read_text = flaky
        try:
            store = BatchStore(path)
        finally:
            Path.read_text = orig
        self.assertEqual(len(store.jobs), 1)
        self.assertFalse(store.read_only)
        self.assertEqual(len(calls), 4)

    def test_overall_progress_and_counts(self):
        store = BatchStore(self.root / "q.json")
        jobs = self._jobs(1) + self._jobs(1)
        jobs[0].status = DONE
        jobs[1].status = RUNNING
        jobs[1].progress = 0.5
        store.add(jobs)
        counts = store.counts()
        self.assertEqual(counts[DONE], 1)
        self.assertEqual(counts[RUNNING], 1)
        self.assertAlmostEqual(store.overall_progress(), 0.75)


if __name__ == "__main__":
    unittest.main()
