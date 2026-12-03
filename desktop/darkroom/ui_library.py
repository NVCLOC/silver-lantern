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
from .library import LutAsset, Recipe, recipe_summary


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
