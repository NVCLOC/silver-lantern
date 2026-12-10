"""Persistent desktop development queue.

Each queue entry is an immutable snapshot of what the user asked for: the
source exposures, the complete film settings, output format, output path and
the exact native-bridge arguments. The queue is stored as one atomically
replaced JSON document. A job that was running when the application stopped
is restored as ``interrupted``; Retry resubmits the same arguments, so the
native journal (registered fusion) resumes from its verified bands.

The runner does not process pixels and does not modify the native bridge. It
only plans with :mod:`desktop.darkroom.develop` and drives the existing
single-worker :class:`~desktop.darkroom.jobs.JobManager`.
"""

from __future__ import annotations

import copy
import json
import logging
import os
import threading
import time
import uuid
from dataclasses import dataclass, field, replace
from pathlib import Path
from typing import Iterable, Sequence

from . import develop, naming, paths
from .engine import Bridge
from .errors import ErrorDetail, explain
from .jobs import Job, JobManager
from .model import (
    DESKTOP_MAX_EXPOSURES, MODE_SEQUENCE, MODE_SINGLE, OUTPUT_DEVELOP, SOURCE_CR2, SOURCE_SLN,
    FilmSettings,
)

QUEUE_SCHEMA = "silver-lantern/batch-queue"
log = logging.getLogger(__name__)
QUEUE_VERSION = 1

QUEUED = "queued"
RUNNING = "running"
DONE = "done"
FAILED = "failed"
CANCELLED = "cancelled"
INTERRUPTED = "interrupted"
STATUSES = (QUEUED, RUNNING, DONE, FAILED, CANCELLED, INTERRUPTED)
TERMINAL = (DONE, FAILED, CANCELLED)

STATUS_LABELS = {
    QUEUED: "Queued",
    RUNNING: "Running",
    DONE: "Done",
    FAILED: "Failed",
    CANCELLED: "Cancelled",
    INTERRUPTED: "Interrupted",
}


class QueueError(ValueError):
    """A queue operation cannot be completed; the message is user-facing."""


@dataclass
class BatchExposure:
    path: str
    entry: int | None = None
    name: str = ""
    fingerprint: str = ""
    exif: dict = field(default_factory=dict)

    @property
    def filename(self) -> str:
        return self.name or Path(self.path).name

    def to_input(self) -> develop.DevelopInput:
        return develop.DevelopInput(
            path=Path(self.path), entry=self.entry, name=self.name,
            exif=dict(self.exif or {}), fingerprint=self.fingerprint,
        )

    def to_dict(self) -> dict:
        return {
            "path": self.path,
            "entry": self.entry,
            "name": self.name,
            "fingerprint": self.fingerprint,
            "exif": self.exif,
        }

    @classmethod
    def from_dict(cls, data: dict) -> "BatchExposure":
        return cls(
            path=str(data["path"]),
            entry=None if data.get("entry") is None else int(data["entry"]),
            name=str(data.get("name") or ""),
            fingerprint=str(data.get("fingerprint") or ""),
            exif=dict(data.get("exif") or {}),
        )

    @classmethod
    def from_exposure(cls, exposure) -> "BatchExposure":
        return cls(
            path=str(exposure.path),
            entry=exposure.entry,
            name=exposure.name or "",
            fingerprint=exposure.fingerprint,
            exif=dict(exposure.exif or {}),
        )


