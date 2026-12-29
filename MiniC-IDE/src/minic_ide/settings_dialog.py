"""Modal toolchain configuration dialog for MiniC IDE."""

from __future__ import annotations

import tkinter as tk
from pathlib import Path
from tkinter import filedialog, ttk
from typing import Callable

from .theme import COLORS, enable_dark_title_bar, ui_font, ui_px
from .toolchain import DEFAULT_MINIC_EXE, DEFAULT_PORTS_FILE
from .widgets import FlatButton


class ToolchainSettingsDialog(tk.Toplevel):
    """Edit the minic.exe and port-catalogue paths with inline validation."""

    def __init__(
        self,
        parent: tk.Misc,
        minic_exe: Path | str,
        ports_file: Path | str,
        on_apply: Callable[[str, str], str | None],
    ) -> None:
        super().__init__(parent)
        self.on_apply = on_apply
        self.saved = False
        self.title("工具链设置 — MiniC IDE")
        self.configure(bg=COLORS["bg"])
        self.transient(parent)
        self.resizable(False, False)
        self.protocol("WM_DELETE_WINDOW", self.cancel)

        self.exe_var = tk.StringVar(value=str(minic_exe))
        self.ports_var = tk.StringVar(value=str(ports_file))
        self.error_var = tk.StringVar(value="")
        self.exe_var.trace_add("write", self._clear_error)
        self.ports_var.trace_add("write", self._clear_error)

        outer = tk.Frame(self, bg=COLORS["bg"])
        outer.pack(fill="both", expand=True, padx=ui_px(24), pady=ui_px(20))
        outer.columnconfigure(0, weight=1)

        tk.Label(
            outer,
            text="MiniC 工具链",
            bg=COLORS["bg"],
            fg=COLORS["text_strong"],
            font=ui_font(15, "bold"),
            anchor="w",
        ).grid(row=0, column=0, sticky="w")
        tk.Label(
            outer,
            text="选择 IDE 调用的编译器与端口目录，保存后会立即用于下一次构建。",
            bg=COLORS["bg"],
            fg=COLORS["muted"],
            font=ui_font(9),
            anchor="w",
        ).grid(row=1, column=0, sticky="w", pady=(ui_px(4), ui_px(16)))

        card = tk.Frame(
            outer,
            bg=COLORS["panel"],
            highlightthickness=1,
            highlightbackground=COLORS["border"],
            highlightcolor=COLORS["border"],
        )
        card.grid(row=2, column=0, sticky="ew")
        card.columnconfigure(0, weight=1)

        self.exe_entry = self._path_row(
            card,
            row=0,
            title="编译器可执行文件",
            hint="minic.exe：负责编译、汇编、链接并生成两份 COE",
            variable=self.exe_var,
            browse=self._browse_exe,
        )
        tk.Frame(card, bg=COLORS["border"], height=1).grid(row=1, column=0, columnspan=2, sticky="ew")
        self.ports_entry = self._path_row(
            card,
            row=2,
            title="端口目录文件",
            hint="ports_minisys_rv.txt：用于语法高亮和 --ports 参数",
            variable=self.ports_var,
            browse=self._browse_ports,
        )

        tk.Label(
            outer,
            text="请选择已存在的文件。保存的路径会写入用户设置，下次启动仍然生效。",
            bg=COLORS["bg"],
            fg=COLORS["faint"],
            font=ui_font(8),
            anchor="w",
        ).grid(row=3, column=0, sticky="w", pady=(ui_px(10), ui_px(2)))

        self.error_label = tk.Label(
            outer,
            textvariable=self.error_var,
            bg=COLORS["bg"],
            fg=COLORS["danger"],
            font=ui_font(9),
            anchor="w",
            justify="left",
            wraplength=ui_px(640),
        )
        self.error_label.grid(row=4, column=0, sticky="ew", pady=(ui_px(4), ui_px(8)))

        actions = tk.Frame(outer, bg=COLORS["bg"])
        actions.grid(row=5, column=0, sticky="ew", pady=(ui_px(4), 0))
        actions.columnconfigure(0, weight=1)
        reset_button = FlatButton(
            actions,
            "恢复默认",
            self._reset_defaults,
            kind="ghost",
            font_size=9,
            padx=8,
            pady=6,
        )
        reset_button.grid(row=0, column=0, sticky="w")
        cancel_button = FlatButton(
            actions,
            "取消",
            self.cancel,
            kind="normal",
            font_size=9,
            padx=14,
            pady=6,
        )
        cancel_button.grid(row=0, column=1, padx=(0, ui_px(8)))
        self.save_button = FlatButton(
            actions,
            "保存",
            self.submit,
            kind="accent",
            bold=True,
            font_size=9,
            padx=20,
            pady=6,
        )
        self.save_button.grid(row=0, column=2)

        self.bind("<Escape>", lambda _event: self.cancel())
        self.bind("<Control-Return>", lambda _event: self.submit())
        enable_dark_title_bar(self)
        self.update_idletasks()
        width = max(self.winfo_reqwidth(), ui_px(680))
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

    # ----------------------------------------------------------------- layout
    def _path_row(
        self,
        parent: tk.Misc,
        *,
        row: int,
        title: str,
        hint: str,
        variable: tk.StringVar,
        browse: Callable[[], None],
    ) -> ttk.Entry:
        block = tk.Frame(parent, bg=COLORS["panel"])
        block.grid(row=row, column=0, columnspan=2, sticky="ew", padx=ui_px(16), pady=ui_px(12))
        block.columnconfigure(0, weight=1)
        tk.Label(
            block,
            text=title,
            bg=COLORS["panel"],
            fg=COLORS["text_strong"],
            font=ui_font(9, "bold"),
            anchor="w",
        ).grid(row=0, column=0, sticky="w")
        tk.Label(
            block,
            text=hint,
            bg=COLORS["panel"],
            fg=COLORS["muted"],
            font=ui_font(8),
            anchor="w",
        ).grid(row=1, column=0, sticky="w", pady=(ui_px(2), ui_px(7)))
        entry = ttk.Entry(block, textvariable=variable, style="Dark.TEntry", font=ui_font(9))
        entry.grid(row=2, column=0, sticky="ew")
        browse_button = FlatButton(
            block, "浏览…", browse, kind="raised", font_size=9, padx=12, pady=6
        )
        browse_button.grid(row=2, column=1, padx=(ui_px(8), 0), sticky="ns")
        return entry

    # ---------------------------------------------------------------- actions
    def _clear_error(self, *_args) -> None:
        if self.error_var.get():
            self.error_var.set("")

    def _browse_exe(self) -> None:
        current = Path(self.exe_var.get().strip().strip('"'))
        initialdir = current.parent if current.parent.is_dir() else self.exe_var.get()
        filename = filedialog.askopenfilename(
            parent=self,
            title="选择 MiniC 编译器",
            initialdir=str(initialdir) if initialdir else None,
            initialfile=current.name if current.name else "minic.exe",
            filetypes=[("MiniC 编译器", "minic.exe"), ("可执行文件", "*.exe"), ("所有文件", "*.*")],
        )
        if filename:
            self.exe_var.set(filename)

    def _browse_ports(self) -> None:
        current = Path(self.ports_var.get().strip().strip('"'))
        initialdir = current.parent if current.parent.is_dir() else self.ports_var.get()
        filename = filedialog.askopenfilename(
            parent=self,
            title="选择 MiniC 端口目录文件",
            initialdir=str(initialdir) if initialdir else None,
            initialfile=current.name if current.name else "ports_minisys_rv.txt",
            filetypes=[("端口目录", "*.txt"), ("所有文件", "*.*")],
        )
        if filename:
            self.ports_var.set(filename)

    def _reset_defaults(self) -> None:
        self.exe_var.set(str(DEFAULT_MINIC_EXE))
        self.ports_var.set(str(DEFAULT_PORTS_FILE))
        self.error_var.set("")

    def submit(self) -> bool:
        exe_text = self.exe_var.get().strip().strip('"')
        ports_text = self.ports_var.get().strip().strip('"')
        if not exe_text:
            self.error_var.set("请填写编译器可执行文件的路径。")
            self.exe_entry.focus_set()
            return False
        if not ports_text:
            self.error_var.set("请填写端口目录文件的路径。")
            self.ports_entry.focus_set()
            return False
        error = self.on_apply(exe_text, ports_text)
        if error:
            self.error_var.set(error)
            self.bell()
            return False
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
        self.exe_entry.focus_set()
        self.wait_window(self)
