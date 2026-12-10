"""Preview scheduling, bridge submission, and before/after canvas rendering."""

from __future__ import annotations

import hashlib
from pathlib import Path
import tkinter as tk
from tkinter import messagebox

from . import develop
from . import paths
from . import preview as preview_mod
from . import theme
from .model import MODE_SINGLE, Exposure

ACCENT = theme.ACCENT
MUTED = theme.MUTED


class PreviewMixin:
    """Preview rendering and before/after comparison canvas for DarkroomApp."""

    def _show_placeholder(self, text: str) -> None:
        self.canvas.delete("all")
        self._preview_item = self.canvas.create_text(
            10, 10, anchor="nw", fill=MUTED, font=("Segoe UI", 11), text=text
        )
        self._preview_photo = None
        self._preview_after_photo = None
        self._preview_before_photo = None
        self._preview_has_before = False
        self._preview_before_item = None
        self._preview_before_crop = None
        self._preview_divider = None
        self._preview_before_label = None
        self._preview_after_label = None
        self._preview_file = ""
        try:
            self.compare_check.configure(state=tk.DISABLED)
        except tk.TclError:
            pass

    # ------------------------------------------------------------ preview
    def _cancel_preview_work(self) -> None:
        """Drop pending preview timers and the in-flight preview job (e.g. on a reset)."""
        for attr in ("_preview_after", "_resize_after"):
            after_id = getattr(self, attr, None)
            if after_id:
                try:
                    self.root.after_cancel(after_id)
                except tk.TclError:
                    pass
                setattr(self, attr, None)
        if self._preview_inflight and self._preview_job_id:
            self.manager.cancel(self._preview_job_id)
        self._preview_inflight = False
        self._preview_job_id = None
        self._pending_inspect = None

    def _schedule_preview(self) -> None:
        if self._preview_after:
            try:
                self.root.after_cancel(self._preview_after)
            except tk.TclError:
                pass
        self._preview_after = self.root.after(550, self.preview)

    def _preview_bounds(self) -> tuple[int, int]:
        raw_w = self.canvas.winfo_width()
        raw_h = self.canvas.winfo_height()
        if raw_w < 300 or raw_h < 220:
            return 1180, 820
        return min(1400, max(360, raw_w - 18)), min(1000, max(240, raw_h - 18))

    def _preview_key(self, exposures: list[Exposure], inspect: bool) -> str:
        s = self.project.settings
        max_w, max_h = self._preview_bounds()
        material = [
            "inspect" if inspect else "recipe", s.mode, s.profile, s.blend,
            f"{s.weight:.6f}", s.fusion, s.sr_scale, str(max_w), str(max_h), s.lut,
            s.film_engine, s.look, s.hdr_tonemap, f"{s.hdr_exposure:.6f}",
            f"{s.hdr_white:.6f}", str(bool(s.hdr_deghost)), s.exposures,
        ]
        for key, value in sorted(s.overrides().items()):
            material.append(f"{key}={float(value):.6f}")
        material.extend(f"{e.fingerprint}:{e.cache_path}" for e in exposures)
        return hashlib.sha1("|".join(material).encode("utf-8", "surrogatepass")).hexdigest()

    def preview(self) -> None:
        self._request_preview(False)

    def inspect(self) -> None:
        self._request_preview(True)

    def _request_preview(self, inspect: bool) -> None:
        if inspect:
            selected = self.project.selected_exposure()
            exposures = [selected] if selected is not None else []
            if not exposures:
                self._show_placeholder("Select an exposure to inspect.")
                return
        else:
            exposures = self.project.active()
            if not exposures:
                if (self.project.settings.mode == MODE_SINGLE
                        and self.project.selected_exposure() is not None):
                    self._show_placeholder("Selected exposure is rejected.\n"
                                           "Restore it to develop, or choose another frame.")
                else:
                    self._show_placeholder("No accepted exposures. Add CR2 files or restore a rejected frame.")
                return

        missing = [e for e in exposures if not e.cache_path or not Path(e.cache_path).is_file()]
        if missing:
            self._ensure_caches()
            self._pending_inspect = inspect
            self.status_var.set("Waiting for preview caches…")
            return

        key = self._preview_key(exposures, inspect)
        if self._preview_inflight:
            if key == self._preview_current_key:
                return
            # A newer request supersedes the running one: terminate only that
            # preview job, then start the newest request when it reports back.
            self._pending_inspect = inspect
            if self._preview_job_id:
                self.manager.cancel(self._preview_job_id)
            self.status_var.set("Updating preview…")
            return
        self._submit_preview(exposures, inspect, key)

    def _exposure_csv(self, exposures: list[Exposure], reference: int) -> str:
        """Relative linear exposures for HDR preview proxies.

        The preview bridge receives cached PPMs, not CR2s, so it cannot read
        EXIF itself. Compute E_i = t_i * ISO_i / N_i^2 from the session's EXIF
        and let the bridge normalise against the reference. An explicit user
        override always wins; missing metadata leaves the bridge default.
        """
        s = self.project.settings
        if s.exposures:
            return s.exposures
        values: list[float] = []
        for e in exposures:
            ex = e.exif or {}
            t = ex.get("exposure_seconds")
            iso = ex.get("iso")
            fn = ex.get("fnumber")
            try:
                t = float(t) if t is not None else 0.0
                iso = float(iso) if iso is not None else 0.0
                fn = float(fn) if fn else 1.0
            except (TypeError, ValueError):
                return ""
            if t <= 0.0 or iso <= 0.0 or fn <= 0.0:
                return ""
            values.append(t * iso / (fn * fn))
        if len(values) != len(exposures) or not (0 <= reference < len(values)):
            return ""
        ref = values[reference]
        if ref <= 0.0:
            return ""
        return ",".join(f"{v / ref:.6f}" for v in values)

    def _submit_preview(self, exposures: list[Exposure], inspect: bool, key: str) -> None:
        try:
            profile = self.catalog.get(self.project.settings.profile)
        except Exception as exc:
            messagebox.showerror("Film profile", str(exc))
            return
        s = self.project.settings
        max_w, max_h = self._preview_bounds()
        files = preview_mod.preview_files(
            paths.cache_dir(), self.project.seed(), s.mode,
            inspect=exposures[0].fingerprint if inspect else None,
        )
        reference = 0
        if not inspect:
            selected = self.project.selected_exposure()
            if selected in exposures:
                reference = exposures.index(selected)
            else:
                reference = len(exposures) // 2
        fusion = "blend"
        if not inspect and len(exposures) >= 2:
            fusion = s.fusion
        if fusion == "hdr":
            message = develop.exposures_error(s.exposures, len(exposures))
            if message:
                self._show_placeholder(message)
                return
        blend = "single" if (inspect or s.mode == MODE_SINGLE) else s.blend
        reg_cache = None
        if fusion != "blend":
            reg_cache = preview_mod.registration_cache_path(
                paths.cache_dir(), [Path(e.cache_path) for e in exposures], reference)
        dng = s.format == "dng"
        args = self.bridge.preview_args(
            [e.cache_path for e in exposures], files.after,
            None if dng else profile.path, blend,
            s.weight, self.project.seed(), max_w, max_h, s.overrides(),
            fusion=fusion, before_out=files.before,
            mask_out=files.mask if fusion != "blend" else None,
            reg_cache=reg_cache, reference=reference,
            lut=None if dng else (s.lut or None),
            film_engine=s.film_engine, look=("neutral" if dng else s.look),
            hdr_tonemap=s.hdr_tonemap, hdr_exposure=s.hdr_exposure,
            hdr_white=s.hdr_white, hdr_deghost=s.hdr_deghost,
            exposures=self._exposure_csv(exposures, reference) if fusion == "hdr" else "",
        )
        job = self.manager.submit(
            "preview", "Rendering preview", args,
            cleanup=[Path(str(files.after) + ".part"), Path(str(files.before) + ".part"),
                     Path(str(files.mask) + ".part")])
        self._job_meta[job.id] = {
            "kind": "preview", "preview_out": str(files.after),
            "before_out": str(files.before), "mask_out": str(files.mask),
            "inspect": inspect, "fusion": fusion,
        }
        self._preview_inflight = True
        self._preview_job_id = job.id
        self._preview_current_key = key
        self._preview_is_inspect = inspect
        self._preview_bounds_used = (max_w, max_h)
        self._pending_inspect = None
        self._set_busy(True)
        what = ("Inspecting " + exposures[0].filename) if inspect else (
            f"Rendering preview from {len(exposures)} exposure(s)")
        mode = ("HDR reconstruction" if fusion == "hdr" else
                "registered" if fusion != "blend" else "unaligned blend")
        film = "no film (linear DNG)" if dng else profile.name
        self.status_var.set(f"{what} with {film} ({mode}).")

    def _show_preview_file(self, path: str | Path, before: str | Path | None = None,
                           resizable: bool = True) -> None:
        try:
            photo = tk.PhotoImage(file=str(path))
        except tk.TclError as exc:
            self.status_var.set(f"Cannot display preview: {exc}")
            return
        self._preview_resizable = resizable
        before_photo = None
        if before:
            try:
                before_photo = tk.PhotoImage(file=str(before))
            except tk.TclError:
                before_photo = None
        self._preview_photo = photo
        self._preview_after_photo = photo
        self._preview_before_photo = before_photo
        self._preview_has_before = before_photo is not None
        self._preview_compare.set(before_photo is not None)
        self._preview_file = str(path)
        self._render_preview_canvas()

    def _clear_preview_items(self) -> None:
        for item in (self._preview_item, self._preview_before_item, self._preview_divider,
                     self._preview_before_label, self._preview_after_label):
            if item is not None:
                try:
                    self.canvas.delete(item)
                except tk.TclError:
                    pass
        self._preview_item = None
        self._preview_before_item = None
        self._preview_before_crop = None
        self._preview_divider = None
        self._preview_before_label = None
        self._preview_after_label = None

    def _render_preview_canvas(self) -> None:
        if self._preview_after_photo is None:
            return
        self._clear_preview_items()
        w = self._preview_after_photo.width()
        h = self._preview_after_photo.height()
        cw = max(1, self.canvas.winfo_width())
        ch = max(1, self.canvas.winfo_height())
        x = max(0, (cw - w) // 2)
        y = max(0, (ch - h) // 2)
        self._preview_item = self.canvas.create_image(x, y, anchor=tk.NW,
                                                      image=self._preview_after_photo)
        if not (self._preview_has_before and self._preview_compare.get()
                and self._preview_before_photo is not None):
            self.compare_check.configure(state=tk.NORMAL if self._preview_has_before else tk.DISABLED)
            return
        self.compare_check.configure(state=tk.NORMAL)
        split = max(0, min(w, self._preview_before_photo.width(),
                          int(round(w * self._preview_split))))
        if split > 0:
            bh = min(h, self._preview_before_photo.height())
            cropped = tk.PhotoImage(width=split, height=bh)
            self.root.tk.call(str(cropped), "copy", str(self._preview_before_photo),
                              "-from", 0, 0, split, bh, "-to", 0, 0)
            self._preview_before_crop = cropped
            self._preview_before_item = self.canvas.create_image(x, y, anchor=tk.NW,
                                                                 image=cropped)
        self._preview_divider = self.canvas.create_line(
            x + split, y, x + split, y + h, fill=ACCENT, width=2)
        self._preview_before_label = self.canvas.create_text(
            x + 10, y + 10, anchor=tk.NW, text="BEFORE", fill="#ffffff",
            font=("Segoe UI", 9, "bold"))
        self._preview_after_label = self.canvas.create_text(
            x + w - 10, y + 10, anchor=tk.NE, text="AFTER", fill="#ffffff",
            font=("Segoe UI", 9, "bold"))

    def _center_preview(self) -> None:
        self._render_preview_canvas()

    def _on_canvas_configure(self, _event=None) -> None:
        if self._preview_after_photo is not None:
            self._render_preview_canvas()
            max_w, max_h = self._preview_bounds()
            old_w, old_h = self._preview_bounds_used
            if (self._preview_resizable and old_w and old_h
                    and (abs(max_w - old_w) > max(48, old_w // 8)
                         or abs(max_h - old_h) > max(48, old_h // 8))):
                if self._resize_after:
                    try:
                        self.root.after_cancel(self._resize_after)
                    except tk.TclError:
                        pass
                inspect = self._preview_is_inspect
                self._resize_after = self.root.after(
                    420, lambda: self._resize_preview(inspect))

    def _resize_preview(self, inspect: bool) -> None:
        self._resize_after = None
        self._request_preview(inspect)

    def _on_split_press(self, event) -> None:
        if not (self._preview_has_before and self._preview_compare.get()
                and self._preview_photo is not None):
            return
        self._preview_dragging = True
        self._set_split_from_event(event)

    def _on_split_drag(self, event) -> None:
        if self._preview_dragging:
            self._set_split_from_event(event)

    def _on_split_release(self, _event) -> None:
        self._preview_dragging = False

    def _set_split_from_event(self, event) -> None:
        w = self._preview_photo.width() if self._preview_photo is not None else 1
        cw = max(1, self.canvas.winfo_width())
        ch = max(1, self.canvas.winfo_height())
        x0 = max(0, (cw - w) // 2)
        ratio = (event.x - x0) / max(1, w)
        self._preview_split = max(0.02, min(0.98, ratio))
        self._render_preview_canvas()