@dataclass
class BatchJob:
    id: str
    label: str
    settings: FilmSettings
    inputs: list[BatchExposure]
    source_kind: str
    output: str
    output_dir: str
    naming_pattern: str
    recipe_name: str = ""
    container: str = ""
    profile_path: str = ""
    project_seed: int = 1
    reference: int = 0
    calibration_args: list[str] = field(default_factory=list)
    work_root: str = ""
    args: list[str] = field(default_factory=list)
    cleanup: list[str] = field(default_factory=list)
    overwrite: bool = False
    status: str = QUEUED
    progress: float = 0.0
    stage: str = ""
    error: str = ""
    error_hint: str = ""
    log: list[str] = field(default_factory=list)
    result: dict | None = None
    note: str = ""
    attempts: int = 0
    created: float = field(default_factory=time.time)
    started: float | None = None
    finished: float | None = None
    output_existed_at_start: bool = False

    @property
    def format(self) -> str:
        return self.settings.format

    @property
    def count(self) -> int:
        return len(self.inputs)

    @property
    def fusion(self) -> str:
        if self.settings.mode != MODE_SEQUENCE or self.count < 2:
            return "blend"
        return self.settings.fusion

    @property
    def status_label(self) -> str:
        return STATUS_LABELS.get(self.status, self.status)

    @property
    def progress_text(self) -> str:
        if self.status == DONE:
            return "100%"
        if self.status in (FAILED, CANCELLED, INTERRUPTED):
            return f"{self.progress * 100:0.0f}%"
        return f"{self.progress * 100:0.0f}%" + (f" {self.stage}" if self.stage else "")

    @property
    def output_name(self) -> str:
        return Path(self.output).name if self.output else ""

    def to_dict(self) -> dict:
        return {
            "id": self.id,
            "label": self.label,
            "settings": self.settings.to_dict(),
            "inputs": [i.to_dict() for i in self.inputs],
            "source_kind": self.source_kind,
            "container": self.container,
            "output": self.output,
            "output_dir": self.output_dir,
            "naming_pattern": self.naming_pattern,
            "recipe_name": self.recipe_name,
            "profile_path": self.profile_path,
            "project_seed": self.project_seed,
            "reference": self.reference,
            "calibration_args": self.calibration_args,
            "work_root": self.work_root,
            "args": self.args,
            "cleanup": self.cleanup,
            "overwrite": self.overwrite,
            "status": self.status,
            "progress": self.progress,
            "stage": self.stage,
            "error": self.error,
            "error_hint": self.error_hint,
            "log": self.log[-40:],
            "result": self.result,
            "note": self.note,
            "attempts": self.attempts,
            "created": self.created,
            "started": self.started,
            "finished": self.finished,
            "output_existed_at_start": self.output_existed_at_start,
        }

    @classmethod
    def from_dict(cls, data: dict) -> "BatchJob":
        inputs = [BatchExposure.from_dict(x) for x in data.get("inputs") or []]
        if not inputs:
            raise QueueError("job has no inputs")
        status = str(data.get("status") or QUEUED)
        if status not in STATUSES:
            status = QUEUED
        return cls(
            id=str(data.get("id") or uuid.uuid4().hex[:12]),
            label=str(data.get("label") or "Development job"),
            settings=FilmSettings.from_dict(dict(data.get("settings") or {})),
            inputs=inputs,
            source_kind=str(data.get("source_kind") or SOURCE_CR2),
            container=str(data.get("container") or ""),
            output=str(data.get("output") or ""),
            output_dir=str(data.get("output_dir") or ""),
            naming_pattern=str(data.get("naming_pattern") or naming.DEFAULT_PATTERN),
            recipe_name=str(data.get("recipe_name") or ""),
            profile_path=str(data.get("profile_path") or ""),
            project_seed=int(data.get("project_seed") or 1),
            reference=int(data.get("reference") or 0),
            calibration_args=[str(a) for a in data.get("calibration_args") or []],
            work_root=str(data.get("work_root") or ""),
            args=[str(a) for a in data.get("args") or []],
            cleanup=[str(a) for a in data.get("cleanup") or []],
            overwrite=bool(data.get("overwrite", False)),
            status=status,
            progress=float(data.get("progress") or 0.0),
            stage=str(data.get("stage") or ""),
            error=str(data.get("error") or ""),
            error_hint=str(data.get("error_hint") or ""),
            log=[str(x) for x in data.get("log") or []],
            result=dict(data["result"]) if isinstance(data.get("result"), dict) else None,
            note=str(data.get("note") or ""),
            attempts=int(data.get("attempts") or 0),
            created=float(data.get("created") or time.time()),
            started=None if data.get("started") is None else float(data["started"]),
            finished=None if data.get("finished") is None else float(data["finished"]),
            output_existed_at_start=bool(data.get("output_existed_at_start", False)),
        )

    @classmethod
    def from_exposures(
        cls,
        exposures: Sequence[BatchExposure],
        *,
        settings: FilmSettings,
        recipe_name: str,
        source_kind: str,
        container: str,
        output: Path,
        output_dir: Path,
        naming_pattern: str,
        profile_path: str,
        project_seed: int,
        reference: int,
        calibration_args: Sequence[str],
        work_root: Path,
        overwrite: bool,
        label: str,
        args: Sequence[str],
        cleanup: Sequence[Path],
    ) -> "BatchJob":
        return cls(
            id=uuid.uuid4().hex[:12],
            label=label,
            settings=settings.validate(),
            inputs=list(exposures),
            source_kind=source_kind,
            container=container,
            output=str(output),
            output_dir=str(output_dir),
            naming_pattern=naming_pattern,
            recipe_name=recipe_name,
            profile_path=profile_path,
            project_seed=project_seed,
            reference=max(0, reference),
            calibration_args=[str(a) for a in calibration_args],
            work_root=str(work_root),
            args=[str(a) for a in args],
            cleanup=[str(a) for a in cleanup],
            overwrite=overwrite,
        )

    def spec(self) -> develop.DevelopSpec:
        return develop.DevelopSpec(
            inputs=tuple(i.to_input() for i in self.inputs),
            source_kind=self.source_kind,
            settings=self.settings,
            output=Path(self.output),
            project_seed=self.project_seed,
            profile_path=Path(self.profile_path) if self.profile_path else None,
            container=Path(self.container) if self.container else None,
            work_root=Path(self.work_root) if self.work_root else None,
            reference=self.reference,
            calibration_args=tuple(self.calibration_args),
        )

    def rebuild(self, bridge: Bridge, output: Path | None = None) -> None:
        spec = self.spec()
        if output is not None:
            spec = develop.with_output(spec, output)
        self.args = develop.build_args(bridge, spec)
        self.output = str(spec.output)
        self.cleanup = [str(p) for p in spec.cleanup()]

    def copy_for_requeue(self, bridge: Bridge, output: Path | None = None,
                         taken: Iterable[Path | str] = ()) -> "BatchJob":
        clone = copy.deepcopy(self)
        clone.id = uuid.uuid4().hex[:12]
        clone.created = time.time()
        clone.status = QUEUED
        clone.progress = 0.0
        clone.stage = ""
        clone.error = ""
        clone.error_hint = ""
        clone.log = []
        clone.result = None
        clone.note = ""
        clone.attempts = 0
        clone.started = None
        clone.finished = None
        clone.output_existed_at_start = False
        clone.work_root = str(default_work_root(clone.id))
        spec = clone.spec()
        chosen = Path(output) if output is not None else Path(clone.output)
        if not clone.overwrite:
            chosen = naming.unique_path(chosen, taken)
        spec = develop.with_output(spec, chosen)
        clone.args = [str(a) for a in develop.build_args(bridge, spec)]
        clone.output = str(chosen)
        clone.cleanup = [str(p) for p in spec.cleanup()]
        return clone


