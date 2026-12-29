"""Compact current-file Find / Replace bar for the MiniC editor."""

from __future__ import annotations

import tkinter as tk
from tkinter import ttk

from .search import find_matches, replace_all_text
from .theme import COLORS, ui_font, ui_px
from .widgets import FlatButton, Tooltip


class FindReplaceBar(tk.Frame):
    """Find and replace within the active document only.

    The bar owns its query/option state; the real text is always read from the
    editor.  All highlights use tags configured by :class:`CodeEditor`.
    """

    def __init__(self, master: tk.Misc, editor) -> None:
        super().__init__(
            master,
            bg=COLORS["panel"],
            highlightthickness=1,
            highlightbackground=COLORS["border"],
            highlightcolor=COLORS["border"],
        )
        self.editor = editor
        self.visible = False
        self.case_sensitive = False
        self.whole_word = False
        self.replace_shown = False
        self._matches: list[tuple[int, int]] = []
        self._current: int | None = None
        self._origin = 0
        self._suppress_editor_sync = False
        self._skip_next_editor_sync = False

        self.query_var = tk.StringVar(value="")
        self.replace_var = tk.StringVar(value="")
        self.count_var = tk.StringVar(value="0 / 0")
        self.query_var.trace_add("write", self._on_query_changed)

        self.columnconfigure(0, weight=1)
        self._build_find_row()
        self._build_replace_row()
        self._set_replace_visible(False)
        self.grid_remove()

    # ------------------------------------------------------------------ layout
    def _build_find_row(self) -> None:
        row = tk.Frame(self, bg=COLORS["panel"])
        row.grid(row=0, column=0, sticky="ew", padx=ui_px(12), pady=(ui_px(6), ui_px(4)))
        self.find_row = row
        tk.Label(
            row,
            text="查找",
            bg=COLORS["panel"],
            fg=COLORS["muted"],
            font=ui_font(8),
        ).pack(side="left", padx=(0, ui_px(8)))
        self.find_entry = ttk.Entry(
            row,
            textvariable=self.query_var,
            style="Dark.TEntry",
            font=ui_font(9),
            width=36,
        )
        self.find_entry.pack(side="left", ipady=0)
        self.find_entry.bind("<Return>", lambda _e: self._entry_next())
        self.find_entry.bind("<Shift-Return>", lambda _e: self._entry_previous())
        self.find_entry.bind("<Escape>", lambda _e: self._entry_close())
        self.find_entry.bind("<KeyRelease>", self._on_find_key_release, add="+")

        self.previous_button = FlatButton(
            row, "↑", lambda: self._entry_step(-1), kind="ghost", font_size=10, padx=7, pady=3
        )
        self.previous_button.pack(side="left", padx=(ui_px(6), ui_px(1)))
        Tooltip(self.previous_button, "上一个匹配  Shift+Enter")
        self.next_button = FlatButton(
            row, "↓", lambda: self._entry_step(1), kind="ghost", font_size=10, padx=7, pady=3
        )
        self.next_button.pack(side="left", padx=ui_px(1))
        Tooltip(self.next_button, "下一个匹配  Enter")

        self.count_label = tk.Label(
            row,
            textvariable=self.count_var,
            bg=COLORS["panel"],
            fg=COLORS["muted"],
            font=ui_font(8),
            width=9,
            anchor="w",
        )
        self.count_label.pack(side="left", padx=(ui_px(8), ui_px(8)))

        self.case_button = FlatButton(
            row, "Aa", self.toggle_case_sensitive, kind="toggle", font_size=9, padx=7, pady=3, bold=True
        )
        self.case_button.pack(side="left", padx=ui_px(1))
        Tooltip(self.case_button, "区分大小写")
        self.word_button = FlatButton(
            row, "全词", self.toggle_whole_word, kind="toggle", font_size=8, padx=7, pady=3
        )
        self.word_button.pack(side="left", padx=ui_px(1))
        Tooltip(self.word_button, "仅匹配完整标识符/单词")

        self.replace_toggle = FlatButton(
            row, "替换", self.toggle_replace, kind="toggle", font_size=8, padx=8, pady=3
        )
        self.replace_toggle.pack(side="left", padx=(ui_px(8), ui_px(1)))
        Tooltip(self.replace_toggle, "显示替换栏  Ctrl+H")

        self.close_button = FlatButton(
            row, "×", lambda: self.close(focus_editor=True), kind="ghost", font_size=11, padx=7, pady=0
        )
        self.close_button.pack(side="right", padx=(ui_px(4), 0), pady=ui_px(2))
        Tooltip(self.close_button, "关闭查找栏  Esc")

    def _build_replace_row(self) -> None:
        row = tk.Frame(self, bg=COLORS["panel"])
        row.grid(row=1, column=0, sticky="ew", padx=ui_px(12), pady=(ui_px(1), ui_px(7)))
        self.replace_row = row
        tk.Label(
            row,
            text="替换",
            bg=COLORS["panel"],
            fg=COLORS["muted"],
            font=ui_font(8),
        ).pack(side="left", padx=(0, ui_px(8)))
        self.replace_entry = ttk.Entry(
            row,
            textvariable=self.replace_var,
            style="Dark.TEntry",
            font=ui_font(9),
            width=36,
        )
        self.replace_entry.pack(side="left")
        self.replace_entry.bind("<Return>", lambda _e: self.replace_current())
        self.replace_entry.bind("<Escape>", lambda _e: self._entry_close())
        self.replace_button = FlatButton(
            row, "替换", self.replace_current, font_size=8, padx=9, pady=3
        )
        self.replace_button.pack(side="left", padx=(ui_px(8), ui_px(2)))
        self.replace_all_button = FlatButton(
            row, "全部替换", self.replace_all, font_size=8, padx=9, pady=3
        )
        self.replace_all_button.pack(side="left", padx=ui_px(2))

    # ---------------------------------------------------------------- actions
    def show(self, show_replace: bool = False) -> None:
        """Show the bar, seeded from a selected word when one is available."""
        self.visible = True
        self.grid(row=2, column=0, sticky="ew")
        selection = ""
        origin = self._editor_insert_offset()
        try:
            ranges = self.editor.text.tag_ranges("sel")
            if ranges:
                selection = self.editor.text.get(ranges[0], ranges[1])
                counted = self.editor.text.count("1.0", ranges[0], "chars")
                if counted:
                    origin = counted[0]
        except tk.TclError:
            selection = ""
        if not selection or "\n" in selection or "\r" in selection:
            selection = ""
        if selection:
            self._suppress_editor_sync = True
            try:
                self.query_var.set(selection)
            finally:
                self._suppress_editor_sync = False
        self._origin = origin
        self._set_replace_visible(show_replace)
        self.find_entry.focus_set()
        self.find_entry.selection_range(0, "end")
        self.find_entry.icursor("end")
        self.refresh(reset_current=True, origin_offset=self._origin, select=True)
        if show_replace:
            self.replace_entry.focus_set()

    def close(self, *, focus_editor: bool = True) -> None:
        if not self.visible:
            return
        self.visible = False
        self.grid_remove()
        self.editor.clear_search_highlights()
        if focus_editor:
            self.editor.text.focus_set()

    def _entry_close(self):
        self.close(focus_editor=True)
        return "break"

    def toggle_replace(self) -> None:
        self._set_replace_visible(not self.replace_shown)

    def _set_replace_visible(self, visible: bool) -> None:
        self.replace_shown = bool(visible)
        if not hasattr(self, "replace_row"):
            return
        if self.replace_shown:
            self.replace_row.grid()
        else:
            self.replace_row.grid_remove()
        if hasattr(self, "replace_toggle"):
            self.replace_toggle.set_selected(self.replace_shown)

    def toggle_case_sensitive(self) -> None:
        self.case_sensitive = not self.case_sensitive
        self.case_button.set_selected(self.case_sensitive)
        if self.visible:
            self.refresh(reset_current=True, origin_offset=self._origin, select=True)

    def toggle_whole_word(self) -> None:
        self.whole_word = not self.whole_word
        self.word_button.set_selected(self.whole_word)
        if self.visible:
            self.refresh(reset_current=True, origin_offset=self._origin, select=True)

    def _entry_next(self):
        self.next_match()
        return "break"

    def _entry_previous(self):
        self.previous_match()
        return "break"

    def _entry_step(self, direction: int) -> None:
        if self._current is None or not self._matches:
            self.refresh(reset_current=True, origin_offset=self._editor_insert_offset(), select=True)
        if direction > 0:
            self.next_match()
        else:
            self.previous_match()
        self.find_entry.focus_set()

    def _on_query_changed(self, *_args) -> None:
        if not self.visible or self._suppress_editor_sync:
            return
        self.refresh(reset_current=True, origin_offset=self._origin, select=True)

    def _on_find_key_release(self, event=None) -> None:
        if event is not None and event.keysym in {"Return", "Escape", "Up", "Down"}:
            return
        if self.visible and self._current is None and self.query_var.get():
            # Nothing to do when genuinely no match; keeps key events harmless.
            return

    def on_editor_changed(self) -> None:
        """Called by the main window after a user edits the buffer."""
        if not self.visible or self._suppress_editor_sync:
            return
        if self._skip_next_editor_sync:
            self._skip_next_editor_sync = False
            return
        self.refresh(
            reset_current=True,
            origin_offset=self._editor_insert_offset(),
            select=False,
        )

    def refresh(
        self,
        *,
        reset_current: bool = True,
        origin_offset: int | None = None,
        select: bool = False,
    ) -> None:
        text = self.editor.get_content()
        self._matches = find_matches(
            text,
            self.query_var.get(),
            case_sensitive=self.case_sensitive,
            whole_word=self.whole_word,
        )
        if not self._matches:
            self._current = None
        elif reset_current or self._current is None:
            anchor = self._origin if origin_offset is None else origin_offset
            match_index = next(
                (i for i, (start, _end) in enumerate(self._matches) if start >= anchor),
                0,
            )
            self._current = match_index
        else:
            self._current = max(0, min(self._current, len(self._matches) - 1))
        self.editor.set_search_highlights(self._matches, self._current)
        self._update_count()
        if select and self._current is not None:
            self.editor.select_offsets(*self._matches[self._current])

    def _update_count(self) -> None:
        total = len(self._matches)
        if total and self._current is not None:
            self.count_var.set(f"{self._current + 1} / {total}")
        elif total:
            self.count_var.set(f"0 / {total}")
        else:
            self.count_var.set("无结果" if self.query_var.get() else "0 / 0")

    def next_match(self) -> bool:
        if not self.visible:
            return False
        if not self.query_var.get():
            return False
        if not self._matches:
            self.refresh(reset_current=True, origin_offset=self._editor_insert_offset(), select=False)
        if not self._matches:
            self.bell()
            return False
        self._current = 0 if self._current is None else (self._current + 1) % len(self._matches)
        self.editor.set_search_highlights(self._matches, self._current)
        self.editor.select_offsets(*self._matches[self._current])
        self._update_count()
        return True

    def previous_match(self) -> bool:
        if not self.visible:
            return False
        if not self.query_var.get():
            return False
        if not self._matches:
            self.refresh(reset_current=True, origin_offset=self._editor_insert_offset(), select=False)
        if not self._matches:
            self.bell()
            return False
        self._current = (
            len(self._matches) - 1
            if self._current is None
            else (self._current - 1) % len(self._matches)
        )
        self.editor.set_search_highlights(self._matches, self._current)
        self.editor.select_offsets(*self._matches[self._current])
        self._update_count()
        return True

    def replace_current(self) -> bool:
        if not self.visible or not self.query_var.get():
            return False
        if self._current is None or not self._matches:
            self.refresh(reset_current=True, origin_offset=self._editor_insert_offset(), select=False)
        if self._current is None or self._current >= len(self._matches):
            self.bell()
            return False
        start, end = self._matches[self._current]
        replacement = self.replace_var.get()
        text_widget = self.editor.text
        start_index = text_widget.index(f"1.0 + {start} chars")
        end_index = text_widget.index(f"1.0 + {end} chars")
        self._suppress_editor_sync = True
        self._skip_next_editor_sync = True
        try:
            text_widget.edit_separator()
            # Text.replace is a single undoable edit, unlike delete + insert.
            text_widget.replace(start_index, end_index, replacement)
            text_widget.edit_separator()
            text_widget.mark_set("insert", f"{start_index}+{len(replacement)}c")
        finally:
            self._suppress_editor_sync = False
        new_origin = start + len(replacement)
        self._origin = new_origin
        self.refresh(reset_current=True, origin_offset=new_origin, select=True)
        return True

    def replace_all(self) -> int:
        if not self.visible or not self.query_var.get():
            return 0
        new_text, count = replace_all_text(
            self.editor.get_content(),
            self.query_var.get(),
            self.replace_var.get(),
            case_sensitive=self.case_sensitive,
            whole_word=self.whole_word,
        )
        if count == 0:
            self.bell()
            return 0
        self._suppress_editor_sync = True
        self._skip_next_editor_sync = True
        try:
            self.editor.replace_all_text(new_text)
        finally:
            self._suppress_editor_sync = False
        self._origin = 0
        self.refresh(reset_current=True, origin_offset=0, select=True)
        return count

    def _editor_insert_offset(self) -> int:
        result = self.editor.text.count("1.0", "insert", "chars")
        return result[0] if result else 0
