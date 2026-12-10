"""Single-worker job queue around the native bridge.

All long-running work (cache preparation, preview rendering, full development)
runs in one subprocess at a time so the desktop stays responsive and memory is
predictable. Cancelling terminates the bridge process; partial ``.part``
outputs are removed.
"""

from __future__ import annotations

import copy
import json
import logging
import queue
import subprocess
import threading
import time
import uuid
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Sequence

from .engine import Bridge, EngineError
from .errors import explain

log = logging.getLogger(__name__)


@dataclass
class Job:
    kind: str
    label: str
    args: list[str]
    cleanup: list[Path] = field(default_factory=list)
    id: str = field(default_factory=lambda: uuid.uuid4().hex[:12])
    status: str = "queued"          # queued | running | done | failed | cancelled
    progress: float = 0.0
    stage: str = ""
    result: dict | None = None
    error: str = ""
    error_hint: str = ""
    log: list[str] = field(default_factory=list)
    process: object | None = None
    cancelled: bool = False
    counted: bool = False            # removed from the outstanding count once
    created: float = field(default_factory=time.time)
    finished: float | None = None

    def to_dict(self) -> dict:
        return {
            "id": self.id,
            "kind": self.kind,
            "label": self.label,
            "status": self.status,
            "progress": self.progress,
            "stage": self.stage,
            "result": self.result,
            "error": self.error,
            "error_hint": self.error_hint,
            "log": self.log[-40:],
        }