def default_work_root(job_id: str) -> Path:
    return paths.jobs_dir() / f"batch-{job_id}"


def naming_context(chunk: Sequence[BatchExposure], *, sequence_name: str, recipe_name: str,
                   settings: FilmSettings, index: int, total: int) -> naming.NamingContext:
    """Naming tokens for one job; the batch panel preview uses it too."""
    first = chunk[0]
    exif = first.exif or {}
    return naming.NamingContext.from_values(
        name=Path(first.filename).stem or Path(first.path).stem,
        sequence=sequence_name,
        recipe=recipe_name or Path(settings.profile).stem,
        profile=Path(settings.profile).stem,
        format=naming.extension_for_format(settings.format),
        captured_at=str(exif.get("captured_at") or ""),
        index=index,
        total=total,
        frames=len(chunk),
        fusion=settings.fusion if len(chunk) > 1 else "blend",
        camera=str(exif.get("model") or ""),
        iso=exif.get("iso"),
    )


def plan_jobs(
    bridge: Bridge,
    exposures: Sequence[BatchExposure],
    *,
    settings: FilmSettings,
    recipe_name: str,
    source_kind: str,
    container: Path | None,
    sequence_name: str,
    output_dir: Path,
    naming_pattern: str,
    group_size: int = 64,
    per_frame: bool = False,
    overwrite: bool = False,
    selected_key: str = "",
    calibration_args: Sequence[str] = (),
    profile_path: Path | None = None,
    total: int | None = None,
    index_offset: int = 0,
    taken_outputs: Sequence[Path | str] = (),
) -> list[BatchJob]:
    """Plan a group of development jobs without touching the queue or files.

    All jobs are validated and their bridge arguments built before the first
    one is added, so a bad setting cannot leave half a batch in the queue.
    """
    if not exposures:
        raise QueueError("no accepted exposures are available to queue")
    pattern = naming.validate_pattern(naming_pattern)
    output_dir = Path(output_dir)
    develop.prepare_output_dir(output_dir)
    source_kind = source_kind or SOURCE_CR2
    if source_kind not in (SOURCE_CR2, SOURCE_SLN):
        raise QueueError(f"unknown source kind {source_kind!r}")
    if source_kind == SOURCE_SLN and container is None:
        raise QueueError("the SLN container is missing")
    if source_kind == SOURCE_CR2 and container is not None:
        raise QueueError("a CR2 batch cannot carry an SLN container")

    size = max(1, min(int(group_size or 1), DESKTOP_MAX_EXPOSURES))
    chunks: list[list[BatchExposure]] = (
        [[e] for e in exposures] if per_frame else
        [list(exposures[i:i + size]) for i in range(0, len(exposures), size)]
    )
    if any(len(c) > DESKTOP_MAX_EXPOSURES for c in chunks):
        raise QueueError(f"a development job cannot hold more than {DESKTOP_MAX_EXPOSURES} exposures")
    total_jobs = int(total) if total is not None else len(chunks)
    profile = Path(profile_path) if profile_path else paths.profiles_dir() / settings.profile
    taken: list[Path] = [Path(p) for p in taken_outputs]
    jobs: list[BatchJob] = []
    for offset, chunk in enumerate(chunks):
        job_settings = FilmSettings.from_dict(settings.to_dict())
        job_settings.output = OUTPUT_DEVELOP
        job_settings.mode = MODE_SINGLE if len(chunk) == 1 else MODE_SEQUENCE
        if len(chunk) == 1:
            job_settings.fusion = "blend"
        job_settings = job_settings.validate()
        index = index_offset + offset + 1
        first = chunk[0]
        context = naming_context(chunk, sequence_name=sequence_name, recipe_name=recipe_name,
                                 settings=job_settings, index=index, total=total_jobs)
        file_name = naming.render_filename(pattern, context)
        output = output_dir / file_name
        if not overwrite:
            output = naming.unique_path(output, taken)
        taken.append(output)
        ref = 0
        for i, item in enumerate(chunk):
            if selected_key and item.fingerprint == selected_key:
                ref = i
                break
        else:
            ref = len(chunk) // 2
        seed = develop.seed_for(
            job_settings, [i.to_input() for i in chunk],
            job_settings.fusion if len(chunk) > 1 else "blend",
        )
        job_id = uuid.uuid4().hex[:12]
        work_root = default_work_root(job_id)
        label = first.filename if len(chunk) == 1 else (
            f"{first.filename} +{len(chunk) - 1}" if len(chunk) == 2 else
            f"{first.filename} … {chunk[-1].filename}")
        spec = develop.DevelopSpec(
            inputs=tuple(i.to_input() for i in chunk),
            source_kind=source_kind,
            settings=job_settings,
            output=output,
            project_seed=seed,
            profile_path=profile if job_settings.format != "dng" else None,
            container=container if source_kind == SOURCE_SLN else None,
            work_root=work_root,
            reference=ref,
            calibration_args=tuple(str(a) for a in calibration_args),
        )
        args = develop.build_args(bridge, spec)
        jobs.append(BatchJob.from_exposures(
            chunk, settings=job_settings, recipe_name=recipe_name,
            source_kind=source_kind, container=str(container or ""),
            output=output, output_dir=output_dir, naming_pattern=pattern,
            profile_path=str(profile), project_seed=seed, reference=ref,
            calibration_args=calibration_args, work_root=work_root,
            overwrite=overwrite, label=label, args=args, cleanup=spec.cleanup(),
        ))
    return jobs


