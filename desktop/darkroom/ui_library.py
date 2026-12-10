"""Recipe and managed-LUT library panel.

The panel is deliberately thin: validation and file placement live in
:mod:`desktop.darkroom.library`, and the darkroom window owns applying a
recipe to the session. Here we only present an organised, searchable list
with clear import/export actions.
"""

from __future__ import annotations

import tkinter as tk
from pathlib import Path
from tkinter import filedialog, messagebox, simpledialog, ttk

from . import theme
from .library import LibraryError, LutAsset, Recipe, recipe_summary
from .model import FilmSettings


class LibraryPanel(ttk.Frame):
    def __init__(self, parent, app):
        super().__init__(parent, padding=10)
        self.app = app
        self._recipes: list[Recipe] = []
        self._luts: list[LutAsset] = []
        self.columnconfigure(0, weight=1)
        self.rowconfigure(3, weight=1)

        ttk.Label(self, text="RECIPE LIBRARY", style="Accent.TLabel").grid(
            row=0, column=0, sticky="w")
        ttk.Label(
            self,
            text="Engine profiles are read-only. Your recipes keep look, sequence and "
                 "output settings; LUTs are copied into the managed library.",
            style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
        ).grid(row=1, column=0, sticky="w", pady=(3, 6))

        search_row = ttk.Frame(self)
        search_row.grid(row=2, column=0, sticky="new")
        search_row.columnconfigure(0, weight=1)
        self.search_var = tk.StringVar()
        self.search_entry = ttk.Entry(search_row, textvariable=self.search_var,
                                      style="Library.TEntry")
        self.search_entry.grid(row=0, column=0, sticky="ew")
        self.search_entry.bind("<KeyRelease>", lambda _e: self.refresh())
        ttk.Label(search_row, text="filter", style="Muted.TLabel").grid(
            row=0, column=1, padx=(6, 0))

        wrap = ttk.Frame(self)
        wrap.grid(row=3, column=0, sticky="nsew", pady=(6, 4))
        self.rowconfigure(3, weight=1)
        wrap.columnconfigure(0, weight=1)
        wrap.rowconfigure(0, weight=1)
        self.recipe_tree = ttk.Treeview(
            wrap, columns=("name", "kind"), show="headings", selectmode="browse",
            height=4, style="Queue.Treeview",
        )
        self.recipe_tree.heading("name", text="RECIPE")
        self.recipe_tree.heading("kind", text="SOURCE")
        self.recipe_tree.column("name", width=205, minwidth=120, stretch=True)
        self.recipe_tree.column("kind", width=78, minwidth=60, stretch=False)
        self.recipe_tree.grid(row=0, column=0, sticky="nsew")
        rsb = ttk.Scrollbar(wrap, orient=tk.VERTICAL, command=self.recipe_tree.yview)
        rsb.grid(row=0, column=1, sticky="ns")
        self.recipe_tree.configure(yscrollcommand=rsb.set)
        self.recipe_tree.tag_configure("engine", foreground=theme.MUTED)
        self.recipe_tree.tag_configure("user", foreground=theme.FG)
        self.recipe_tree.bind("<<TreeviewSelect>>", lambda _e: self._show_recipe())
        self.recipe_tree.bind("<Double-1>", lambda _e: self.apply_recipe())

        buttons = ttk.Frame(self)
        buttons.grid(row=4, column=0, sticky="ew", pady=(2, 6))
        for col, (text, command) in enumerate((
                ("Apply", self.apply_recipe),
                ("Save current…", self.save_current),
                ("Import…", self.import_recipes),
                ("Export…", self.export_recipe),
                ("Delete", self.delete_recipe))):
            b = ttk.Button(buttons, text=text, command=command, style="Small.TButton")
            b.grid(row=col // 3, column=col % 3, sticky="ew", padx=(0, 4), pady=(0, 3))
            buttons.columnconfigure(col % 3, weight=1)

        self.recipe_detail = tk.StringVar(value="Select a recipe to see its look.")
        ttk.Label(self, textvariable=self.recipe_detail, style="Muted.TLabel",
                  wraplength=300, justify=tk.LEFT).grid(row=5, column=0, sticky="w")

        ttk.Separator(self, orient=tk.HORIZONTAL).grid(row=6, column=0, sticky="ew",
                                                       pady=(10, 8))
        ttk.Label(self, text="LUT LIBRARY", style="Accent.TLabel").grid(
            row=7, column=0, sticky="w")
        ttk.Label(
            self,
            text="Managed .cube / .sl3d copies. Removing one never touches the original.",
            style="Muted.TLabel", wraplength=300, justify=tk.LEFT,
        ).grid(row=8, column=0, sticky="w", pady=(3, 6))

        lwrap = ttk.Frame(self)
        lwrap.grid(row=9, column=0, sticky="nsew", pady=(0, 4))
        self.rowconfigure(9, weight=1)
        lwrap.columnconfigure(0, weight=1)
        lwrap.rowconfigure(0, weight=1)
        self.lut_tree = ttk.Treeview(
            lwrap, columns=("name", "size"), show="headings", selectmode="browse",
            height=3, style="Queue.Treeview",
        )
        self.lut_tree.heading("name", text="LUT")
        self.lut_tree.heading("size", text="SIZE")
        self.lut_tree.column("name", width=220, minwidth=120, stretch=True)
        self.lut_tree.column("size", width=62, minwidth=50, stretch=False)
        self.lut_tree.grid(row=0, column=0, sticky="nsew")
        lsb = ttk.Scrollbar(lwrap, orient=tk.VERTICAL, command=self.lut_tree.yview)
        lsb.grid(row=0, column=1, sticky="ns")
        self.lut_tree.configure(yscrollcommand=lsb.set)
        self.lut_tree.bind("<Double-1>", lambda _e: self.use_lut())

        lut_buttons = ttk.Frame(self)
        lut_buttons.grid(row=10, column=0, sticky="ew", pady=(2, 4))
        for col, (text, command) in enumerate((
                ("Use", self.use_lut),
                ("Import…", self.import_lut),
                ("Remove", self.remove_lut),
                ("Clear", self.clear_lut))):
            b = ttk.Button(lut_buttons, text=text, command=command, style="Small.TButton")
            b.grid(row=0, column=col, sticky="ew", padx=(0, 4))
            lut_buttons.columnconfigure(col, weight=1)

        self.warning_var = tk.StringVar(value="")
        ttk.Label(self, textvariable=self.warning_var, style="Muted.TLabel",
                  wraplength=300, justify=tk.LEFT, foreground=theme.DANGER).grid(
            row=11, column=0, sticky="w", pady=(4, 0))

        self.refresh()

    # ---- data ------------------------------------------------------------
    def refresh(self) -> None:
        query = self.search_var.get().strip().casefold()
        selected_recipe = self.selected_recipe()
        selected_lut = self.selected_lut()
        try:
            recipes = self.app.recipe_store.all()
        except Exception as exc:  # library errors are presented, not swallowed
            self.warning_var.set(f"Recipe library: {exc}")
            recipes = []
        warnings = list(self.app.recipe_store.warnings)
        self._recipes = [r for r in recipes
                         if not query or query in r.name.casefold()
                         or query in " ".join(r.tags).casefold()
                         or query in r.description.casefold()]
        self.recipe_tree.delete(*self.recipe_tree.get_children(""))
        for recipe in self._recipes:
            kind = "engine" if recipe.source == "engine" else "user"
            self.recipe_tree.insert("", "end", iid=recipe.key,
                                    values=(recipe.name, kind.upper()), tags=(kind,))
        if selected_recipe is not None:
            self._select_tree(self.recipe_tree, selected_recipe.key)

        try:
            self._luts = self.app.lut_library.list()
        except OSError as exc:
            self._luts = []
            warnings.append(f"LUT library: {exc}")
        self.lut_tree.delete(*self.lut_tree.get_children(""))
        for asset in self._luts:
            size = f"{asset.size / 1024:0.0f} KB" if asset.size >= 1024 else f"{asset.size} B"
            self.lut_tree.insert("", "end", iid=str(asset.path),
                                 values=(asset.label, size))
        if selected_lut is not None:
            self._select_tree(self.lut_tree, str(selected_lut.path))

        self.warning_var.set(warnings[0] if warnings else "")
        self._show_recipe()

    def _select_tree(self, tree: ttk.Treeview, iid: str) -> None:
        if iid and tree.exists(iid):
            tree.selection_set(iid)
            tree.see(iid)

    def selected_recipe(self) -> Recipe | None:
        sel = self.recipe_tree.selection()
        if not sel:
            return None
        return next((r for r in self._recipes if r.key == sel[0]), None)

    def selected_lut(self) -> LutAsset | None:
        sel = self.lut_tree.selection()
        if not sel:
            return None
        return next((a for a in self._luts if str(a.path) == sel[0]), None)

    def _show_recipe(self) -> None:
        recipe = self.selected_recipe()
        if recipe is None:
            self.recipe_detail.set("Select a recipe to see its look.")
            return
        lut = recipe.lut.title or recipe.lut.filename if recipe.lut else "no LUT"
        self.recipe_detail.set(
            f"{recipe.name}\n{recipe_summary(recipe)}\nLUT: {lut}\n"
            f"Output: {recipe.settings.format.upper()} · {recipe.settings.fusion} · "
            f"{recipe.settings.mode}")

    # ---- recipe actions --------------------------------------------------
    def apply_recipe(self) -> None:
        recipe = self.selected_recipe()
        if recipe is None:
            self.app.status_var.set("Select a recipe first.")
            return
        self.app.apply_recipe(recipe)

    def save_current(self) -> None:
        parent = self.winfo_toplevel()
        name = simpledialog.askstring("Save recipe", "Recipe name:", parent=parent)
        if not name:
            return
        tags = simpledialog.askstring(
            "Save recipe", "Tags (comma separated, optional):", parent=parent) or ""
        description = simpledialog.askstring(
            "Save recipe", "Short description (optional):", parent=parent) or ""
        self.app.save_current_recipe(
            name, description=description,
            tags=[t.strip() for t in tags.split(",") if t.strip()])
        self.refresh()

    def import_recipes(self) -> None:
        files = filedialog.askopenfilenames(
            parent=self.winfo_toplevel(), title="Import recipes",
            filetypes=(("Silver Lantern recipe", "*.json"), ("All files", "*.*")))
        if not files:
            return
        self.app.import_recipe_files([Path(f) for f in files])
        self.refresh()

    def export_recipe(self) -> None:
        recipe = self.selected_recipe()
        if recipe is None:
            self.app.status_var.set("Select a recipe to export.")
            return
        path = filedialog.asksaveasfilename(
            parent=self.winfo_toplevel(), title="Export recipe",
            defaultextension=".json", initialfile=f"{recipe.name}.json",
            filetypes=(("Silver Lantern recipe", "*.json"),))
        if path:
            self.app.export_recipe(recipe, Path(path))

    def delete_recipe(self) -> None:
        recipe = self.selected_recipe()
        if recipe is None:
            return
        if recipe.source == "engine":
            messagebox.showinfo("Recipe library", "Built-in engine recipes are read-only.",
                                parent=self.winfo_toplevel())
            return
        if not messagebox.askyesno(
                "Delete recipe", f"Remove “{recipe.name}” from the recipe library?\n\n"
                "This deletes only the JSON recipe; photographs and LUTs are kept.",
                parent=self.winfo_toplevel()):
            return
        self.app.delete_recipe(recipe)
        self.refresh()

    # ---- LUT actions -----------------------------------------------------
    def import_lut(self) -> None:
        path = filedialog.askopenfilename(
            parent=self.winfo_toplevel(), title="Import a 3D LUT",
            filetypes=(("3D LUT", "*.cube *.sl3d"), ("All files", "*.*")))
        if not path:
            return
        asset = self.app.import_lut(Path(path))
        self.refresh()
        if asset is not None:
            self._select_tree(self.lut_tree, str(asset.path))

    def use_lut(self) -> None:
        asset = self.selected_lut()
        if asset is None:
            self.app.status_var.set("Select a LUT first.")
            return
        self.app.use_lut(asset)

    def remove_lut(self) -> None:
        asset = self.selected_lut()
        if asset is None:
            return
        if not messagebox.askyesno(
                "Remove LUT", f"Remove the managed copy “{asset.label}”?\n\n"
                "The file you originally imported is not deleted.",
                parent=self.winfo_toplevel()):
            return
        self.app.remove_lut(asset)
        self.refresh()

    def clear_lut(self) -> None:
        self.app.clear_lut()
        self.refresh()


class LibraryMixin:
    """Recipe and managed-LUT library actions mixed into DarkroomApp."""

    def show_library(self) -> tk.Toplevel | None:
        """Open or focus the recipe/LUT library window."""
        if self._library_window is not None:
            try:
                if self._library_window.winfo_exists():
                    self._library_window.deiconify()
                    self._library_window.lift()
                    return self._library_window
            except tk.TclError:
                pass
        win = tk.Toplevel(self.root)
        win.title("Silver Lantern - Recipe & LUT Library")
        win.configure(background=theme.BG)
        win.geometry("440x720+120+80")
        win.minsize(390, 600)
        try:
            if getattr(self, "_window_icon", None) is not None:
                win.iconphoto(True, self._window_icon)
        except tk.TclError:
            pass
        panel = LibraryPanel(win, self)
        panel.pack(fill=tk.BOTH, expand=True)
        self._library_window = win
        self.library_panel = panel
        win.protocol("WM_DELETE_WINDOW", self._close_library)

        def _gone(_event=None):
            # Keep the application-level reference truthful if the window is
            # closed through the window manager or a child destroy.
            if self._library_window is win:
                self._library_window = None
                self.library_panel = None
        win.bind("<Destroy>", _gone, add="+")
        win.after(60, lambda: panel.recipe_tree.focus_set())
        return win

    def _close_library(self) -> None:
        if self._library_window is not None:
            try:
                self._library_window.destroy()
            except tk.TclError:
                pass
        self._library_window = None
        self.library_panel = None

    def _refresh_library(self) -> None:
        panel = self.library_panel
        if panel is None:
            return
        try:
            if panel.winfo_exists():
                panel.refresh()
        except tk.TclError:
            self.library_panel = None

    def apply_recipe(self, recipe: Recipe) -> None:
        try:
            settings, warnings = self.recipe_store.apply(recipe, self.project.settings)
        except (LibraryError, ValueError) as exc:
            messagebox.showerror("Recipe library", str(exc))
            return
        self.project.settings = settings.validate()
        self._load_settings_controls()
        self._sync_look_labels()
        self._save_settings()
        self._schedule_preview()
        self.status_var.set(f"Applied recipe “{recipe.name}”.")
        if warnings:
            self.status_var.set(f"Applied recipe “{recipe.name}” — {warnings[0]}")
        self._refresh_library()

    def settings_for_recipe(self, key: str) -> tuple[FilmSettings, list[str]]:
        if not key:
            return FilmSettings.from_dict(self.project.settings.to_dict()), []
        recipe = self.recipe_store.get(key)
        if recipe is None:
            raise LibraryError("that recipe is no longer in the library; refresh the library")
        return self.recipe_store.apply(recipe, self.project.settings)

    def save_current_recipe(self, name: str, *, description: str = "",
                            tags: list[str] | None = None) -> Recipe | None:
        try:
            recipe = self.recipe_store.save(
                name, self.project.settings, description=description, tags=tags or ())
        except (LibraryError, ValueError) as exc:
            messagebox.showerror("Recipe library", str(exc))
            return None
        self.status_var.set(f"Saved recipe “{recipe.name}” in the recipe library.")
        self._refresh_library()
        return recipe

    def import_recipe_files(self, files: list[Path]) -> int:
        added = 0
        warnings: list[str] = []
        errors: list[str] = []
        for path in files:
            try:
                recipe, notes = self.recipe_store.import_file(path)
            except (LibraryError, ValueError) as exc:
                errors.append(f"{path.name}: {exc}")
                continue
            added += 1
            warnings.extend(notes)
        self._refresh_library()
        if errors:
            self.status_var.set(f"Imported {added} recipe(s); {len(errors)} failed: {errors[0]}")
            messagebox.showerror("Recipe import", "\n".join(errors[:8]))
        elif warnings:
            self.status_var.set(f"Imported {added} recipe(s). {warnings[0]}")
        else:
            self.status_var.set(f"Imported {added} recipe(s) into the library.")
        return added

    def export_recipe(self, recipe: Recipe, path: Path) -> Path | None:
        try:
            out = self.recipe_store.export(recipe, path)
        except LibraryError as exc:
            messagebox.showerror("Recipe export", str(exc))
            return None
        self.status_var.set(f"Exported “{recipe.name}” to {out}.")
        return out

    def delete_recipe(self, recipe: Recipe) -> bool:
        try:
            removed = self.recipe_store.delete(recipe)
        except LibraryError as exc:
            messagebox.showerror("Recipe library", str(exc))
            return False
        if removed:
            self.status_var.set(f"Deleted recipe “{recipe.name}”.")
        return removed

    def import_lut(self, path: Path) -> LutAsset | None:
        try:
            asset = self.lut_library.import_file(path)
        except LibraryError as exc:
            messagebox.showerror("LUT library", str(exc))
            return None
        self.status_var.set(f"Imported LUT “{asset.label}” into the managed library.")
        self._refresh_library()
        return asset

    def use_lut(self, asset: LutAsset) -> None:
        self.project.settings.lut = str(asset.path)
        self._sync_look_labels()
        self._save_settings_soon()
        self.status_var.set(f"Using LUT “{asset.label}” before the film recipe.")
        self._request_preview(False)   # after the status, so preview progress is not hidden

    def remove_lut(self, asset: LutAsset) -> bool:
        try:
            removed = self.lut_library.remove(asset)
        except LibraryError as exc:
            messagebox.showerror("LUT library", str(exc))
            return False
        if removed:
            if self.project.settings.lut and Path(self.project.settings.lut) == asset.path:
                self.project.settings.lut = ""
                self._sync_look_labels()
                self._save_settings_soon()
                self._request_preview(False)
            self.status_var.set(f"Removed the managed LUT “{asset.label}”.")
        self._refresh_library()
        return removed

