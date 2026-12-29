"""Structure / outline tool window listing functions and global objects."""

from __future__ import annotations

import tkinter as tk
from tkinter import ttk
from typing import Callable, Iterable

from .analysis import SymbolInfo
from .theme import COLORS, ui_font, ui_px
from .widgets import FlatButton, Tooltip


class OutlinePanel(tk.Frame):
    """Grouped tree of the functions and globals found in the active file."""

    def __init__(
        self,
        master: tk.Misc,
        on_activate: Callable[[int, int], None],
        on_hide: Callable[[], None] | None = None,
    ) -> None:
        super().__init__(master, bg=COLORS["panel"], highlightthickness=0, bd=0)
        self.on_activate = on_activate
        self._on_hide = on_hide
        self._symbols: dict[str, SymbolInfo] = {}
        self._last_key: tuple = ()
        self.functions_count = 0
        self.globals_count = 0

        self.columnconfigure(0, weight=1)
        self.rowconfigure(2, weight=1)

        header = tk.Frame(self, bg=COLORS["panel"], height=ui_px(38))
        header.grid(row=0, column=0, sticky="ew")
        header.grid_propagate(False)
        header.columnconfigure(1, weight=1)
        tk.Label(
            header,
            text="结构",
            bg=COLORS["panel"],
            fg=COLORS["text_strong"],
            font=ui_font(9, "bold"),
        ).grid(row=0, column=0, padx=(ui_px(14), ui_px(8)), pady=ui_px(9), sticky="w")
        tk.Label(
            header,
            text="大纲",
            bg=COLORS["panel"],
            fg=COLORS["faint"],
            font=ui_font(8),
        ).grid(row=0, column=1, sticky="w", pady=ui_px(9))
        self.hide_button = FlatButton(
            header, "×", self._hide, kind="ghost", font_size=11, padx=6, pady=0
        )
        self.hide_button.grid(row=0, column=3, padx=(0, ui_px(7)), pady=ui_px(2))
        Tooltip(self.hide_button, "隐藏结构面板")

        tk.Frame(self, bg=COLORS["border"], height=1).grid(row=1, column=0, sticky="ew")

        tree_frame = tk.Frame(self, bg=COLORS["panel"])
        tree_frame.grid(row=2, column=0, sticky="nsew")
        tree_frame.rowconfigure(0, weight=1)
        tree_frame.columnconfigure(0, weight=1)
        self.tree = ttk.Treeview(
            tree_frame,
            style="Outline.Treeview",
            show="tree headings",
            columns=("line",),
            selectmode="browse",
        )
        self.tree.heading("#0", text="名称", anchor="w")
        self.tree.heading("line", text="行", anchor="e")
        self.tree.column("#0", width=ui_px(178), minwidth=ui_px(110), stretch=True)
        self.tree.column("line", width=ui_px(38), minwidth=ui_px(32), stretch=False, anchor="e")
        self.tree.grid(row=0, column=0, sticky="nsew", padx=(ui_px(4), 0), pady=ui_px(5))
        self.scroll = ttk.Scrollbar(tree_frame, orient="vertical", command=self.tree.yview)
        self.scroll.grid(row=0, column=1, sticky="ns")
        self.tree.configure(yscrollcommand=self.scroll.set)
        self.tree.tag_configure("group", foreground=COLORS["muted"], font=ui_font(8, "bold"))
        self.tree.tag_configure("function", foreground=COLORS["function"])
        self.tree.tag_configure("global", foreground=COLORS["global_var"])

        self.empty_label = tk.Label(
            tree_frame,
            text="没有可显示的结构。\n函数定义与全局变量会出现在这里。",
            bg=COLORS["panel"],
            fg=COLORS["faint"],
            font=ui_font(9),
            justify="center",
        )
        self.empty_label.place(relx=0.5, rely=0.48, anchor="center")

        self.tree.bind("<ButtonRelease-1>", self._on_click, add="+")
        self.tree.bind("<Return>", self._on_return, add="+")
        self.set_symbols((), ())

    # ------------------------------------------------------------------ model
    def set_symbols(
        self, functions: Iterable[SymbolInfo], globals_: Iterable[SymbolInfo]
    ) -> None:
        functions_tuple = tuple(functions)
        globals_tuple = tuple(globals_)
        key = (functions_tuple, globals_tuple)
        if key == self._last_key:
            return
        self._last_key = key
        self.functions_count = len(functions_tuple)
        self.globals_count = len(globals_tuple)
        self._symbols.clear()
        for item in self.tree.get_children(""):
            self.tree.delete(item)

        def add_group(group_id: str, title: str, items: tuple[SymbolInfo, ...], tag: str) -> None:
            if not items:
                return
            self.tree.insert("", "end", iid=group_id, text=f" {title}  {len(items)}", values=("",), open=True, tags=("group",))
            for index, symbol in enumerate(items):
                iid = f"{group_id}-{index}"
                self._symbols[iid] = symbol
                self.tree.insert(
                    group_id,
                    "end",
                    iid=iid,
                    text=symbol.signature,
                    values=(str(symbol.line),),
                    tags=(tag,),
                )

        add_group("functions", "函数", functions_tuple, "function")
        add_group("globals", "全局变量", globals_tuple, "global")
        if self._symbols:
            self.empty_label.place_forget()
        else:
            self.empty_label.place(relx=0.5, rely=0.48, anchor="center")
            self.empty_label.lift()

    # ---------------------------------------------------------------- actions
    def _on_click(self, event) -> str | None:
        iid = self.tree.identify_row(event.y)
        return self.activate_iid(iid)

    def _on_return(self, _event=None) -> str | None:
        return self.activate_iid(self.tree.focus())

    def activate_iid(self, iid: str | None) -> str | None:
        symbol = self._symbols.get(iid or "")
        if symbol is None:
            return None
        self.on_activate(symbol.line, symbol.column)
        return "break"

    def _hide(self) -> None:
        if self._on_hide is not None:
            self._on_hide()