def _retry_sharing(op, attempts: int = 40, delay: float = 0.025):
    """Run a file operation, retrying Windows sharing violations.

    Windows refuses to open or replace a file while another handle holds it
    without delete sharing (``PermissionError``). The UI reads the queue while
    the runner thread replaces it, so these failures are transient.
    """
    for i in range(attempts):
        try:
            return op()
        except PermissionError:
            if i == attempts - 1:
                raise
            time.sleep(delay)


class BatchStore:
    """Atomic JSON persistence for the queue, with interruption recovery."""

    def __init__(self, path: Path | None = None):
        self.path = Path(path) if path else paths.batch_queue_path()
        self.jobs: list[BatchJob] = []
        self.warnings: list[str] = []
        self.read_only = False
        self._lock = threading.RLock()
        self.load()

    # ---- persistence -----------------------------------------------------
    def load(self) -> None:
        self.jobs = []
        self.warnings = []
        if not self.path.is_file():
            return
        try:
            text = _retry_sharing(lambda: self.path.read_text(encoding="utf-8"))
        except FileNotFoundError:
            return
        except OSError as exc:
            # An I/O failure says nothing about the file's contents; never
            # quarantine a queue that could not be read.
            self.read_only = True
            self.warnings.append(f"the development queue could not be read: {exc}")
            return
        try:
            data = json.loads(text)
        except json.JSONDecodeError as exc:
            self._quarantine(f"queue file is unreadable: {exc}")
            return
        if not isinstance(data, dict) or data.get("schema") != QUEUE_SCHEMA:
            self._quarantine("queue file has an unknown schema")
            return
        try:
            version = int(data.get("version", QUEUE_VERSION))
        except (TypeError, ValueError):
            self._quarantine("queue version is not a number")
            return
        if version != QUEUE_VERSION:
            self._quarantine(f"queue version {version} is not supported")
            return
        for raw in data.get("jobs") or []:
            try:
                job = BatchJob.from_dict(raw)
            except (KeyError, TypeError, ValueError, QueueError) as exc:
                self.warnings.append(f"one queue entry was skipped: {exc}")
                continue
            if job.status in (RUNNING, QUEUED) and not job.args:
                job.status = INTERRUPTED
                job.stage = "interrupted"
                job.note = "The queue entry had no prepared command; retry rebuilds it."
            elif job.status == RUNNING:
                job.status = INTERRUPTED
                job.stage = "interrupted"
                job.note = ("The application stopped while this job was running. "
                            "Retry resumes from the saved journal where possible.")
            self.jobs.append(job)
        if any(j.status == INTERRUPTED for j in self.jobs):
            self.save()

    def _quarantine(self, reason: str) -> None:
        stamp = time.strftime("%Y%m%d-%H%M%S")
        target = self.path.with_name(f"{self.path.stem}.corrupt-{stamp}{self.path.suffix}")
        try:
            os.replace(self.path, target)
            self.warnings.append(f"{reason}; the old queue was kept as {target.name}.")
        except OSError:
            self.read_only = True
            self.warnings.append(f"{reason}; the queue was not loaded and is left untouched.")

    def save(self) -> None:
        if self.read_only:
            return
        self.path.parent.mkdir(parents=True, exist_ok=True)
        tmp = self.path.with_name(self.path.name + ".tmp")
        with self._lock:
            data = {
                "schema": QUEUE_SCHEMA,
                "version": QUEUE_VERSION,
                "saved_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
                "jobs": [j.to_dict() for j in self.jobs],
            }
            try:
                tmp.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n",
                               encoding="utf-8")
                _retry_sharing(lambda: os.replace(tmp, self.path))
            except OSError as exc:
                try:
                    tmp.unlink(missing_ok=True)
                except OSError:
                    pass
                self.warnings.append(f"could not save the development queue: {exc}")

    # ---- queries ---------------------------------------------------------
    def get(self, job_id: str) -> BatchJob | None:
        with self._lock:
            for job in self.jobs:
                if job.id == job_id:
                    return job
        return None

    def claimed_outputs(self) -> list[Path]:
        """Outputs that queued, running or interrupted jobs will still write."""
        with self._lock:
            return [Path(j.output) for j in self.jobs
                    if j.output and j.status in (QUEUED, RUNNING, INTERRUPTED)]

    def add(self, jobs: Iterable[BatchJob]) -> list[BatchJob]:
        added = list(jobs)
        with self._lock:
            self.jobs.extend(added)
            self.save()
        return added

    def remove(self, job_id: str) -> bool:
        with self._lock:
            for i, job in enumerate(self.jobs):
                if job.id == job_id:
                    del self.jobs[i]
                    self.save()
                    return True
        return False

    def clear_finished(self) -> int:
        with self._lock:
            before = len(self.jobs)
            self.jobs = [j for j in self.jobs if j.status not in TERMINAL]
            removed = before - len(self.jobs)
            if removed:
                self.save()
            return removed

    def counts(self) -> dict[str, int]:
        out = {status: 0 for status in STATUSES}
        with self._lock:
            jobs = list(self.jobs)
        for job in jobs:
            out[job.status] = out.get(job.status, 0) + 1
        return out

    def overall_progress(self) -> float:
        with self._lock:
            jobs = list(self.jobs)
        if not jobs:
            return 0.0
        total = 0.0
        for job in jobs:
            if job.status == DONE:
                total += 1.0
            elif job.status == RUNNING:
                total += max(0.0, min(1.0, job.progress))
            elif job.status in (FAILED, CANCELLED, INTERRUPTED):
                total += max(0.0, min(1.0, job.progress))
        return total / len(jobs)

    def pending(self) -> list[BatchJob]:
        with self._lock:
            return [j for j in self.jobs if j.status in (QUEUED, INTERRUPTED)]


