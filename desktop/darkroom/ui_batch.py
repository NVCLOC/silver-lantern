"""Persistent development-queue dock.

The dock owns presentation only: planning is in :mod:`darkroom.batch` and
:mod:`darkroom.develop`, persistence in :class:`BatchStore`, and process work
in the existing single-worker :class:`JobManager`. Every queued row keeps its
own recipe snapshot, output path and naming context.
"""

from __future__ import annotations

import tkinter as tk
from pathlib import Path
from tkinter import filedialog, messagebox, ttk

from . import batch, naming, theme
from .batch import (
    BatchExposure, BatchJob, CANCELLED, DONE, FAILED, INTERRUPTED,
    QUEUED, RUNNING, queue_context,
)
from .model import FilmSettings

FORMAT_LABELS = {
    "jpeg": "JPEG",
    "tiff": "TIFF (8-bit)",
    "tiff16": "TIFF (16-bit, experimental)",
    "dng": "Linear DNG (16-bit, experimental)",
}
FORMAT_BY_LABEL = {label: value for value, label in FORMAT_LABELS.items()}


class BatchPanel(ttk.Frame):
    def __init__(self, parent, app):
        super().__init__(parent, padding=(10, 6), style="Dock.TFrame")
        self.app = app
        self._jobs: list[BatchJob] = []
        self._recipe_keys: dict[str, str] = {}
        self.columnconfigure(0, weight=1)

        header = ttk.Frame(self, style="Dock.TFrame")
        header.grid(row=0, column=0, sticky="ew")
        header.columnconfigure(3, weight=1)
        ttk.Label(header, text="DEVELOPMENT QUEUE", style="DockTitle.TLabel").grid(
            row=0, column=0, sticky="w")
        self.summary_var = tk.StringVar(value="No jobs yet.")
        ttk.Label(header, textvariable=self.summary_var, style="DockMuted.TLabel").grid(
            row=0, column=1, sticky="w", padx=(12, 8))
        self.overall = ttk.Progressbar(header, mode="determinate", maximum=100, length=150)
        self.overall.grid(row=0, column=2, sticky="w")
        buttons = ttk.Frame(header, style="Dock.TFrame")
        buttons.grid(row=0, column=4, sticky="e")
        for col, (text, command) in enumerate((
                ("Resume queue", self.resume_queue),
                ("Cancel", self.cancel_selected),
                ("Retry", self.retry_selected),
                ("Details", self.show_details),
                ("Remove", self.remove_selected),
                ("Clear finished", self.clear_finished))):
            b = ttk.Button(buttons, text=text, command=command, style="Small.TButton")
            b.grid(row=0, column=col, padx=(0, 3))
        self.collapse_button = ttk.Button(buttons, text="Minimize",
                                          command=self.toggle_collapse,
                                          style="Small.TButton")
        self.collapse_button.grid(row=0, column=6, padx=(6, 0))
        self._collapsed = False

        table_wrap = ttk.Frame(self, style="Dock.TFrame")
        table_wrap.grid(row=1, column=0, sticky="ew", pady=(4, 4))
        self.table_wrap = table_wrap
        table_wrap.columnconfigure(0, weight=1)
        self.tree = ttk.Treeview(
            table_wrap,
            columns=("job", "recipe", "status", "progress", "output", "error"),
            show="headings", selectmode="browse", height=3, style="Queue.Treeview",
        )
        for col, label, width, stretch in (
                ("job", "JOB", 270, True), ("recipe", "RECIPE", 160, False),
                ("status", "STATUS", 92, False), ("progress", "PROGRESS", 128, False),
                ("output", "OUTPUT", 240, True), ("error", "DETAIL", 230, True)):
            self.tree.heading(col, text=label)
            self.tree.column(col, width=width, minwidth=60, stretch=stretch)
        self.tree.grid(row=0, column=0, sticky="ew")
        sb = ttk.Scrollbar(table_wrap, orient=tk.VERTICAL, command=self.tree.yview)
        sb.grid(row=0, column=1, sticky="ns")
        self.tree.configure(yscrollcommand=sb.set)
        self.tree.tag_configure(DONE, foreground=theme.OK)
        self.tree.tag_configure(FAILED, foreground=theme.DANGER)
        self.tree.tag_configure(CANCELLED, foreground=theme.MUTED)
        self.tree.tag_configure(INTERRUPTED, foreground=theme.ACCENT)
        self.tree.tag_configure(RUNNING, foreground="#ffe2b0")
        self.tree.bind("<<TreeviewSelect>>", lambda _e: self._show_selection())
        self.tree.bind("<Double-1>", lambda _e: self.show_details())

        add = ttk.Frame(self, style="Dock.TFrame")
        add.grid(row=2, column=0, sticky="ew")
        self.add_frame = add
        for col in range(10):
            add.columnconfigure(col, weight=0)
        add.columnconfigure(7, weight=1)

        ttk.Label(add, text="Recipe", style="DockMuted.TLabel").grid(
            row=0, column=0, sticky="w", padx=(0, 3))
        self.recipe_var = tk.StringVar()
        self.recipe_box = ttk.Combobox(add, textvariable=self.recipe_var, state="readonly",
                                        width=26)
        self.recipe_box.grid(row=0, column=1, sticky="w", padx=(0, 10))
        self.recipe_box.bind("<<ComboboxSelected>>", lambda _e: self._recipe_changed())

        ttk.Label(add, text="Format", style="DockMuted.TLabel").grid(
            row=0, column=2, sticky="w", padx=(0, 3))
        self.format_var = tk.StringVar(value=FORMAT_LABELS["jpeg"])
        self.format_box = ttk.Combobox(add, textvariable=self.format_var, state="readonly",
                                        values=tuple(FORMAT_LABELS.values()), width=20)
        self.format_box.grid(row=0, column=3, sticky="w", padx=(0, 10))
        self.format_box.bind("<<ComboboxSelected>>", lambda _e: self._update_preview())

        ttk.Label(add, text="Group", style="DockMuted.TLabel").grid(
            row=0, column=4, sticky="w", padx=(0, 3))
        self.group_var = tk.IntVar(value=64)
        self.group_spin = ttk.Spinbox(add, from_=1, to=64, textvariable=self.group_var,
                                      width=5, command=self._update_preview)
        self.group_spin.grid(row=0, column=5, sticky="w", padx=(0, 8))
        self.overwrite_var = tk.BooleanVar(value=False)
        ttk.Checkbutton(add, text="Overwrite existing", variable=self.overwrite_var,
                        style="Dock.TCheckbutton").grid(row=0, column=6, sticky="w")
        self.preview_var = tk.StringVar(value="")
        ttk.Label(add, textvariable=self.preview_var, style="DockMuted.TLabel").grid(
            row=0, column=7, columnspan=3, sticky="w", padx=(12, 0))

        ttk.Label(add, text="Folder", style="DockMuted.TLabel").grid(
            row=1, column=0, sticky="w", pady=(4, 0), padx=(0, 3))
        self.output_dir_var = tk.StringVar(value=str(self.app.default_batch_output_dir()))
        self.output_entry = ttk.Entry(add, textvariable=self.output_dir_var)
        self.output_entry.grid(row=1, column=1, columnspan=3, sticky="ew", pady=(4, 0),
                               padx=(0, 6))
        ttk.Button(add, text="Browse…", command=self.browse_output,
                   style="Small.TButton").grid(row=1, column=4, sticky="w", pady=(4, 0))

        ttk.Label(add, text="Naming", style="DockMuted.TLabel").grid(
            row=1, column=5, sticky="w", pady=(4, 0), padx=(8, 3))
        self.pattern_var = tk.StringVar(value=naming.DEFAULT_PATTERN)
        self.pattern_entry = ttk.Entry(add, textvariable=self.pattern_var)
        self.pattern_entry.grid(row=1, column=6, columnspan=2, sticky="ew", pady=(4, 0),
                                padx=(0, 4))
        self.pattern_var.trace_add("write", lambda *_: self._update_preview())
        ttk.Button(add, text="Tokens…", command=self.show_tokens,
                   style="Small.TButton").grid(row=1, column=8, sticky="w", pady=(4, 0))

        actions = ttk.Frame(add, style="Dock.TFrame")
        actions.grid(row=2, column=0, columnspan=9, sticky="ew", pady=(6, 0))
        for col, (text, command, style) in enumerate((
                ("Queue current sequence", lambda: self.queue(per_frame=False),
                 "Accent.TButton"),
                ("Queue each frame", lambda: self.queue(per_frame=True), "Small.TButton"),
                ("Queue in groups", lambda: self.queue(per_frame=False, use_groups=True),
                 "Small.TButton"))):
            ttk.Button(actions, text=text, command=command, style=style).grid(
                row=0, column=col, padx=(0, 6))
        ttk.Button(actions, text="Show queue details", command=self.show_details,
                   style="Small.TButton").grid(row=0, column=3, padx=(10, 0))
        self.add_status_var = tk.StringVar(
            value="Each job snapshots its recipe and output name; up to 64 exposures per job. "
                  "Originals stay read-only.")
        ttk.Label(actions, textvariable=self.add_status_var,
                  style="DockMuted.TLabel").grid(row=0, column=4, sticky="w", padx=(12, 0))
        add.columnconfigure(3, weight=1)
        add.columnconfigure(7, weight=1)

        self.refresh()
        self._load_recipe_choices()

    # ---- queue display ---------------------------------------------------
    def toggle_collapse(self) -> None:
        self._collapsed = not self._collapsed
        if self._collapsed:
            self.table_wrap.grid_remove()
            self.add_frame.grid_remove()
            self.collapse_button.configure(text="Expand")
        else:
            self.table_wrap.grid()
            self.add_frame.grid()
            self.collapse_button.configure(text="Minimize")

    def refresh(self) -> None:
        store = self.app.batch_store
        selected = self.tree.selection()
        selected_id = selected[0] if selected else ""
        self._jobs = list(store.jobs)
        self.tree.delete(*self.tree.get_children(""))
        for job in self._jobs:
            error = ""
            if job.status == FAILED:
                error = job.error_hint or job.error
            elif job.note and job.status in (INTERRUPTED, DONE):
                error = job.note
            error = " ".join(str(error).split())
            if len(error) > 92:
                error = error[:89].rstrip() + "…"
            self.tree.insert(
                "", "end", iid=job.id,
                values=(job.label, job.recipe_name or "Current settings",
                        job.status_label, job.progress_text, job.output_name, error),
                tags=(job.status,),
            )
        if selected_id and self.tree.exists(selected_id):
            self.tree.selection_set(selected_id)
            self.tree.see(selected_id)
        counts = store.counts()
        parts = []
        for key, label in ((RUNNING, "running"), (QUEUED, "queued"), (DONE, "done"),
                           (INTERRUPTED, "interrupted"), (FAILED, "failed"),
                           (CANCELLED, "cancelled")):
            if counts.get(key):
                parts.append(f"{counts[key]} {label}")
        self.summary_var.set(" · ".join(parts) if parts else "No jobs yet.")
        self.overall["value"] = store.overall_progress() * 100.0
        if not (selected_id and self.tree.exists(selected_id)):
            self._show_selection()

    def _show_selection(self) -> None:
        job = self.selected_job()
        if job is None:
            self.add_status_var.set(
                "Each job snapshots its recipe and output name; up to 64 exposures per job. "
                "Originals stay read-only.")
            return
        warning = job.error_hint or job.note
        self.add_status_var.set(
            f"{job.label} · {job.count} exposure(s) · {job.format.upper()} · "
            f"{job.fusion} · attempts {job.attempts}"
            + (f"  —  {warning}" if warning else ""))

    def selected_job(self) -> BatchJob | None:
        sel = self.tree.selection()
        if not sel:
            return None
        return self.app.batch_store.get(sel[0])

    # ---- queue actions ---------------------------------------------------
    def resume_queue(self) -> None:
        try:
            n = self.app.batch_runner.resume()
        except Exception as exc:
            messagebox.showerror("Development queue", str(exc), parent=self.winfo_toplevel())
            return
        self.app.status_var.set(
            f"Resumed {n} queued job(s)." if n else "No queued or interrupted jobs to resume.")
        self.refresh()

    def cancel_selected(self) -> None:
        job = self.selected_job()
        if job is None:
            return
        try:
            if not self.app.batch_runner.cancel(job.id):
                self.app.status_var.set("This job is not running or queued.")
        except Exception as exc:
            messagebox.showerror("Cancel job", str(exc), parent=self.winfo_toplevel())
        self.refresh()

    def retry_selected(self) -> None:
        job = self.selected_job()
        if job is None:
            return
        try:
            new = self.app.batch_runner.retry(job.id)
        except Exception as exc:
            messagebox.showerror("Retry job", str(exc), parent=self.winfo_toplevel())
            return
        if new is not None:
            self.app.status_var.set(
                f"Retry queued: {new.label}. Registered development resumes from saved bands.")
        self.refresh()

    def remove_selected(self) -> None:
        job = self.selected_job()
        if job is None:
            return
        if not messagebox.askyesno(
                "Remove queue entry",
                f"Remove “{job.label}” from the queue?\n\n"
                "The output file and any resumable job folder are kept.",
                parent=self.winfo_toplevel()):
            return
        try:
            self.app.batch_runner.remove(job.id)
        except Exception as exc:
            messagebox.showerror("Remove job", str(exc), parent=self.winfo_toplevel())
        self.refresh()

    def clear_finished(self) -> None:
        n = self.app.batch_store.clear_finished()
        self.app.status_var.set(f"Removed {n} finished queue entr{'y' if n == 1 else 'ies'}.")
        self.refresh()

    def show_details(self) -> None:
        job = self.selected_job()
        if job is None:
            self.app.status_var.set("Select a queue entry first.")
            return
        self._details_window(job)

    def _details_window(self, job: BatchJob) -> None:
        win = tk.Toplevel(self)
        win.title(f"Queue details — {job.label}")
        win.configure(background=theme.BG)
        win.geometry("760x560")
        win.minsize(520, 360)
        frame = ttk.Frame(win, padding=12)
        frame.pack(fill=tk.BOTH, expand=True)
        frame.columnconfigure(0, weight=1)
        frame.rowconfigure(1, weight=1)
        ttk.Label(frame, text="JOB DETAILS", style="Accent.TLabel").grid(
            row=0, column=0, sticky="w", pady=(0, 6))
        text = tk.Text(frame, background="#111111", foreground=theme.FG,
                       insertbackground=theme.FG, wrap="word", borderwidth=0,
                       font=(theme.MONO, 9))
        text.grid(row=1, column=0, sticky="nsew")
        sb = ttk.Scrollbar(frame, orient=tk.VERTICAL, command=text.yview)
        sb.grid(row=1, column=1, sticky="ns")
        text.configure(yscrollcommand=sb.set)
        context = queue_context(job)
        settings = context["settings"]
        lines = [
            f"Job:        {job.label}",
            f"Status:     {job.status_label}",
            f"Recipe:     {job.recipe_name or 'Current settings'}",
            f"Exposures:  {job.count}",
            f"Source:     {job.source_kind}" + (f"  ({job.container})" if job.container else ""),
            f"Format:     {job.format}   Fusion: {job.fusion}",
            f"Output:     {job.output}",
            f"Pattern:    {job.naming_pattern}",
            f"Work root:  {job.work_root}",
            f"Attempts:   {job.attempts}",
            "",
            "RECIPE SNAPSHOT",
        ]
        for key in ("profile", "mode", "blend", "weight", "fusion", "sr_scale",
                    "format", "quality", "push_pull", "grain_intensity", "grain_size",
                    "halation_intensity", "saturation", "contrast", "bloom",
                    "ram_budget_mb", "lut", "calibration"):
            if key in settings:
                lines.append(f"  {key:18s} {settings[key]}")
        lines += ["", "INPUTS"]
        for i, item in enumerate(job.inputs):
            suffix = f"  entry {item.entry}" if item.entry is not None else ""
            lines.append(f"  {i + 1:02d}. {item.path}{suffix}")
        if job.note:
            lines += ["", "NOTE", f"  {job.note}"]
        if job.error:
            lines += ["", "ERROR", f"  {job.error}"]
        if job.error_hint:
            lines += ["", "WHAT TO DO", f"  {job.error_hint}"]
        if job.log:
            lines += ["", "BRIDGE LOG (tail)"]
            lines += [f"  {line}" for line in job.log[-20:]]
        if job.result:
            lines += ["", "RESULT", f"  {job.result}"]
        text.insert("1.0", "\n".join(lines))
        text.configure(state=tk.DISABLED)
        bar = ttk.Frame(win, padding=(12, 0, 12, 12))
        bar.pack(fill=tk.X)
        ttk.Button(bar, text="Copy", command=lambda: self._copy_details(win, text)).pack(
            side=tk.LEFT)
        ttk.Button(bar, text="Close", command=win.destroy).pack(side=tk.RIGHT)

    def _copy_details(self, win: tk.Toplevel, text: tk.Text) -> None:
        try:
            win.clipboard_clear()
            win.clipboard_append(text.get("1.0", "end-1c"))
            self.app.status_var.set("Job details copied to the clipboard.")
        except tk.TclError:
            pass

    # ---- adding work -----------------------------------------------------
    def _load_recipe_choices(self) -> None:
        values: list[str] = ["Current session settings"]
        self._recipe_keys = {"Current session settings": ""}
        try:
            recipes = self.app.recipe_store.all()
        except Exception as exc:
            self.add_status_var.set(f"Recipe library unavailable: {exc}")
            recipes = []
        for recipe in recipes:
            label = recipe.name
            if label in self._recipe_keys:
                label = f"{recipe.name}  [{recipe.source}]"
            self._recipe_keys[label] = recipe.key
            values.append(label)
        self.recipe_box.configure(values=values)
        if self.recipe_var.get() not in self._recipe_keys:
            self.recipe_var.set(values[0])
        self._recipe_changed(initial=True)

    def _settings_for_batch(self) -> FilmSettings | None:
        key = self._recipe_keys.get(self.recipe_var.get(), "")
        try:
            settings, warnings = self.app.settings_for_recipe(key)
        except Exception as exc:
            messagebox.showerror("Recipe", str(exc), parent=self.winfo_toplevel())
            return None
        if warnings:
            self.add_status_var.set(warnings[0])
        label = FORMAT_BY_LABEL.get(self.format_var.get(), "jpeg")
        settings.format = label
        return settings.validate()

    def _recipe_changed(self, initial: bool = False) -> None:
        settings = self._settings_for_batch()
        if settings is not None:
            self.format_var.set(FORMAT_LABELS.get(settings.format, "JPEG"))
            self._update_preview()

    def _update_preview(self) -> None:
        exposures = self.app.project.active()
        if not exposures:
            self.preview_var.set("no accepted exposures")
            return
        settings = self._settings_for_batch()
        if settings is None:
            return
        first = exposures[0]
        try:
            context = naming.NamingContext.from_values(
                name=Path(first.filename).stem or "sequence",
                sequence=self.app.project.name,
                recipe=self.recipe_var.get() or "Current-settings",
                profile=Path(settings.profile).stem,
                format=naming.extension_for_format(settings.format),
                captured_at=str((first.exif or {}).get("captured_at") or ""),
                index=1, total=max(1, len(exposures)), frames=len(exposures),
                fusion=settings.fusion, camera=str((first.exif or {}).get("model") or ""),
                iso=(first.exif or {}).get("iso"),
            )
            name = naming.render_filename(self.pattern_var.get(), context)
            self.preview_var.set(f"e.g. {name}")
        except naming.NamingError as exc:
            self.preview_var.set(f"naming: {exc}")

    def browse_output(self) -> None:
        folder = filedialog.askdirectory(
            parent=self.winfo_toplevel(), title="Batch output folder",
            initialdir=self.output_dir_var.get() or None)
        if folder:
            self.output_dir_var.set(folder)
            self._update_preview()

    def show_tokens(self) -> None:
        messagebox.showinfo("Output naming", naming.token_help(),
                            parent=self.winfo_toplevel())

    def queue(self, *, per_frame: bool, use_groups: bool = False) -> None:
        exposures = self.app.project.active()
        if not exposures:
            messagebox.showinfo(
                "Queue development",
                "No accepted exposures are selected. Add CR2/SLN sources or restore a frame.",
                parent=self.winfo_toplevel())
            return
        settings = self._settings_for_batch()
        if settings is None:
            return
        try:
            output_dir = Path(self.output_dir_var.get()).expanduser()
        except (TypeError, ValueError):
            messagebox.showerror("Queue development", "Choose an output folder.",
                                 parent=self.winfo_toplevel())
            return
        pattern = self.pattern_var.get().strip() or naming.DEFAULT_PATTERN
        group_size = 64
        if use_groups:
            try:
                group_size = int(self.group_var.get())
            except (ValueError, tk.TclError):
                messagebox.showerror("Queue development", "Group size must be 1 to 64.",
                                     parent=self.winfo_toplevel())
                return
        try:
            jobs = batch.plan_jobs(
                self.app.bridge,
                [BatchExposure.from_exposure(e) for e in exposures],
                settings=settings,
                recipe_name=self.recipe_var.get() or "Current settings",
                source_kind=self.app.project.source_kind or "cr2",
                container=self.app.project.container,
                sequence_name=self.app.project.name,
                output_dir=output_dir,
                naming_pattern=pattern,
                group_size=group_size,
                per_frame=per_frame,
                overwrite=bool(self.overwrite_var.get()),
                selected_key=self.app.project.selected,
                calibration_args=self.app.calibration_args(exposures),
                profile_path=self.app.profile_path_for(settings),
                taken_outputs=[Path(j.output) for j in self.app.batch_store.jobs
                               if j.output and j.status not in ("cancelled",)],
            )
        except Exception as exc:
            messagebox.showerror("Queue development", str(exc),
                                 parent=self.winfo_toplevel())
            self.add_status_var.set(str(exc))
            return
        self.app.batch_runner.add(jobs, start=True)
        total = sum(j.count for j in jobs)
        self.app.status_var.set(
            f"Queued {len(jobs)} job(s) for {total} exposure(s) → {output_dir}.")
        self.add_status_var.set(
            f"Queued {len(jobs)} job(s). Progress and errors are shown in the queue above.")
        self.refresh()
