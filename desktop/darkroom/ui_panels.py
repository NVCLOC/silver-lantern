"""Extracted panel builders for the Silver Lantern Digital Darkroom UI."""

from __future__ import annotations

import tkinter as tk
from tkinter import ttk
from typing import Any

from . import paths
from . import processing
from .theme import BG, DANGER, FG, MUTED, OK
from .model import (
    BLEND_MODES, DESKTOP_MAX_EXPOSURES, FILM_ENGINES, FORMATS, FUSIONS,
    HDR_TONEMAPS, LOOKS, MODE_SEQUENCE, MODE_SINGLE, OUTPUT_DEVELOP,
    OUTPUT_SLN, SLN_MAX_EXPOSURES, SR_SCALES, desktop_outputs,
)
from .ui_batch import BatchPanel, FORMAT_LABELS
from .ui_library import LibraryPanel


def build_right_panel(app: Any, parent: ttk.Frame, film_sliders: Any) -> None:
    parent.columnconfigure(0, weight=1)
    parent.rowconfigure(0, weight=1)
    nb = ttk.Notebook(parent)
    nb.grid(row=0, column=0, sticky="nsew")
    app.right_notebook = nb

    film = ttk.Frame(nb, padding=10)
    seq = ttk.Frame(nb, padding=10)
    adv = ttk.Frame(nb, padding=10)
    mods = ttk.Frame(nb, padding=10)
    nb.add(film, text="Film")
    nb.add(seq, text="Sequence")
    nb.add(adv, text="Advanced")
    nb.add(mods, text="Modules")

    film.columnconfigure(0, weight=1)
    ttk.Label(film, text="Film recipe", style="Accent.TLabel").grid(row=0, column=0, sticky="w")
    app._profile_label_to_file: dict[str, str] = {}
    profile_labels: list[str] = []
    for filename in app.catalog.filenames():
        try:
            p = app.catalog.get(filename)
            label, actual = p.label, filename
        except Exception:
            label, actual = filename, filename
        app._profile_label_to_file[label] = actual
        profile_labels.append(label)
    current = app.catalog.first()
    try:
        if (paths.profiles_dir() / app.project.settings.profile).is_file():
            current = app.catalog.get(app.project.settings.profile)
    except Exception:
        pass
    app.profile_var = tk.StringVar(value=current.label)
    app.profile_box = ttk.Combobox(film, textvariable=app.profile_var, values=profile_labels,
                                    state="readonly")
    app.profile_box.grid(row=1, column=0, sticky="ew", pady=(4, 6))
    app.profile_box.bind("<<ComboboxSelected>>", lambda _e: app._apply_profile())

    app._scale_vars: dict[str, tk.DoubleVar] = {}
    app._scale_value_vars: dict[str, tk.StringVar] = {}
    row = 2
    for key, label, lo, hi, step in film_sliders:
        ttk.Label(film, text=label, style="Muted.TLabel").grid(row=row, column=0, sticky="w", pady=(6, 0))
        row += 1
        line = ttk.Frame(film)
        line.grid(row=row, column=0, sticky="ew")
        line.columnconfigure(0, weight=1)
        var = tk.DoubleVar(value=0.0)
        value_var = tk.StringVar(value="0.00")
        scale = ttk.Scale(line, from_=lo, to=hi, orient=tk.HORIZONTAL, variable=var,
                          command=lambda v, k=key: app._on_scale(k, v))
        scale.grid(row=0, column=0, sticky="ew")
        ttk.Label(line, textvariable=value_var, style="Muted.TLabel", width=7,
                  anchor=tk.E).grid(row=0, column=1, padx=(6, 0))
        app._scale_vars[key] = var
        app._scale_value_vars[key] = value_var
        setattr(app, f"_scale_{key}", scale)
        row += 1

    reset = ttk.Button(film, text="Reset to profile", command=app._apply_profile)
    reset.grid(row=row, column=0, sticky="w", pady=(10, 0))
    app._buttons.append(reset)
    ttk.Label(
        film,
        text="Overrides are applied by the engine at render time. The CR2 file is never modified.",
        style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
    ).grid(row=row + 1, column=0, sticky="w", pady=(8, 0))

    # Custom LUT (display sRGB, before the film stage) and sensor calibration.
    app.lut_var = tk.StringVar()
    app.calibration_var = tk.StringVar()
    for r, (title, var, choose, clear) in enumerate((
            ("Custom LUT (.cube / .sl3d), graded before the film recipe",
             app.lut_var, app._choose_lut, app._clear_lut),
            ("Sensor calibration profile (profile.json)",
             app.calibration_var, app._choose_calibration, app._clear_calibration))):
        base = row + 2 + 3 * r
        ttk.Label(film, text=title, style="Muted.TLabel", wraplength=300,
                  justify=tk.LEFT).grid(row=base, column=0, sticky="w", pady=(12, 0))
        ttk.Label(film, textvariable=var).grid(row=base + 1, column=0, sticky="w")
        line = ttk.Frame(film)
        line.grid(row=base + 2, column=0, sticky="w")
        for col, (text, cmd) in enumerate((("Choose…", choose), ("Clear", clear))):
            b = ttk.Button(line, text=text, command=cmd)
            b.grid(row=0, column=col, padx=(0, 6))
            app._buttons.append(b)
    app._sync_look_labels()

    app._build_advanced_tab(adv)

    # Sequence tab
    seq.columnconfigure(0, weight=1)
    ttk.Label(seq, text="Sequence development", style="Accent.TLabel").grid(row=0, column=0, sticky="w")
    app.mode_var = tk.StringVar(value=app.project.settings.mode)
    ttk.Radiobutton(seq, text="Selected exposure only", variable=app.mode_var,
                    value=MODE_SINGLE, command=app._on_mode).grid(row=1, column=0, sticky="w", pady=(6, 0))
    ttk.Radiobutton(seq, text="All accepted exposures", variable=app.mode_var,
                    value=MODE_SEQUENCE, command=app._on_mode).grid(row=2, column=0, sticky="w")

    ttk.Label(seq, text="Existing engine blend", style="Muted.TLabel").grid(row=3, column=0, sticky="w", pady=(12, 0))
    app.blend_var = tk.StringVar(value=app.project.settings.blend)
    app.blend_box = ttk.Combobox(seq, textvariable=app.blend_var, values=list(BLEND_MODES),
                                  state="readonly")
    app.blend_box.grid(row=4, column=0, sticky="ew")
    app.blend_box.bind("<<ComboboxSelected>>", lambda _e: app._on_blend())

    ttk.Label(seq, text="Weighted blend weight", style="Muted.TLabel").grid(row=5, column=0, sticky="w", pady=(8, 0))
    app.weight_var = tk.DoubleVar(value=app.project.settings.weight)
    app.weight_scale = ttk.Scale(seq, from_=0.0, to=1.0, orient=tk.HORIZONTAL,
                                  variable=app.weight_var,
                                  command=lambda v: app._on_weight(v))
    app.weight_scale.grid(row=6, column=0, sticky="ew")

    ttk.Label(seq, text="Output format", style="Muted.TLabel").grid(row=7, column=0, sticky="w", pady=(12, 0))
    app.format_var = tk.StringVar(
        value=FORMAT_LABELS.get(app.project.settings.format, "JPEG"))
    app.format_box = ttk.Combobox(seq, textvariable=app.format_var,
                                   values=tuple(FORMAT_LABELS.values()),
                                   state="readonly")
    app.format_box.grid(row=8, column=0, sticky="ew")
    app.format_box.bind("<<ComboboxSelected>>", lambda _e: app._on_format())

    ttk.Label(seq, text="JPEG quality", style="Muted.TLabel").grid(row=9, column=0, sticky="w", pady=(8, 0))
    app.quality_var = tk.IntVar(value=app.project.settings.quality)
    app.quality_spin = ttk.Spinbox(seq, from_=1, to=100, textvariable=app.quality_var,
                                    command=app._on_quality)
    app.quality_spin.grid(row=10, column=0, sticky="w")
    app.quality_spin.bind("<FocusOut>", lambda _e: app._on_quality())
    ttk.Label(seq, text="Output", style="Muted.TLabel").grid(row=11, column=0, sticky="w", pady=(12, 0))
    app.output_choice_var = tk.StringVar(value=app.project.settings.output)
    app.camera_radio = ttk.Radiobutton(
        seq, text=f"Develop on the desktop (1-{DESKTOP_MAX_EXPOSURES} CR2 exposures)",
        variable=app.output_choice_var, value=OUTPUT_DEVELOP, command=app._on_output)
    app.camera_radio.grid(row=12, column=0, sticky="w")
    app.sln_radio = ttk.Radiobutton(
        seq, text=f"Export SLN container (2-{SLN_MAX_EXPOSURES}, optional)",
        variable=app.output_choice_var, value=OUTPUT_SLN, command=app._on_output)
    app.sln_radio.grid(row=13, column=0, sticky="w")

    ttk.Label(seq, text="Fusion", style="Muted.TLabel").grid(row=14, column=0, sticky="w", pady=(10, 0))
    app.fusion_var = tk.StringVar(value=app.project.settings.fusion)
    app.fusion_box = ttk.Combobox(seq, textvariable=app.fusion_var, values=list(FUSIONS),
                                   state="readonly")
    app.fusion_box.grid(row=15, column=0, sticky="ew")
    app.fusion_box.bind("<<ComboboxSelected>>", lambda _e: app._on_fusion())
    ttk.Label(seq, text="Super-resolution scale", style="Muted.TLabel").grid(row=16, column=0, sticky="w", pady=(8, 0))
    app.sr_scale_var = tk.StringVar(value=app.project.settings.sr_scale)
    app.sr_scale_box = ttk.Combobox(seq, textvariable=app.sr_scale_var, values=list(SR_SCALES),
                                     state="readonly")
    app.sr_scale_box.grid(row=17, column=0, sticky="ew")
    app.sr_scale_box.bind("<<ComboboxSelected>>", lambda _e: app._on_sr_scale())
    app.policy_var = tk.StringVar(value="")
    ttk.Label(seq, textvariable=app.policy_var, style="Muted.TLabel", wraplength=300,
              justify=tk.LEFT).grid(row=18, column=0, sticky="w", pady=(10, 0))
    ttk.Label(
        seq,
        text="blend: the engine's linear-light exposure compositor (no registration). "
             "denoise: sub-pixel registration + robust multi-frame merge. "
             "superres: registration + super-resolution (desktop only). "
             "The preview follows the selected fusion on reduced-resolution proxies; "
             "cached transforms and local-motion masks keep it aligned without touching originals.",
        style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
    ).grid(row=19, column=0, sticky="w", pady=(8, 0))

    # Modules tab
    mods.columnconfigure(0, weight=1)
    ttk.Label(mods, text="Processing modules", style="Accent.TLabel").grid(row=0, column=0, sticky="w")
    ttk.Label(
        mods,
        text="Stages run in the native engine bridge. A stage that cannot run for the current "
             "session is refused before the job starts; nothing is simulated.",
        style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
    ).grid(row=1, column=0, sticky="w", pady=(4, 8))
    r = 2
    for item in processing.describe():
        state = "AVAILABLE" if item["available"] else "UNAVAILABLE"
        color = OK if item["available"] else DANGER
        tk.Label(mods, text=item["label"], background=BG, foreground=FG,
                 anchor="w", font=("Segoe UI", 9, "bold")).grid(row=r, column=0, sticky="ew")
        r += 1
        tk.Label(mods, text=state, background=BG, foreground=color,
                 anchor="w", font=("Segoe UI", 8, "bold")).grid(row=r, column=0, sticky="ew")
        r += 1
        tk.Label(mods, text=item["reason"], background=BG, foreground=MUTED,
                 anchor="w", justify=tk.LEFT, wraplength=300).grid(row=r, column=0, sticky="ew", pady=(0, 8))
        r += 1

    ttk.Label(mods, text="Importers", style="Accent.TLabel").grid(row=r, column=0, sticky="w", pady=(8, 2))
    r += 1
    for item in app.registry.describe():
        state = "AVAILABLE" if item["available"] else "UNAVAILABLE"
        color = OK if item["available"] else DANGER
        tk.Label(mods, text=f"{item['label']}  [{', '.join(item['extensions'])}]",
                 background=BG, foreground=FG, anchor="w",
                 justify=tk.LEFT, wraplength=300).grid(row=r, column=0, sticky="ew")
        r += 1
        tk.Label(mods, text=state if item["available"] else f"UNAVAILABLE — {item['reason']}",
                 background=BG, foreground=color, anchor="w",
                 justify=tk.LEFT, wraplength=300,
                 font=("Segoe UI", 8, "bold")).grid(row=r, column=0, sticky="ew", pady=(0, 6))
        r += 1


