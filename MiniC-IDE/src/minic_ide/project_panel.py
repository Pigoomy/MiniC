"""Lazy MiniC project tree used by the left tool window."""

from __future__ import annotations

import os
import tkinter as tk
from pathlib import Path
from tkinter import ttk
from typing import Callable

from . import theme
from .theme import COLORS, ui_font, ui_px
from .toolchain import absolute_path
from .widgets import FlatButton, Tooltip


_EXCLUDED_DIRECTORIES = frozenset(
    {
        ".git",
        ".idea",
        ".vscode",
        ".pytest_cache",
        "__pycache__",
        ".venv",
        "venv",
        "node_modules",
        "build",
        "artifacts",
        "screenshots",
        "logs",
        "tmp",
        "bin",
        "obj",
    }
)


def _path_key(path: Path) -> str:
    return os.path.normcase(os.path.abspath(str(path)))


class ProjectPanel(tk.Frame):
    """A compact workspace tree that lists folders and ``.mc`` files.

    Children are scanned only when a folder is opened, which keeps startup
    fast even though the workspace contains compiler binaries and test data.
    """

    def __init__(
        self,
        master: tk.Misc,
        workspace_root: Path | str,
        on_open_file: Callable[[Path], None],
        on_hide: Callable[[], None] | None = None,
    ) -> None:
        super().__init__(master, bg=COLORS["panel"], highlightthickness=0, bd=0)
        self.workspace_root = absolute_path(workspace_root)
        self.on_open_file = on_open_file
        self._on_hide = on_hide
        self._iids: dict[str, Path] = {}
        self._path_to_iid: dict[str, str] = {}
        self._loaded: set[str] = set()
        self._next_id = 0
        self._root_iid = "root"
        self._load_icons()

        self.columnconfigure(0, weight=1)
        self.rowconfigure(2, weight=1)

        header = tk.Frame(self, bg=COLORS["panel"], height=ui_px(38))
        header.grid(row=0, column=0, sticky="ew")
        header.grid_propagate(False)
        header.columnconfigure(1, weight=1)
        tk.Label(
            header,
            text="项目",
            bg=COLORS["panel"],
            fg=COLORS["text_strong"],
            font=ui_font(9, "bold"),
        ).grid(row=0, column=0, padx=(ui_px(14), ui_px(8)), pady=ui_px(9), sticky="w")
        tk.Label(
            header,
            text="工作区",
            bg=COLORS["panel"],
            fg=COLORS["faint"],
            font=ui_font(8),
        ).grid(row=0, column=1, sticky="w", pady=ui_px(9))
        refresh_button = FlatButton(header, "刷新", self.refresh, kind="ghost", font_size=8, padx=5, pady=3)
        refresh_button.grid(row=0, column=2, padx=(0, ui_px(2)), pady=ui_px(4))
        Tooltip(refresh_button, "重新读取工作区目录")
        self.hide_button = FlatButton(
            header, "×", self._hide, kind="ghost", font_size=11, padx=6, pady=0
        )
        self.hide_button.grid(row=0, column=3, padx=(0, ui_px(7)), pady=ui_px(2))
        Tooltip(self.hide_button, "隐藏项目面板")

        tk.Frame(self, bg=COLORS["border"], height=1).grid(row=1, column=0, sticky="ew")

        tree_frame = tk.Frame(self, bg=COLORS["panel"])
        tree_frame.grid(row=2, column=0, sticky="nsew")
        tree_frame.rowconfigure(0, weight=1)
        tree_frame.columnconfigure(0, weight=1)
        self.tree = ttk.Treeview(
            tree_frame,
            style="Project.Treeview",
            show="tree",
            selectmode="browse",
            columns=(),
        )
        self.tree.grid(row=0, column=0, sticky="nsew", padx=(ui_px(4), 0), pady=ui_px(5))
        self.scroll = ttk.Scrollbar(tree_frame, orient="vertical", command=self.tree.yview)
        self.scroll.grid(row=0, column=1, sticky="ns")
        self.tree.configure(yscrollcommand=self.scroll.set)
        self.tree.tag_configure("root", foreground=COLORS["text"], font=ui_font(9, "bold"))
        self.tree.tag_configure("folder", foreground=COLORS["text"])
        self.tree.tag_configure("file", foreground="#B8C0CC")
        self.tree.column("#0", width=ui_px(220), minwidth=ui_px(140), stretch=True)

        self.tree.bind("<<TreeviewOpen>>", self._on_open, add="+")
        self.tree.bind("<<TreeviewClose>>", self._on_close, add="+")
        self.tree.bind("<Double-1>", self._on_double_click, add="+")
        self.tree.bind("<Return>", self._on_return, add="+")

        self.refresh()

    def _load_icons(self) -> None:
        if theme.UI_SCALE >= 1.7:
            icon_px = 32
        elif theme.UI_SCALE >= 1.2:
            icon_px = 24
        else:
            icon_px = 16
        assets = Path(__file__).resolve().parent / "assets"
        self._folder_icon = tk.PhotoImage(master=self, file=str(assets / f"folder_{icon_px}.png"))
        self._folder_open_icon = tk.PhotoImage(
            master=self, file=str(assets / f"folder_open_{icon_px}.png")
        )
        self._file_icon = tk.PhotoImage(master=self, file=str(assets / f"file_mc_{icon_px}.png"))

    # --------------------------------------------------------------- model
    def refresh(self) -> None:
        """Rebuild the root view and collapse previously expanded folders."""
        for item in self.tree.get_children(""):
            self.tree.delete(item)
        self._iids.clear()
        self._path_to_iid.clear()
        self._loaded.clear()
        self._next_id = 0
        self._iids[self._root_iid] = self.workspace_root
        self._path_to_iid[_path_key(self.workspace_root)] = self._root_iid
        self.tree.insert(
            "",
            "end",
            iid=self._root_iid,
            text=" " + self.workspace_root.name,
            image=self._folder_open_icon,
            open=True,
            tags=("root",),
        )
        self._ensure_children(self._root_iid)
        self.tree.item(self._root_iid, open=True)

    def _new_iid(self, prefix: str) -> str:
        self._next_id += 1
        return f"{prefix}-{self._next_id}"

    def _visible_children(self, directory: Path) -> list[tuple[Path, bool]]:
        result: list[tuple[Path, bool]] = []
        try:
            entries = list(os.scandir(directory))
        except OSError:
            return result
        for entry in entries:
            if entry.name.startswith("."):
                continue
            path = directory / entry.name
            try:
                is_dir = entry.is_dir(follow_symlinks=False)
                is_file = entry.is_file(follow_symlinks=False)
            except OSError:
                continue
            if is_dir:
                if entry.name in _EXCLUDED_DIRECTORIES:
                    continue
                result.append((path, True))
            elif is_file and path.suffix.lower() == ".mc":
                result.append((path, False))
        result.sort(key=lambda item: (not item[1], item[0].name.casefold()))
        return result

    def _ensure_children(self, iid: str) -> None:
        if iid in self._loaded or iid not in self._iids:
            return
        directory = self._iids[iid]
        if not directory.is_dir():
            self._loaded.add(iid)
            return
        self._loaded.add(iid)
        for placeholder in self.tree.get_children(iid):
            if placeholder not in self._iids:
                self.tree.delete(placeholder)
        for child_path, is_dir in self._visible_children(directory):
            child_iid = self._new_iid("folder" if is_dir else "file")
            self._iids[child_iid] = child_path
            self._path_to_iid[_path_key(child_path)] = child_iid
            self.tree.insert(
                iid,
                "end",
                iid=child_iid,
                text=child_path.name,
                image=self._folder_icon if is_dir else self._file_icon,
                tags=("folder",) if is_dir else ("file",),
            )
            if is_dir:
                placeholder = child_iid + "-placeholder"
                self.tree.insert(child_iid, "end", iid=placeholder, text="")
                # Mark this folder as not yet loaded.  A real child always has
                # an entry in _iids, so the placeholder is easy to identify.

    def _on_open(self, _event=None) -> None:
        iid = self.tree.focus()
        if iid in self._iids and self._iids[iid].is_dir():
            self._ensure_children(iid)
            self.tree.item(iid, image=self._folder_open_icon)

    def _on_close(self, _event=None) -> None:
        iid = self.tree.focus()
        if iid in self._iids and self._iids[iid].is_dir():
            self.tree.item(iid, image=self._folder_icon)

    # --------------------------------------------------------------- actions
    def _on_double_click(self, event) -> str | None:
        iid = self.tree.identify_row(event.y)
        return self._open_iid(iid)

    def _on_return(self, _event=None) -> str | None:
        return self._open_iid(self.tree.focus())

    def _open_iid(self, iid: str) -> str | None:
        path = self._iids.get(iid)
        if path is None or iid == self._root_iid or path.is_dir():
            return None
        if path.suffix.lower() == ".mc":
            self.on_open_file(path)
            return "break"
        return None

    def _hide(self) -> None:
        if self._on_hide is not None:
            self._on_hide()

    # ----------------------------------------------------------- integration
    def path_for_iid(self, iid: str) -> Path | None:
        return self._iids.get(iid)

    def iid_for_path(self, path: Path | str) -> str | None:
        return self._path_to_iid.get(_path_key(absolute_path(path)))

    def reveal_path(self, path: Path | str) -> bool:
        """Load the ancestors of a workspace file and select it in the tree."""
        target = absolute_path(path)
        try:
            relative = target.relative_to(self.workspace_root)
        except ValueError:
            return False
        current_iid = self._root_iid
        current_path = self.workspace_root
        for part in relative.parts:
            self._ensure_children(current_iid)
            current_path = current_path / part
            child_iid = self._path_to_iid.get(_path_key(current_path))
            if child_iid is None:
                return False
            current_iid = child_iid
            if part != relative.parts[-1] and current_path.is_dir():
                self._ensure_children(current_iid)
                self.tree.item(current_iid, open=True, image=self._folder_open_icon)
        if target.is_dir():
            self._ensure_children(current_iid)
            self.tree.item(current_iid, open=True, image=self._folder_open_icon)
        self.tree.item(self._root_iid, open=True)
        self.tree.selection_set(current_iid)
        self.tree.focus(current_iid)
        self.tree.see(current_iid)
        return True

    def selected_path(self) -> Path | None:
        selection = self.tree.selection()
        return self._iids.get(selection[0]) if selection else None
