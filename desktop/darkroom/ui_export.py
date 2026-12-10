"""Export actions and background job event handling for DarkroomApp."""

from __future__ import annotations

import queue
import uuid
from pathlib import Path
import tkinter as tk
from tkinter import filedialog, messagebox

from . import calibration as calibration_mod
from . import develop
from . import paths
from . import processing
from .batch import RUNNING
from .jobs import Job
from .model import (
    HIGH_PRECISION_FORMATS, MODE_SEQUENCE, OUTPUT_SLN, SOURCE_SLN, Exposure,
)


class ExportJobsMixin:
    """Export, SLN packaging, and job lifecycle handlers for DarkroomApp."""

    def export(self) -> None:
        active = self.project.active()
        if not active:
            messagebox.showinfo("Develop", "No accepted exposures are selected for development.")
            return
        s = self.project.settings
        output = self.project.effective_output()
        if output == OUTPUT_SLN:
            self.export_sln(active)
            return
        sln = self.project.source_kind == SOURCE_SLN
        if not sln and output is None:
            messagebox.showerror("Develop & Export", self.policy_var.get())
            return
        fusion = s.fusion if s.mode == MODE_SEQUENCE else "blend"
        try:
            processing.plan_for(processing.ProcessingRequest(
                exposures=tuple(e.path for e in active),
                settings={"source": self.project.source_kind, "fusion": fusion}))
        except ValueError as exc:
            messagebox.showerror("Develop & Export", str(exc))
            return
        high_precision = s.format in HIGH_PRECISION_FORMATS
        if high_precision and s.mode == MODE_SEQUENCE and s.fusion in ("denoise", "superres"):
            messagebox.showerror(
                "Develop & Export",
                "The 16-bit export supports the linear blend and HDR reconstruction. "
                "Choose blend or HDR, or select JPEG / 8-bit TIFF for registered "
                "denoise or super-resolution.")
            return
        if high_precision and s.format == "tiff16" and s.film_engine == "legacy":
            messagebox.showerror(
                "Develop & Export",
                "The legacy film renderer is 8-bit. Choose the advanced film engine for "
                "16-bit TIFF, or export JPEG / 8-bit TIFF.")
            return
        # Refuse before the save dialog: a bad override or a calibration that
        # cannot load must not be exported silently without its settings.
        if fusion == "hdr":
            message = develop.exposures_error(s.exposures, len(active))
            if message:
                messagebox.showerror("Develop & Export", message)
                return
        try:
            calibration = self._calibration_args_strict(active)
        except calibration_mod.CalibrationError as exc:
            messagebox.showerror(
                "Sensor calibration",
                f"The selected sensor calibration could not be applied, so nothing was "
                f"exported: {exc}\n\nChoose a valid profile.json in the Film tab, or clear "
                "the calibration.")
            return
        ext = {"jpeg": ".jpg", "tiff": ".tif", "tiff16": ".tif", "dng": ".dng"}[s.format]
        first = active[0]
        suffix = "_16bit" if high_precision else Path(s.profile).stem
        default = f"{first.path.stem}{suffix}{ext}"
        path = filedialog.asksaveasfilename(
            title="Develop and export",
            defaultextension=ext,
            initialdir=str(first.path.parent),
            initialfile=default,
            filetypes=(("TIFF image", "*.tif *.tiff"), ("Linear DNG", "*.dng"),
                       ("JPEG image", "*.jpg *.jpeg")),
        )
        if not path:
            return
        out = Path(path)
        # The file must carry the suffix of the chosen format, not just any known one.
        known = {"jpeg": (".jpg", ".jpeg"), "tiff": (".tif", ".tiff"),
                 "tiff16": (".tif", ".tiff"), "dng": (".dng",)}[s.format]
        if out.suffix.lower() not in known:
            out = out.with_suffix(ext)
        if out.exists() and not messagebox.askyesno("Overwrite", f"{out.name} already exists. Replace it?"):
            return
        profile = None
        if not (high_precision and s.format == "dng"):
            try:
                profile = self.catalog.get(s.profile)
            except Exception as exc:
                messagebox.showerror("Film profile", str(exc))
                return
        job_id = uuid.uuid4().hex[:12]
        preview_out: Path | None = (
            None if (high_precision and s.format == "dng")
            else paths.cache_dir() / f"output-{job_id}.ppm")
        pmax_w, pmax_h = self._preview_bounds()
        selected = self.project.selected_exposure()
        reference = active.index(selected) if selected in active else len(active) // 2
        paths.jobs_dir().mkdir(parents=True, exist_ok=True)
        spec = develop.DevelopSpec(
            inputs=tuple(develop.DevelopInput(
                path=e.path, entry=e.entry, name=e.filename, exif=e.exif,
                fingerprint=e.fingerprint) for e in active),
            source_kind=self.project.source_kind,
            settings=s,
            output=out,
            project_seed=self.project.seed(),
            profile_path=profile.path if profile else None,
            container=self.project.container if sln else None,
            preview_out=preview_out,
            preview_w=pmax_w,
            preview_h=pmax_h,
            work_root=paths.jobs_dir(),
            reference=reference,
            calibration_args=tuple(calibration),
        )
        # The queue validates in build_args; Export must refuse the same plans.
        try:
            develop.validate(spec)
        except develop.DevelopError as exc:
            messagebox.showerror("Develop & Export", str(exc))
            return
        self._cancel_preview_work()
        args = develop.bridge_args(self.bridge, spec)
        job = self.manager.submit(
            "develop", f"Developing {len(active)} exposure(s)", args, cleanup=spec.cleanup(),
        )
        self._job_meta[job.id] = {
            "kind": "develop", "output": str(out),
            "preview_out": "" if preview_out is None else str(preview_out),
            "format": s.format, "count": len(active), "fusion": fusion,
            "high_precision": high_precision,
        }
        self._set_busy(True)
        if high_precision:
            what = "HDR reconstruction" if fusion == "hdr" else "linear blend"
            film = ("scene-linear DNG (LUT and film bypassed)" if s.format == "dng"
                    else "16-bit sRGB with optional LUT and advanced film")
            self.status_var.set(
                f"Exporting {len(active)} exposure(s) at 16 bits ({what}; {film}) → {out}")
        else:
            self.status_var.set(f"Developing {len(active)} exposure(s) with {profile.name} → {out}")
        self.stage_var.set("develop")

    def export_sln(self, active: list[Exposure]) -> None:
        first = active[0]
        path = filedialog.asksaveasfilename(
            title="Export SLN container", defaultextension=".sln",
            initialdir=str(first.path.parent), initialfile=f"{first.path.stem}-x{len(active)}.sln",
            filetypes=(("SLN container", "*.sln"),),
        )
        if not path:
            return
        out = Path(path)
        if out.suffix.lower() != ".sln":
            out = out.with_suffix(".sln")
        if out.exists() and not messagebox.askyesno("Overwrite", f"{out.name} already exists. Replace it?"):
            return
        job = self.manager.submit(
            "sln-export", f"Exporting {len(active)} exposure(s) to {out.name}",
            self.bridge.sln_export_args([e.path for e in active], out),
            cleanup=[Path(str(out) + ".part")],
        )
        self._job_meta[job.id] = {"kind": "sln-export", "output": str(out), "count": len(active)}
        self._set_busy(True)
        self.status_var.set(f"Exporting {len(active)} exposure(s) to {out} (originals are copied byte-exact).")

    def _open_container(self, path: Path) -> None:
        """Replace the session with the container's entries, keeping the film settings."""
        if self.manager.busy():
            self.status_var.set("Finish or cancel the running job before opening another container.")
            return
        if self.project.exposures:
            self._reset_project(settings=self.project.settings)
        self.import_paths([path])

    def cancel_job(self) -> None:
        if self.manager.cancel_current():
            self.status_var.set("Cancelling job — partial output will be removed…")
            self.stage_var.set("cancelling")
        else:
            self.status_var.set("No active job.")

    # --------------------------------------------------------------- jobs
    def _job_event(self, job: Job) -> None:
        self._events.put(job)

    def _drain_events(self) -> None:
        if self._closing:
            return
        try:
            while True:
                job = self._events.get_nowait()
                self._handle_job(job)
        except queue.Empty:
            pass
        self._drain_after = self.root.after(100, self._drain_events)

    def _handle_job(self, job: Job) -> None:
        if self.batch_runner.handle_event(job):
            batch_job = self.batch_runner.batch_for(job.id)
            cancelling = (job.status == "cancelled" and batch_job is not None
                          and batch_job.status == RUNNING)
            self.progress["value"] = max(0.0, min(1.0, job.progress)) * 100.0
            self.progress_label.configure(
                text=f"{job.progress * 100:0.0f}%  {job.stage or ''}".rstrip())
            self.stage_var.set(job.stage or "batch")
            if job.status == "done":
                self.status_var.set(
                    f"Batch job complete: {job.label} ({job.result.get('width', '?')}x"
                    f"{job.result.get('height', '?')})" if job.result else
                    f"Batch job complete: {job.label}")
                self.progress["value"] = 100.0
                self.progress_label.configure(text="done")
            elif job.status == "failed":
                self.status_var.set(f"Batch job failed: {job.label} — press Details in the queue.")
            elif job.status == "cancelled" and not cancelling:
                self.status_var.set(f"Batch job cancelled: {job.label}.")
            elif cancelling:
                self.status_var.set(f"Cancelling {job.label} — removing partial output…")
            self._set_busy(self.manager.busy())
            if not self.manager.busy():
                self.stage_var.set("idle")
                self._update_info()
            return
        if job.status == "running":
            self.progress["value"] = job.progress * 100.0
            self.progress_label.configure(text=f"{job.progress * 100:0.0f}%  {job.stage}")
            self.stage_var.set(job.stage or "working")
            return
        if job.status == "queued":
            self.stage_var.set("queued")
            return

        meta = self._job_meta.pop(job.id, {})
        kind = meta.get("kind") or job.kind
        self.progress["value"] = 100.0 if job.status == "done" else 0.0
        self.progress_label.configure(
            text="done" if job.status == "done" else job.status
        )

        if kind == "thumb":
            e = self.project.get(meta.get("fingerprint", ""))
            if job.status == "done" and e is not None:
                self._load_thumb(e, Path(meta.get("thumb", "")))
        elif kind == "cache":
            self._queued_cache.discard(meta.get("fingerprint", ""))
            e = self.project.get(meta.get("fingerprint", ""))
            if job.status == "done" and e is not None:
                e.cache_path = meta.get("cache", "")
                e.status = "ready"
                e.error = ""
                self._make_thumb(e)
                self._refresh_tree(self.project.selected)
                self._update_summary()
                if self._pending_inspect is not None and self.project.ready:
                    inspect = self._pending_inspect
                    self._pending_inspect = None
                    self.root.after(50, lambda: self._request_preview(inspect))
            elif job.status == "failed" and e is not None:
                e.status = "error"
                e.error = job.error
                self._pending_inspect = None
                self._refresh_tree(self.project.selected)
                hint = getattr(job, "error_hint", "")
                self.status_var.set(f"Cache failed for {e.filename}: {job.error}"
                                    + (f" — {hint}" if hint else ""))
            elif job.status == "cancelled" and e is not None:
                e.status = "pending"
        elif kind == "preview":
            current = job.id == self._preview_job_id
            if current:
                self._preview_inflight = False
                self._preview_job_id = None
                self._preview_current_key = ""
            if job.status == "done" and current:
                self._show_preview_file(meta.get("preview_out", ""), meta.get("before_out"))
                r = job.result or {}
                if meta.get("inspect"):
                    text = (f"Inspection ready ({r.get('width')}x{r.get('height')}, "
                            f"single exposure).")
                else:
                    text = (f"Preview ready ({r.get('width')}x{r.get('height')}, "
                            f"{r.get('frames')} frame(s)).")
                if r.get("registered"):
                    moving = sum(int(x.get("moving_tiles") or 0)
                                 for x in r.get("registration") or [])
                    text = (f"Registered preview ({r.get('frames_used')}/{r.get('frames')} frames"
                            + (", cached transforms" if r.get("cached") else ", transforms cached")
                            + (f", {moving} motion tile(s) masked" if moving else "")
                            + f"; {r.get('width')}x{r.get('height')}).")
                self.status_var.set(text)
            elif job.status == "failed" and current:
                if self._pending_inspect is None:
                    hint = getattr(job, "error_hint", "")
                    self.status_var.set(f"Preview failed: {job.error}")
                    messagebox.showerror("Preview", job.error + (f"\n\n{hint}" if hint else ""))
            elif job.status == "cancelled" and current:
                if self._pending_inspect is None:
                    self.status_var.set("Preview cancelled.")
            if self._pending_inspect is not None:
                inspect = self._pending_inspect
                self._pending_inspect = None
                self.root.after(0, lambda: self._request_preview(inspect))
        elif kind == "develop":
            if job.status == "done":
                out = meta.get("output", "")
                self.last_output = out
                self.output_var.set(f"Last export: {Path(out).name}")
                preview = meta.get("preview_out", "")
                if preview:
                    self._show_preview_file(preview, resizable=False)
                r = job.result or {}
                text = (f"Exported {out} ({r.get('width')}x{r.get('height')}, "
                        f"{r.get('frames')} frame(s), {str(r.get('format', '')).upper()}")
                if r.get("fusion") in ("denoise", "superres", "hdr"):
                    excluded = [f"#{x['source'] + 1}: {x['reason']}" for x in r.get("registration", [])
                                if not x.get("used") and x.get("reason")]
                    text += f", {r['fusion']}"
                    if r.get("frames_used") is not None:
                        text += f", {r['frames_used']} registered"
                        if excluded:
                            text += f", excluded {', '.join(excluded)}"
                    if r.get("bands_resumed"):
                        text += f", {r['bands_resumed']} band(s) resumed"
                    if r["fusion"] == "hdr":
                        hdr = r.get("hdr") or {}
                        if hdr.get("tonemap"):
                            text += f", {hdr['tonemap']} tone map"
                        if r.get("format") == "dng" and hdr.get("dng_baseline_ev") is not None:
                            text += f", BaselineExposure {hdr['dng_baseline_ev']:+.2f} EV"
                sr = r.get("sr_backend") or {}
                if r.get("fusion") == "superres" and sr:
                    if sr.get("used") == "vulkan":
                        text += f", Vulkan ({sr.get('device') or 'GPU'})"
                    elif sr.get("used") == "cpu":
                        text += ", CPU"
                        if sr.get("requested") in ("auto", "vulkan") and sr.get("fallback_reason"):
                            text += f" (GPU fallback: {sr['fallback_reason']})"
                if r.get("bits") == 16:
                    rss = int((r.get("memory") or {}).get("peak_rss", 0))
                    text += f", 16-bit {r.get('encoding', '')} data"
                    if rss:
                        text += f", {rss / (1 << 20):.1f} MiB peak RSS"
                self.status_var.set(text + ").")
                self.stage_var.set("exported")
            elif job.status == "failed":
                self.status_var.set(f"Develop failed: {job.error}")
                hint = getattr(job, "error_hint", "")
                messagebox.showerror("Develop & Export",
                                     job.error + (f"\n\n{hint}" if hint else ""))
            elif job.status == "cancelled":
                resumable = meta.get("fusion") in ("denoise", "superres")
                self.status_var.set("Develop cancelled — no output was written."
                                    + (" Finished bands are kept; exporting again resumes." if resumable else ""))
                self.stage_var.set("cancelled")
        elif kind in ("sln-export", "sln-recover"):
            out = Path(meta.get("output", ""))
            if job.status == "done":
                r = job.result or {}
                self.status_var.set(f"Wrote {out} ({r.get('count')} exposure(s), verified).")
                if kind == "sln-recover" or messagebox.askyesno(
                    "SLN container exported",
                    f"{out.name} holds {r.get('count')} verified exposure(s).\n\n"
                    "Open it now for desktop development (registration, denoise, super-resolution)?",
                ):
                    self._open_container(out)
            elif job.status == "failed":
                self.status_var.set(f"{kind} failed: {job.error}")
                messagebox.showerror("SLN container", job.error)
            elif job.status == "cancelled":
                self.status_var.set("Cancelled — no container was written.")

        self._set_busy(self.manager.busy())
        if not self.manager.busy():
            self.stage_var.set("idle")
            self._update_info()

    def _set_busy(self, busy: bool) -> None:
        state = tk.DISABLED if busy else tk.NORMAL
        for b in self._buttons:
            try:
                b.configure(state=state)
            except tk.TclError:
                pass
        self.cancel_button.configure(state=tk.NORMAL if busy else tk.DISABLED)