def build_advanced_tab(app: Any, parent: ttk.Frame, advanced_sliders: Any) -> None:
    parent.columnconfigure(0, weight=1)
    parent.rowconfigure(0, weight=1)
    canvas = tk.Canvas(parent, bg=BG, highlightthickness=0)
    scroll = ttk.Scrollbar(parent, orient="vertical", command=canvas.yview)
    inner = ttk.Frame(canvas)
    window = canvas.create_window((0, 0), window=inner, anchor="nw")
    inner.bind("<Configure>",
               lambda _e: canvas.configure(scrollregion=canvas.bbox("all")))
    canvas.bind("<Configure>",
                lambda e: canvas.itemconfigure(window, width=e.width))
    canvas.configure(yscrollcommand=scroll.set)
    canvas.grid(row=0, column=0, sticky="nsew")
    scroll.grid(row=0, column=1, sticky="ns")
    inner.columnconfigure(0, weight=1)

    row = 0
    ttk.Label(inner, text="Film engine", style="Accent.TLabel").grid(
        row=row, column=0, sticky="w")
    row += 1
    app.film_engine_var = tk.StringVar(value=app.project.settings.film_engine)
    app.film_engine_box = ttk.Combobox(
        inner, textvariable=app.film_engine_var, values=list(FILM_ENGINES),
        state="readonly")
    app.film_engine_box.grid(row=row, column=0, sticky="ew", pady=(4, 0))
    app.film_engine_box.bind("<<ComboboxSelected>>", lambda _e: app._on_film_engine())
    row += 1
    ttk.Label(inner, text="Look preset (advanced engine)", style="Muted.TLabel").grid(
        row=row, column=0, sticky="w", pady=(8, 0))
    row += 1
    app.look_var = tk.StringVar(value=app.project.settings.look)
    app.look_box = ttk.Combobox(
        inner, textvariable=app.look_var, values=list(LOOKS), state="readonly")
    app.look_box.grid(row=row, column=0, sticky="ew")
    app.look_box.bind("<<ComboboxSelected>>", lambda _e: app._on_look())
    row += 1
    ttk.Label(
        inner,
        text="The advanced engine applies the tonal response, exposure-dependent grain, "
             "halation, two-scale bloom and shadow/highlight tints in 8-bit preview and "
             "in the 16-bit TIFF path. A linear DNG bypasses film and LUT.",
        style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
    ).grid(row=row, column=0, sticky="w", pady=(6, 0))
    row += 1

    ttk.Label(inner, text="HDR reconstruction", style="Accent.TLabel").grid(
        row=row, column=0, sticky="w", pady=(12, 0))
    row += 1
    ttk.Label(inner, text="Tone mapping", style="Muted.TLabel").grid(
        row=row, column=0, sticky="w", pady=(6, 0))
    row += 1
    app.hdr_tonemap_var = tk.StringVar(value=app.project.settings.hdr_tonemap)
    app.hdr_tonemap_box = ttk.Combobox(
        inner, textvariable=app.hdr_tonemap_var, values=list(HDR_TONEMAPS),
        state="readonly")
    app.hdr_tonemap_box.grid(row=row, column=0, sticky="ew")
    app.hdr_tonemap_box.bind("<<ComboboxSelected>>", lambda _e: app._on_hdr_tonemap())
    row += 1
    ttk.Label(inner, text="Tone-map exposure (EV)", style="Muted.TLabel").grid(
        row=row, column=0, sticky="w", pady=(6, 0))
    row += 1
    line = ttk.Frame(inner)
    line.grid(row=row, column=0, sticky="ew")
    line.columnconfigure(0, weight=1)
    app.hdr_exposure_var = tk.DoubleVar(value=app.project.settings.hdr_exposure)
    app.hdr_exposure_value = tk.StringVar(value=f"{app.project.settings.hdr_exposure:.2f}")
    app.hdr_exposure_scale = ttk.Scale(
        line, from_=-6.0, to=6.0, orient=tk.HORIZONTAL, variable=app.hdr_exposure_var,
        command=lambda v: app._on_hdr_exposure(v))
    app.hdr_exposure_scale.grid(row=0, column=0, sticky="ew")
    ttk.Label(line, textvariable=app.hdr_exposure_value, style="Muted.TLabel", width=7,
              anchor=tk.E).grid(row=0, column=1, padx=(6, 0))
    row += 1
    ttk.Label(inner, text="Tone-map white point", style="Muted.TLabel").grid(
        row=row, column=0, sticky="w", pady=(6, 0))
    row += 1
    line = ttk.Frame(inner)
    line.grid(row=row, column=0, sticky="ew")
    line.columnconfigure(0, weight=1)
    app.hdr_white_var = tk.DoubleVar(value=app.project.settings.hdr_white)
    app.hdr_white_value = tk.StringVar(value=f"{app.project.settings.hdr_white:.2f}")
    app.hdr_white_scale = ttk.Scale(
        line, from_=0.25, to=16.0, orient=tk.HORIZONTAL, variable=app.hdr_white_var,
        command=lambda v: app._on_hdr_white(v))
    app.hdr_white_scale.grid(row=0, column=0, sticky="ew")
    ttk.Label(line, textvariable=app.hdr_white_value, style="Muted.TLabel", width=7,
              anchor=tk.E).grid(row=0, column=1, padx=(6, 0))
    row += 1
    app.hdr_deghost_var = tk.BooleanVar(value=app.project.settings.hdr_deghost)
    app.hdr_deghost_check = ttk.Checkbutton(
        inner, text="Deghost moving content", variable=app.hdr_deghost_var,
        command=app._on_hdr_deghost)
    app.hdr_deghost_check.grid(row=row, column=0, sticky="w", pady=(8, 0))
    row += 1
    ttk.Label(inner, text="Exposure override (linear, comma-separated; blank = EXIF)",
              style="Muted.TLabel", wraplength=300, justify=tk.LEFT).grid(
        row=row, column=0, sticky="w", pady=(8, 0))
    row += 1
    app.exposures_var = tk.StringVar(value=app.project.settings.exposures)
    app.exposures_entry = ttk.Entry(inner, textvariable=app.exposures_var)
    app.exposures_entry.grid(row=row, column=0, sticky="ew")
    app.exposures_entry.bind("<FocusOut>", lambda _e: app._on_exposures())
    app.exposures_entry.bind("<Return>", lambda _e: app._on_exposures())
    row += 1

    ttk.Label(inner, text="Advanced film response", style="Accent.TLabel").grid(
        row=row, column=0, sticky="w", pady=(14, 0))
    row += 1
    for key, label, lo, hi, _step in advanced_sliders:
        row = app._add_slider(inner, row, key, label, lo, hi)
    reset = ttk.Button(inner, text="Reset film controls to profile",
                       command=app._apply_profile)
    reset.grid(row=row, column=0, sticky="w", pady=(10, 0))
    app._buttons.append(reset)
    ttk.Label(
        inner,
        text="Values marked from the profile are stored non-destructively in the session "
             "sidecar; the original CR2 files are never modified.",
        style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
    ).grid(row=row + 1, column=0, sticky="w", pady=(8, 0))

# --------------------------------------------------------------- DnD