class BatchRunner:
    """Drive queued batch jobs through the existing JobManager."""

    def __init__(self, bridge: Bridge, manager: JobManager, store: BatchStore,
                 on_change=None):
        self.bridge = bridge
        self.manager = manager
        self.store = store
        self.on_change = on_change
        self._map: dict[str, str] = {}      # JobManager id -> batch id
        self._lock = threading.RLock()
        self._closing = False
        self._last_save = 0.0

    # ---- UI-facing operations -------------------------------------------
    def add(self, jobs: Sequence[BatchJob], start: bool = True) -> list[BatchJob]:
        added = self.store.add(jobs)
        if start:
            self.resume([j.id for j in added])
        return added

    def resume(self, job_ids: Sequence[str] | None = None) -> int:
        """Submit queued/restored jobs; optionally only the named entries."""
        if self._closing:
            return 0
        wanted = set(job_ids) if job_ids is not None else None
        submitted = 0
        for job in list(self.store.jobs):
            if wanted is not None and job.id not in wanted:
                continue
            if job.status not in (QUEUED, INTERRUPTED):
                continue
            if self._manager_id(job.id) is not None:
                continue
            if not self._prepare(job):
                continue
            manager_job = self.manager.submit(
                "batch", job.label, job.args, cleanup=[Path(p) for p in job.cleanup])
            with self._lock:
                self._map[manager_job.id] = job.id
            job.status = QUEUED
            job.error = ""
            job.error_hint = ""
            job.stage = "queued"
            submitted += 1
        self.store.save()
        self._changed()
        return submitted

    def batch_for(self, manager_job_id: str) -> BatchJob | None:
        """Queue entry for a JobManager id (used by the UI while cancelling)."""
        with self._lock:
            batch_id = self._map.get(manager_job_id)
        return self.store.get(batch_id) if batch_id else None

    def cancel(self, job_id: str) -> bool:
        job = self.store.get(job_id)
        if job is None:
            return False
        manager_id = self._manager_id(job_id)
        if manager_id is not None:
            job.stage = "cancelling"
            self.store.save()
            self._changed()
            return self.manager.cancel(manager_id)
        if job.status in (QUEUED, INTERRUPTED):
            job.status = CANCELLED
            job.stage = "cancelled"
            job.error = ""
            job.error_hint = ""
            job.finished = time.time()
            self.store.save()
            self._changed()
            return True
        return False

    def cancel_all(self) -> int:
        count = 0
        for job in list(self.store.jobs):
            if job.status in (QUEUED, RUNNING, INTERRUPTED):
                if self.cancel(job.id):
                    count += 1
        return count

    def retry(self, job_id: str) -> BatchJob | None:
        job = self.store.get(job_id)
        if job is None:
            return None
        if job.status == RUNNING:
            raise QueueError("cancel the running job before retrying it")
        if job.status == QUEUED and self._manager_id(job.id) is not None:
            raise QueueError("this job is already queued")
        if job.status == DONE:
            clone = job.copy_for_requeue(self.bridge, taken=self.store.claimed_outputs())
            self.store.add([clone])
            self.resume([clone.id])
            return clone
        if job.status not in (FAILED, CANCELLED, INTERRUPTED, QUEUED):
            raise QueueError(f"{job.status_label} jobs cannot be retried")
        if not job.args:
            job.rebuild(self.bridge)
        job.status = QUEUED
        job.progress = 0.0
        job.stage = "queued"
        job.error = ""
        job.error_hint = ""
        job.log = []
        job.result = None
        job.started = None
        job.finished = None
        job.note = ""
        self.store.save()
        self.resume([job.id])
        return job

    def remove(self, job_id: str) -> bool:
        job = self.store.get(job_id)
        if job is None:
            return False
        if job.status == RUNNING:
            raise QueueError("cancel the running job before removing it")
        if self._manager_id(job_id) is not None:
            raise QueueError("this job is submitted; cancel it before removing it")
        return self.store.remove(job_id)

    # ---- event handling --------------------------------------------------
    def handle_event(self, manager_job: Job) -> bool:
        with self._lock:
            batch_id = self._map.get(manager_job.id)
        if batch_id is None:
            return False
        job = self.store.get(batch_id)
        if job is None:
            with self._lock:
                self._map.pop(manager_job.id, None)
            return True
        previous = job.status
        if manager_job.status in (QUEUED, RUNNING):
            if job.status == QUEUED and manager_job.status == RUNNING:
                job.started = job.started or time.time()
                job.attempts += 1
                job.output_existed_at_start = Path(job.output).exists() if job.output else False
            job.status = RUNNING if manager_job.status == RUNNING else QUEUED
            job.progress = max(0.0, min(1.0, float(manager_job.progress)))
            job.stage = manager_job.stage or ""
            if manager_job.status == RUNNING:
                self._persist_progress()
            if job.status != previous:
                self.store.save()
                self._changed()
            return True
        # terminal
        job.progress = max(0.0, min(1.0, float(manager_job.progress)))
        job.stage = manager_job.stage or ""
        job.finished = time.time()
        job.log = list(manager_job.log)
        if manager_job.status == DONE:
            out = Path(job.output)
            if not out.is_file() or out.stat().st_size <= 0:
                job.status = FAILED
                job.error = (f"the engine reported success, but the output {out} is missing "
                             "or empty")
                job.error_hint = ("Check the output folder and free space, then retry. "
                                  "No source file was modified.")
            else:
                job.status = DONE
                job.progress = 1.0
                job.stage = "done"
                job.result = manager_job.result
                job.error = ""
                job.error_hint = ""
        elif manager_job.status == FAILED:
            job.status = FAILED
            detail = explain(manager_job.error)
            job.error = manager_job.error
            job.error_hint = f"{detail.summary} {detail.hint}"
        elif manager_job.status == CANCELLED:
            # JobManager announces cancellation before the worker has
            # terminated the process and removed partial files. Keep the row
            # as "cancelling" until the final event (process is cleared then),
            # so the queue never reports a terminal state with a stray .part.
            if manager_job.process is not None:
                job.status = RUNNING
                job.stage = "cancelling"
                self.store.save()
                self._changed()
                return True
            job.status = INTERRUPTED if self._closing else CANCELLED
            job.stage = "interrupted" if self._closing else "cancelled"
            if self._closing:
                job.note = ("The application stopped while this job was running. "
                            "Retry resumes from the saved journal where possible.")
        else:
            job.status = FAILED
            job.error = f"unexpected job state {manager_job.status}"
        with self._lock:
            self._map.pop(manager_job.id, None)
        self.store.save()
        self._changed()
        return True

    def begin_close(self) -> None:
        """Mark the application as closing so cancellation becomes interruption."""
        self._closing = True

    def close(self) -> None:
        """Persist a truthful queue state when the application is closing."""
        self._closing = True
        for batch_id in list(self._map.values()):
            job = self.store.get(batch_id)
            if job is None:
                continue
            if job.status == RUNNING:
                out = Path(job.output) if job.output else None
                try:   # the output can vanish while we close; the queue must still save
                    st = out.stat() if out is not None and out.is_file() else None
                except OSError:
                    st = None
                if st is not None and st.st_size > 0:
                    mtime = st.st_mtime
                    if not job.output_existed_at_start or (job.started or 0) <= mtime + 1:
                        job.status = DONE
                        job.progress = 1.0
                        job.stage = "done"
                        job.note = ("The output was complete before the application closed.")
                        job.finished = time.time()
                        continue
                job.status = INTERRUPTED
                job.stage = "interrupted"
                job.note = ("The application stopped while this job was running. "
                            "Retry resumes from the saved journal where possible.")
            elif job.status == QUEUED:
                job.stage = "queued"
        self._map.clear()
        self.store.save()
        self._closing = False

    # ---- internals -------------------------------------------------------
    def _prepare(self, job: BatchJob) -> bool:
        if not job.args:
            try:
                job.rebuild(self.bridge)
            except (develop.DevelopError, OSError) as exc:
                self._fail(job, f"cannot prepare this job: {exc}")
                return False
        out = Path(job.output) if job.output else None
        if out is not None and out.exists() and not job.overwrite:
            if job.status == INTERRUPTED:
                try:
                    if out.is_file() and out.stat().st_size > 0:
                        job.status = DONE
                        job.progress = 1.0
                        job.stage = "done"
                        job.note = "The output was already complete; the job was marked done."
                        self.store.save()
                        self._changed()
                        return False
                except OSError:
                    pass
            chosen = naming.unique_path(out)
            try:
                job.rebuild(self.bridge, output=chosen)
                job.note = f"Output renamed to {chosen.name} to avoid replacing an existing file."
            except (develop.DevelopError, OSError) as exc:
                self._fail(job, f"cannot choose a free output name: {exc}")
                return False
        try:
            develop.prepare_output_dir(Path(job.output_dir)) if job.output_dir else None
        except develop.DevelopError as exc:
            self._fail(job, str(exc))
            return False
        if job.work_root:
            try:
                Path(job.work_root).mkdir(parents=True, exist_ok=True)
            except OSError as exc:
                self._fail(job, f"cannot create the job work folder: {exc}")
                return False
        return True

    def _fail(self, job: BatchJob, message: str) -> None:
        detail: ErrorDetail = explain(message)
        job.status = FAILED
        job.error = message
        job.error_hint = f"{detail.summary} {detail.hint}"
        job.finished = time.time()
        self.store.save()
        self._changed()

    def _manager_id(self, batch_id: str) -> str | None:
        with self._lock:
            for manager_id, mapped in self._map.items():
                if mapped == batch_id:
                    return manager_id
        return None

    def _persist_progress(self) -> None:
        now = time.time()
        if now - self._last_save >= 1.0:
            self._last_save = now
            self.store.save()
            self._changed()

    def _changed(self) -> None:
        if self.on_change:
            try:
                self.on_change()
            except Exception:
                log.exception("queue change callback failed")


def queue_context(job: BatchJob) -> dict:
    """Read-only description used by the details dialog and tests."""
    return {
        "id": job.id,
        "label": job.label,
        "status": job.status_label,
        "recipe": job.recipe_name,
        "frames": job.count,
        "format": job.format,
        "fusion": job.fusion,
        "output": job.output,
        "output_dir": job.output_dir,
        "naming_pattern": job.naming_pattern,
        "work_root": job.work_root,
        "attempts": job.attempts,
        "error": job.error,
        "error_hint": job.error_hint,
        "log": list(job.log),
        "note": job.note,
        "settings": job.settings.to_dict(),
    }