class JobManager:
    def __init__(self, bridge: Bridge, on_event: Callable[[Job], None] | None = None):
        self.bridge = bridge
        self.on_event = on_event
        self._queue: queue.Queue[Job] = queue.Queue()
        self._active: Job | None = None
        self._pending: dict[str, Job] = {}
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self._outstanding = 0
        self._delivering = 0
        self._thread = threading.Thread(target=self._run, name="darkroom-jobs", daemon=True)
        self._thread.start()

    # ---- public API ------------------------------------------------------
    def submit(self, kind: str, label: str, args: Sequence[str], cleanup: Sequence[Path] = ()) -> Job:
        job = Job(kind=kind, label=label, args=[str(a) for a in args],
                  cleanup=[Path(p) for p in cleanup])
        with self._lock:
            self._outstanding += 1
            self._pending[job.id] = job
        self._queue.put(job)
        self._emit(job)
        return job

    def busy(self) -> bool:
        with self._lock:
            return self._outstanding > 0

    def active(self) -> Job | None:
        with self._lock:
            return self._active

    def cancel_current(self) -> bool:
        with self._lock:
            job = self._active
        if job is None:
            return False
        return self.cancel(job.id)

    def cancel(self, job_id: str) -> bool:
        """Cancel one queued or running job by id; leave every other job alone."""
        queued = False
        proc = None
        with self._lock:
            if self._active is not None and self._active.id == job_id:
                job = self._active
                proc = job.process
            else:
                job = self._pending.get(job_id)
                if job is None:
                    return False
                self._pending.pop(job_id, None)
                queued = True
        job.cancelled = True
        job.status = "cancelled"
        job.stage = "cancelled"
        job.finished = time.time()
        if queued:
            self._cleanup(job)
            self._finish_and_emit(job)
            return True
        if proc is not None:
            try:
                proc.terminate()
            except OSError:
                pass
        self._emit(job)
        return True

    def cancel_all(self) -> None:
        self.cancel_current()
        while True:
            try:
                job = self._queue.get_nowait()
            except queue.Empty:
                break
            if isinstance(job, _Sentinel):
                break
            job.cancelled = True
            job.status = "cancelled"
            job.stage = "cancelled"
            job.finished = time.time()
            with self._lock:
                self._pending.pop(job.id, None)
            self._cleanup(job)
            self._finish_and_emit(job)

    def shutdown(self, timeout: float = 5.0) -> None:
        self._stop.set()
        self.cancel_all()
        # Wake the worker if it is waiting for a queue item.
        self._queue.put(_Sentinel())
        self._thread.join(timeout=timeout)

    def wait_idle(self, timeout: float = 30.0) -> bool:
        deadline = time.time() + timeout
        while time.time() < deadline:
            with self._lock:
                if self._outstanding == 0 and self._delivering == 0:
                    return True
            time.sleep(0.02)
        return False

    def _finish_and_emit(self, job: Job) -> None:
        """Retire a terminal job and deliver its event.

        ``busy()`` turns false before the event is delivered, so a listener
        that checks it sees the manager idle. ``wait_idle()`` also waits for
        the delivery, so its caller observes everything the listener did with
        the terminal event (for example, the batch queue persisting it).
        """
        with self._lock:
            self._delivering += 1
        try:
            self._finish(job)
            self._emit(job)
        finally:
            with self._lock:
                self._delivering -= 1

    def _finish(self, job: Job) -> None:
        with self._lock:
            if job.counted:
                return
            job.counted = True
            self._outstanding = max(0, self._outstanding - 1)

    # ---- worker ----------------------------------------------------------
    def _run(self) -> None:
        while not self._stop.is_set():
            job = self._queue.get()
            if isinstance(job, _Sentinel):
                break
            with self._lock:
                self._pending.pop(job.id, None)
                self._active = job
            if job.cancelled:
                with self._lock:
                    self._active = None
                self._finish(job)
                continue
            self._run_job(job)

    def _run_job(self, job: Job) -> None:
        with self._lock:
            self._active = job
        job.status = "running"
        job.stage = "start"
        self._emit(job)
        proc = None
        result = None
        error = ""
        rc = -1
        log: list[str] = []
        try:
            proc = self.bridge.start(job.args)
            job.process = proc
            assert proc.stdout is not None
            if job.cancelled:
                # Cancel may have raced the Popen startup (the UI can press
                # Cancel before ``process`` exists). Kill it before entering
                # the blocking stdout loop so the job cannot run to completion.
                try:
                    proc.terminate()
                except OSError:
                    pass
            else:
                for raw in proc.stdout:
                    line = raw.rstrip("\r\n")
                    if line.startswith("PROGRESS "):
                        parts = line.split(" ", 2)
                        try:
                            job.progress = max(0.0, min(1.0, float(parts[1])))
                        except (IndexError, ValueError):
                            pass
                        job.stage = parts[2] if len(parts) > 2 else ""
                        self._emit(job)
                    elif line.startswith("OK "):
                        try:
                            result = json.loads(line[3:])
                        except json.JSONDecodeError:
                            error = "bridge returned malformed JSON"
                    elif line.startswith("ERR "):
                        error = line[4:]
                    elif line:
                        log.append(line)
                    if job.cancelled:
                        break
            if job.cancelled:
                # the bridge may ignore SIGTERM; never block the worker on it
                try:
                    proc.terminate()
                except OSError:
                    pass
                try:
                    rc = proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    try:
                        proc.kill()
                    except OSError:
                        pass
                    rc = proc.wait()
            else:
                rc = proc.wait()
        except (OSError, EngineError) as exc:
            error = str(exc)
            if proc is not None:
                try:
                    proc.terminate()
                    proc.wait(timeout=2)
                except (OSError, subprocess.TimeoutExpired):
                    pass
        finally:
            try:
                if proc is not None and proc.stdout is not None:
                    proc.stdout.close()
            except OSError:
                pass
            job.process = None
            job.log = log[-40:]

        if job.cancelled:
            job.status = "cancelled"
            job.stage = "cancelled"
            self._cleanup(job)
        elif error:
            job.status = "failed"
            job.error = error
            detail = explain(error)
            job.error_hint = f"{detail.summary} {detail.hint}"
            self._cleanup(job)
        elif rc != 0:
            job.status = "failed"
            job.error = "bridge exited %s%s" % (rc, (": " + "\n".join(log[-6:])) if log else "")
            detail = explain(job.error)
            job.error_hint = f"{detail.summary} {detail.hint}"
            self._cleanup(job)
        elif result is None:
            job.status = "failed"
            job.error = "bridge returned no result"
            self._cleanup(job)
        else:
            job.status = "done"
            job.progress = 1.0
            job.stage = "done"
            job.result = result
        job.finished = time.time()
        with self._lock:
            self._active = None
            self._pending.pop(job.id, None)
        self._finish_and_emit(job)

    def _cleanup(self, job: Job) -> None:
        for path in job.cleanup:
            try:
                if path.exists():
                    path.unlink()
            except OSError:
                pass

    def _emit(self, job: Job) -> None:
        if self.on_event:
            try:
                self.on_event(copy.copy(job))
            except Exception:
                log.exception("job event callback failed")


class _Sentinel:
    pass
