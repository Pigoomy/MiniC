"""Dialog for creating a MiniC source file or a folder."""

from __future__ import annotations

import tkinter as tk
from pathlib import Path
from tkinter import filedialog, ttk

from .theme import COLORS, enable_dark_title_bar, ui_font, ui_px
from .toolchain import absolute_path
from .widgets import FlatButton


class NewItemDialog(tk.Toplevel):
    """Collect a location, a name and a mode (file / folder) with validation."""

    def __init__(
        self, parent: tk.Misc, initial_dir: Path | str, initial_mode: str = "file"
    ) -> None:
        super().__init__(parent)
        self.mode = "file"
        self.saved = False
        self.target_path: Path | None = None
        self.title("新建 — MiniC IDE")
        self.configure(bg=COLORS["bg"])
        self.transient(parent)
        self.resizable(False, False)
        self.protocol("WM_DELETE_WINDOW", self.cancel)

        self.location_var = tk.StringVar(value=str(initial_dir))
        self.name_var = tk.StringVar(value="untitled.mc")
        self.hint_var = tk.StringVar(value=self._mode_hint("file"))
        self.error_var = tk.StringVar(value="")
        self.location_var.trace_add("write", self._clear_error)
        self.name_var.trace_add("write", self._clear_error)

        outer = tk.Frame(self, bg=COLORS["bg"])
        outer.pack(fill="both", expand=True, padx=ui_px(24), pady=ui_px(20))
        outer.columnconfigure(0, weight=1)

        tk.Label(
            outer,
            text="新建",
            bg=COLORS["bg"],
            fg=COLORS["text_strong"],
            font=ui_font(15, "bold"),
            anchor="w",
        ).grid(row=0, column=0, sticky="w")
        tk.Label(
            outer,
            text="创建一个新的 MiniC 源文件，或在工作区中新建文件夹。",
            bg=COLORS["bg"],
            fg=COLORS["muted"],
            font=ui_font(9),
            anchor="w",
        ).grid(row=1, column=0, sticky="w", pady=(ui_px(4), ui_px(14)))

        mode_row = tk.Frame(outer, bg=COLORS["bg"])
        mode_row.grid(row=2, column=0, sticky="ew", pady=(0, ui_px(12)))
        mode_row.columnconfigure(0, weight=1)
        mode_row.columnconfigure(1, weight=1)
        self.file_button = FlatButton(
            mode_row,
            "新建文件",
            lambda: self._set_mode("file"),
            kind="toggle",
            selected=True,
            bold=True,
            font_size=10,
            padx=14,
            pady=9,
        )
        self.file_button.grid(row=0, column=0, sticky="ew", padx=(0, ui_px(6)))
        self.folder_button = FlatButton(
            mode_row,
            "新建文件夹",
            lambda: self._set_mode("folder"),
            kind="toggle",
            bold=True,
            font_size=10,
            padx=14,
            pady=9,
        )
        self.folder_button.grid(row=0, column=1, sticky="ew", padx=(ui_px(6), 0))
        self.hint_label = tk.Label(
            outer,
            textvariable=self.hint_var,
            bg=COLORS["bg"],
            fg=COLORS["muted"],
            font=ui_font(8),
            anchor="w",
        )
        self.hint_label.grid(row=3, column=0, sticky="w", pady=(0, ui_px(8)))

        card = tk.Frame(
            outer,
            bg=COLORS["panel"],
            highlightthickness=1,
            highlightbackground=COLORS["border"],
            highlightcolor=COLORS["border"],
        )
        card.grid(row=4, column=0, sticky="ew")
        card.columnconfigure(1, weight=1)

        tk.Label(
            card, text="位置", bg=COLORS["panel"], fg=COLORS["text_strong"], font=ui_font(9, "bold")
        ).grid(row=0, column=0, sticky="w", padx=(ui_px(14), ui_px(10)), pady=(ui_px(14), ui_px(7)))
        self.location_entry = ttk.Entry(
            card, textvariable=self.location_var, style="Dark.TEntry", font=ui_font(9)
        )
        self.location_entry.grid(row=0, column=1, sticky="ew", pady=(ui_px(12), ui_px(6)))
        self.browse_button = FlatButton(
            card, "浏览…", self._browse_location, kind="raised", font_size=9, padx=12, pady=6
        )
        self.browse_button.grid(row=0, column=2, padx=(ui_px(8), ui_px(14)), pady=(ui_px(12), ui_px(6)))

        tk.Label(
            card, text="名称", bg=COLORS["panel"], fg=COLORS["text_strong"], font=ui_font(9, "bold")
        ).grid(row=1, column=0, sticky="w", padx=(ui_px(14), ui_px(10)), pady=(ui_px(7), ui_px(14)))
        self.name_entry = ttk.Entry(
            card, textvariable=self.name_var, style="Dark.TEntry", font=ui_font(9)
        )
        self.name_entry.grid(row=1, column=1, columnspan=2, sticky="ew", pady=(ui_px(6), ui_px(12)), padx=(0, ui_px(14)))

        self.error_label = tk.Label(
            outer,
            textvariable=self.error_var,
            bg=COLORS["bg"],
            fg=COLORS["danger"],
            font=ui_font(9),
            anchor="w",
            justify="left",
            wraplength=ui_px(700),
        )
        self.error_label.grid(row=5, column=0, sticky="ew", pady=(ui_px(10), ui_px(4)))

        actions = tk.Frame(outer, bg=COLORS["bg"])
        actions.grid(row=6, column=0, sticky="ew", pady=(ui_px(8), 0))
        actions.columnconfigure(0, weight=1)
        self.cancel_button = FlatButton(
            actions, "取消", self.cancel, kind="normal", font_size=9, padx=14, pady=6
        )
        self.cancel_button.grid(row=0, column=1, padx=(0, ui_px(8)))
        self.create_button = FlatButton(
            actions, "创建", self.submit, kind="accent", bold=True, font_size=9, padx=22, pady=6
        )
        self.create_button.grid(row=0, column=2)
        if initial_mode == "folder":
            self._set_mode("folder")

        self.bind("<Escape>", lambda _e: self.cancel())
        self.bind("<Control-Return>", lambda _e: self.submit())
        self.name_entry.bind("<Return>", lambda _e: self.submit())
        self.location_entry.bind("<Return>", lambda _e: self.submit())
        enable_dark_title_bar(self)
        self.update_idletasks()
        width = max(self.winfo_reqwidth(), ui_px(700))
        height = self.winfo_reqheight()
        try:
            parent_x, parent_y = parent.winfo_rootx(), parent.winfo_rooty()
            parent_w, parent_h = parent.winfo_width(), parent.winfo_height()
            if parent_w > 1 and parent_h > 1:
                x = parent_x + max(0, (parent_w - width) // 2)
                y = parent_y + max(0, (parent_h - height) // 2)
            else:
                x = (self.winfo_screenwidth() - width) // 2
                y = (self.winfo_screenheight() - height) // 2
        except tk.TclError:
            x = y = 100
        self.geometry(f"{width}x{height}+{x}+{y}")

    # ---------------------------------------------------------------- helpers
    @staticmethod
    def _mode_hint(mode: str) -> str:
        if mode == "folder":
            return "在当前工作区中创建一个新文件夹；不会切换当前正在编辑的文件。"
        return "创建 .mc 源文件并在编辑器中打开；若名称没有扩展名会自动补上 .mc。"

    def _clear_error(self, *_args) -> None:
        if self.error_var.get():
            self.error_var.set("")

    def _set_mode(self, mode: str) -> None:
        if mode not in {"file", "folder"}:
            return
        old_mode = self.mode
        self.mode = mode
        self.file_button.set_selected(mode == "file")
        self.folder_button.set_selected(mode == "folder")
        self.hint_var.set(self._mode_hint(mode))
        current_name = self.name_var.get().strip()
        if current_name in {"", "untitled.mc", "new_folder"}:
            self.name_var.set("new_folder" if mode == "folder" else "untitled.mc")
        self.error_var.set("")
        if old_mode != mode:
            self.name_entry.focus_set()
            self.name_entry.selection_range(0, "end")
            self.name_entry.icursor("end")

    def _browse_location(self) -> None:
        initial = self.location_var.get().strip().strip('"') or str(Path.home())
        folder = filedialog.askdirectory(
            parent=self,
            title="选择新建位置",
            initialdir=initial,
            mustexist=True,
        )
        if folder:
            self.location_var.set(folder)

    def submit(self) -> bool:
        location_text = self.location_var.get().strip().strip('"')
        if not location_text:
            self.error_var.set("请填写新建位置。")
            self.location_entry.focus_set()
            return False
        location = absolute_path(location_text)
        if not location.is_dir():
            self.error_var.set(f"新建位置不存在或不是文件夹：{location_text}")
            self.location_entry.focus_set()
            return False

        name = self.name_var.get().strip()
        if not name:
            self.error_var.set("请填写名称。")
            self.name_entry.focus_set()
            return False
        if name in {".", ".."} or any(ch in name for ch in '<>:"/\\|?*') or any(ord(ch) < 32 for ch in name):
            self.error_var.set("名称不能包含路径分隔符或 Windows 保留字符：< > : \" / \\ | ? *")
            self.name_entry.focus_set()
            return False
        if self.mode == "file" and not name.lower().endswith(".mc"):
            name += ".mc"
            self.name_var.set(name)
        if name.endswith((" ", ".")):
            self.error_var.set("名称不能以空格或句点结尾。")
            self.name_entry.focus_set()
            return False
        target = location / name
        if target.exists():
            self.error_var.set(f"同名文件或文件夹已存在：{target}")
            self.name_entry.focus_set()
            return False
        self.target_path = target
        self.saved = True
        self.destroy()
        return True

    def cancel(self) -> None:
        self.destroy()

    def show_modal(self) -> None:
        try:
            self.wait_visibility()
            self.grab_set()
        except tk.TclError:
            pass
        self.focus_force()
        self.name_entry.focus_set()
        self.name_entry.selection_range(0, "end")
        self.wait_window(self)
