from __future__ import annotations

import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

from desktop.darkroom.jobs import JobManager


def _wait_for(condition, timeout: float = 5.0) -> None:
    deadline = time.monotonic() + timeout
    while not condition():
        if time.monotonic() > deadline:
            raise AssertionError("timed out waiting for the job state")
        time.sleep(0.01)


class _FakeBridge:
    def __init__(self, code: str):
        self.code = code

    def start(self, args):
        return subprocess.Popen(
            [sys.executable, "-u", "-c", self.code],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        )


class JobTests(unittest.TestCase):
    def test_progress_and_success(self):
        code = (
            "import sys,time\n"
            "print('PROGRESS 0.25 develop', flush=True)\n"
            "time.sleep(0.05)\n"
            "print('PROGRESS 0.90 encode', flush=True)\n"
            "print('OK {\"width\": 10, \"height\": 20}', flush=True)\n"
        )
        events = []
        m = JobManager(_FakeBridge(code), on_event=events.append)
        j = m.submit("test", "success", [])
        self.assertTrue(m.wait_idle(5.0))
        m.shutdown()
        self.assertEqual(j.status, "done")
        self.assertEqual(j.result["width"], 10)
        self.assertGreaterEqual(j.progress, 0.9)
        self.assertTrue(any(e.status == "running" for e in events))

    def test_error_is_reported(self):
        code = "print('ERR expected failure', flush=True)\n"
        m = JobManager(_FakeBridge(code))
        j = m.submit("test", "failure", [])
        self.assertTrue(m.wait_idle(5.0))
        m.shutdown()
        self.assertEqual(j.status, "failed")
        self.assertIn("expected failure", j.error)

    def test_cancel_specific_queued_job_leaves_the_running_job_alone(self):
        code = "import time\nprint('PROGRESS 0.1 work', flush=True)\ntime.sleep(0.4)\nprint('OK {\"ok\": 1}', flush=True)\n"
        events = []
        m = JobManager(_FakeBridge(code), on_event=events.append)
        first = m.submit("test", "first", [])
        second = m.submit("test", "second", [])
        _wait_for(lambda: first.status == "running")
        self.assertTrue(m.cancel(second.id))
        self.assertFalse(m.cancel("does-not-exist"))
        self.assertTrue(m.wait_idle(5.0))
        m.shutdown()
        self.assertEqual(first.status, "done")
        self.assertEqual(second.status, "cancelled")
        self.assertTrue(any(e.id == second.id and e.status == "cancelled" for e in events))

    def test_cancel_by_id_stops_the_running_job(self):
        code = "import time\nprint('PROGRESS 0.1 work', flush=True)\ntime.sleep(30)\n"
        m = JobManager(_FakeBridge(code))
        job = m.submit("test", "running", [])
        _wait_for(lambda: job.progress >= 0.1)      # the process is up and reporting
        self.assertTrue(m.cancel(job.id))
        self.assertTrue(m.wait_idle(5.0))
        m.shutdown()
        self.assertEqual(job.status, "cancelled")

    def test_cancel_terminates_and_cleans_partial_output(self):
        with tempfile.TemporaryDirectory() as td:
            part = Path(td) / "out.jpg.part"
            part.write_bytes(b"partial")
            code = "import time\nprint('PROGRESS 0.1 develop', flush=True)\ntime.sleep(30)\n"
            m = JobManager(_FakeBridge(code))
            j = m.submit("test", "cancel", [], cleanup=[part])
            _wait_for(lambda: j.progress >= 0.1)
            self.assertTrue(m.cancel_current())
            self.assertTrue(m.wait_idle(5.0))
            m.shutdown()
            self.assertEqual(j.status, "cancelled")
            self.assertFalse(part.exists())

    def test_cancel_during_process_startup_cannot_leave_a_runner_behind(self):
        class SlowStartBridge:
            def start(self, args):
                time.sleep(0.25)
                return subprocess.Popen(
                    [sys.executable, "-u", "-c",
                     "import time\nprint('PROGRESS 0.05 start', flush=True)\ntime.sleep(30)\n"],
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                )

        m = JobManager(SlowStartBridge())
        j = m.submit("test", "startup-race", [])
        _wait_for(lambda: j.status == "running")  # active, but start() is still sleeping
        self.assertTrue(m.cancel(j.id))
        self.assertTrue(m.wait_idle(5.0))
        m.shutdown()
        self.assertEqual(j.status, "cancelled")
