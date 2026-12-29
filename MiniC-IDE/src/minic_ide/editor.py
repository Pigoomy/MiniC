"""Reusable dark code-editor widget with PyCharm-style editing aids."""

from __future__ import annotations

import tkinter as tk
from tkinter import font as tkfont
from tkinter import ttk
from typing import Callable, Iterable, Sequence

from .analysis import FoldRegion
from .editing import (
    BRACKET_PAIRS,
    CLOSERS,
    INDENT_WIDTH,
    OPENERS,
    dedent_only_whitespace_prefix,
    dedent_whitespace,
    find_bracket_match,
    indent_for_enter,
    leading_whitespace,
)
from .theme import COLORS, EDITOR_FONT_FAMILY, style_text_widget, ui_px


class CodeEditor(tk.Frame):
    """A Text widget wrapped with gutter, folding, brackets and indentation."""

    TAB_SPACES = INDENT_WIDTH

    def __init__(self, master: tk.Misc, font_size: int = 12) -> None:
        super().__init__(master, bg=COLORS["bg"], borderwidth=0, highlightthickness=0)
        self.rowconfigure(0, weight=1)
        self.columnconfigure(2, weight=1)
        self.on_content_changed: Callable[[], None] | None = None
        self.on_cursor_changed: Callable[[int, int], None] | None = None
        self._silent = False
        self._gutter_visible = True
        self._problem_line: int | None = None
        self._hscroll_shown = True
        self._fold_regions: tuple[FoldRegion, ...] = ()
        self._collapsed_folds: set[tuple[str, int, int, str]] = set()
        spacing = ui_px(2)

        self.font = tkfont.Font(family=EDITOR_FONT_FAMILY, size=font_size)

        # A real PyCharm-style folding column: one chevron per foldable start line.
        self.fold_gutter = tk.Text(
            self,
            width=2,
            padx=ui_px(2),
            pady=ui_px(10),
            bg=COLORS["gutter"],
            fg=COLORS["fold_gutter"],
            font=self.font,
            state="disabled",
            takefocus=0,
            cursor="hand2",
            relief="flat",
            borderwidth=0,
            highlightthickness=0,
            wrap="none",
            spacing1=spacing,
            spacing3=spacing,
            selectbackground=COLORS["gutter"],
            inactiveselectbackground=COLORS["gutter"],
        )
        self.fold_gutter.grid(row=0, column=0, sticky="ns")

        self.gutter = tk.Text(
            self,
            width=5,
            padx=ui_px(8),
            pady=ui_px(10),
            bg=COLORS["gutter"],
            fg=COLORS["gutter_fg"],
            font=self.font,
            state="disabled",
            takefocus=0,
            cursor="arrow",
            relief="flat",
            borderwidth=0,
            highlightthickness=0,
            wrap="none",
            spacing1=spacing,
            spacing3=spacing,
            selectbackground=COLORS["gutter"],
            inactiveselectbackground=COLORS["gutter"],
        )
        self.gutter.grid(row=0, column=1, sticky="ns")

        self.text = tk.Text(
            self,
            font=self.font,
            undo=True,
            autoseparators=True,
            maxundo=-1,
            wrap="none",
            tabs=(self.font.measure(" " * self.TAB_SPACES),),
            spacing1=spacing,
            spacing3=spacing,
        )
        style_text_widget(self.text)
        # Keep the current match blue even while keyboard focus is in the Find bar.
        self.text.configure(inactiveselectbackground=COLORS["selection"])
        self.text.grid(row=0, column=2, sticky="nsew")

        self.vscroll = ttk.Scrollbar(self, orient="vertical", command=self.text.yview)
        self.vscroll.grid(row=0, column=3, sticky="ns")
        self.hscroll = ttk.Scrollbar(self, orient="horizontal", command=self.text.xview)
        self.hscroll.grid(row=1, column=2, sticky="ew")
        self.text.configure(
            yscrollcommand=self._on_vertical_scroll,
            xscrollcommand=self._on_horizontal_scroll,
        )

        # Background tags, from lowest to highest priority.  Syntax foreground
        # tags added later by the highlighter never set backgrounds.
        self.text.tag_configure("current_line", background=COLORS["current_line"])
        self.text.tag_configure("problem_line", background=COLORS["error_soft"])
        self.text.tag_configure("search_match", background=COLORS["search_match"])
        self.text.tag_configure("search_current", background=COLORS["search_current"])
        self.text.tag_configure("bracket_match", background=COLORS["bracket_match"])
        self.text.tag_lower("current_line")
        self.text.tag_raise("problem_line", "current_line")
        self.text.tag_raise("search_match", "problem_line")
        self.text.tag_raise("search_current", "search_match")
        self.text.tag_raise("bracket_match", "search_current")
        self.text.tag_configure("fold_hidden", elide=True)

        self.gutter.tag_configure("current_lineno", foreground=COLORS["text_strong"])
        self.gutter.tag_configure("problem_lineno", foreground=COLORS["error"])
        self.gutter.tag_configure("fold_hidden", elide=True)
        self.fold_gutter.tag_configure("fold_collapsed", foreground=COLORS["fold_gutter_active"])
        self.fold_gutter.tag_configure("fold_hidden", elide=True)

        self._bind_events()
        self._refresh_line_numbers()
        self._update_current_line(notify=False)

    # ------------------------------------------------------------ editor API
    def get_content(self) -> str:
        return self.text.get("1.0", "end-1c")

    def set_content(self, content: str) -> None:
        """Replace the whole buffer as a fresh, non-dirty undo generation."""
        self._silent = True
        try:
            self.text.delete("1.0", "end")
            self.text.insert("1.0", content)
            self.text.edit_reset()
            self.text.edit_modified(False)
            self.text.mark_set("insert", "1.0")
            self.text.see("1.0")
        finally:
            self._silent = False
        self.clear_problem_marker()
        self.clear_search_highlights()
        self._collapsed_folds.clear()
        self._fold_regions = ()
        self._refresh_line_numbers()
        self._update_current_line(notify=True)

    def undo(self, _event=None):
        try:
            self.text.edit_undo()
        except tk.TclError:
            pass
        return "break"

    def redo(self, _event=None):
        try:
            self.text.edit_redo()
        except tk.TclError:
            pass
        return "break"

    # ----------------------------------------------------------- problem marks
    def mark_problem_line(self, line: int) -> None:
        self.clear_problem_marker()
        total_lines = int(self.text.index("end-1c").split(".")[0])
        line = max(1, min(int(line), total_lines))
        self._problem_line = line
        self.text.tag_add("problem_line", f"{line}.0", f"{line}.end + 1c")
        self.gutter.tag_add("problem_lineno", f"{line}.0", f"{line}.end + 1c")

    def clear_problem_marker(self) -> None:
        self._problem_line = None
        self.text.tag_remove("problem_line", "1.0", "end")
        self.gutter.tag_remove("problem_lineno", "1.0", "end")

    def reveal_location(self, line: int, column: int, *, mark: bool = True) -> None:
        """Move the caret to a 1-based compiler location and scroll it in."""
        total_lines = int(self.text.index("end-1c").split(".")[0])
        line = max(1, min(int(line), total_lines))
        self.unfold_line(line)
        line_length = len(self.text.get(f"{line}.0", f"{line}.end"))
        offset = max(0, min(int(column) - 1, line_length))
        self.text.mark_set("insert", f"{line}.{offset}")
        self.text.see(f"{line}.{offset}")
        self.text.focus_set()
        if mark:
            self.mark_problem_line(line)
        self._update_current_line(notify=True)

    def set_gutter_visible(self, visible: bool) -> None:
        """Show or hide the gutter and folding column without touching text."""
        self._gutter_visible = bool(visible)
        if self._gutter_visible:
            self.fold_gutter.grid()
            self.gutter.grid()
            self._refresh_line_numbers()
            self._update_current_line(notify=False)
        else:
            self.fold_gutter.grid_remove()
            self.gutter.grid_remove()

    # ------------------------------------------------------------- code folding
    def set_fold_regions(self, regions: Iterable[FoldRegion]) -> None:
        """Replace foldable regions from the latest structure analysis."""
        cleaned = tuple(region for region in regions if region.end_line > region.start_line)
        valid_keys = {region.key() for region in cleaned}
        self._collapsed_folds.intersection_update(valid_keys)
        self._fold_regions = cleaned
        self._render_fold_state()
        self._update_current_line(notify=False)

    def fold_regions(self) -> tuple[FoldRegion, ...]:
        return self._fold_regions

    def is_line_folded(self, line: int) -> bool:
        for region in self._fold_regions:
            if region.start_line == line:
                return region.key() in self._collapsed_folds
        return False

    def toggle_fold_at_line(self, line: int) -> bool:
        candidate = None
        for region in self._fold_regions:
            if region.start_line == int(line) and region.end_line > region.start_line:
                candidate = region
                break
        if candidate is None:
            return False
        key = candidate.key()
        if key in self._collapsed_folds:
            self._collapsed_folds.remove(key)
        else:
            self._collapsed_folds.add(key)
            cursor_line = int(self.text.index("insert").split(".")[0])
            if candidate.start_line < cursor_line <= candidate.end_line:
                self.text.mark_set("insert", f"{candidate.start_line}.0")
        self._render_fold_state()
        self._update_current_line(notify=True)
        return True

    def unfold_line(self, line: int) -> bool:
        """Expand every fold that hides the given logical line."""
        changed = False
        for region in self._fold_regions:
            key = region.key()
            if key in self._collapsed_folds and region.start_line < line <= region.end_line:
                self._collapsed_folds.remove(key)
                changed = True
        if changed:
            self._render_fold_state()
        return changed

    def _render_fold_state(self) -> None:
        total_lines = int(self.text.index("end-1c").split(".")[0])
        for widget in (self.text, self.gutter, self.fold_gutter):
            widget.tag_remove("fold_hidden", "1.0", "end")

        markers = [" "] * total_lines
        effective_collapsed: list[tuple[int, int]] = []
        for region in self._fold_regions:
            start = max(1, int(region.start_line))
            end = min(int(region.end_line), total_lines)
            if start >= end or start > total_lines:
                continue
            collapsed = region.key() in self._collapsed_folds
            markers[start - 1] = "▸" if collapsed else "▾"
            if collapsed:
                effective_collapsed.append((start, end))

        self.fold_gutter.configure(state="normal")
        self.fold_gutter.delete("1.0", "end")
        self.fold_gutter.insert("1.0", "\n".join(markers))
        self.fold_gutter.configure(state="disabled")
        for start, end in effective_collapsed:
            self.fold_gutter.tag_add("fold_collapsed", f"{start}.0", f"{start}.end")
            for widget in (self.text, self.gutter, self.fold_gutter):
                widget.tag_add("fold_hidden", f"{start + 1}.0", f"{end}.end + 1c")

        first = self.text.yview()[0]
        self.gutter.yview_moveto(first)
        self.fold_gutter.yview_moveto(first)

    def _on_fold_gutter_click(self, event) -> str | None:
        try:
            index = self.fold_gutter.index(f"@{event.x},{event.y}")
        except tk.TclError:
            return None
        line = int(index.split(".")[0])
        if self.toggle_fold_at_line(line):
            self.text.focus_set()
            return "break"
        self.text.focus_set()
        return None

    # --------------------------------------------------------------- search API
    def set_search_highlights(
        self, spans: Sequence[tuple[int, int]], current_index: int | None = None
    ) -> None:
        self.text.tag_remove("search_match", "1.0", "end")
        self.text.tag_remove("search_current", "1.0", "end")
        for index, (start, end) in enumerate(spans):
            tag = "search_current" if index == current_index else "search_match"
            self.text.tag_add(tag, f"1.0 + {start} chars", f"1.0 + {end} chars")

    def clear_search_highlights(self) -> None:
        self.text.tag_remove("search_match", "1.0", "end")
        self.text.tag_remove("search_current", "1.0", "end")

    def select_offsets(self, start: int, end: int) -> None:
        """Select a character range, unfolding it first when necessary."""
        start_index = self.text.index(f"1.0 + {start} chars")
        end_index = self.text.index(f"1.0 + {end} chars")
        line = int(start_index.split(".")[0])
        if self.unfold_line(line):
            self._render_fold_state()
        self.text.tag_remove("sel", "1.0", "end")
        self.text.tag_add("sel", start_index, end_index)
        self.text.mark_set("insert", end_index)
        self.text.see(start_index)

    def replace_all_text(self, new_text: str) -> None:
        """Replace the whole buffer as one undoable edit, keeping the viewport."""
        top_line = self.text.index("@0,0")
        old_insert_line = int(self.text.index("insert").split(".")[0])
        view = self.text.yview()[0]
        self.text.edit_separator()
        # Tk's Text.replace performs delete+insert as a single undo step.
        self.text.replace("1.0", "end-1c", new_text)
        self.text.edit_separator()
        total_lines = int(self.text.index("end-1c").split(".")[0])
        target_line = max(1, min(old_insert_line, total_lines))
        self.text.mark_set("insert", f"{target_line}.0")
        self.text.see(top_line)
        self.text.yview_moveto(view)

    # --------------------------------------------------------------- events
    def _bind_events(self) -> None:
        self.text.bind("<<Modified>>", self._on_modified, add="+")
        self.text.bind("<KeyRelease>", self._on_cursor_moved, add="+")
        self.text.bind("<ButtonRelease-1>", self._on_cursor_moved, add="+")
        self.text.bind("<KeyPress>", self._on_key_press, add="+")
        self.text.bind("<Return>", self._auto_indent_return, add="+")
        self.text.bind("<BackSpace>", self._on_backspace, add="+")
        self.text.bind("<Tab>", self._insert_tab, add="+")
        self.text.bind("<Shift-Tab>", self._dedent_tab, add="+")
        self.text.bind("<Control-z>", self.undo, add="+")
        self.text.bind("<Control-y>", self.redo, add="+")
        self.text.bind("<Control-Shift-Z>", self.redo, add="+")
        self.text.bind("<Control-Shift-z>", self.redo, add="+")
        self.gutter.bind("<Button-1>", lambda _e: self.text.focus_set(), add="+")
        self.fold_gutter.bind("<Button-1>", self._on_fold_gutter_click, add="+")

    # ---------------------------------------------------------- editing rules
    def _on_key_press(self, event):
        if getattr(event, "state", 0) & 0x4:  # leave Control/AltGr shortcuts alone
            return None
        char = getattr(event, "char", "")
        if not char:
            return None
        has_selection = bool(self.text.tag_ranges("sel"))
        if char in OPENERS:
            self._insert_bracket_pair(char, has_selection)
            return "break"
        if char in CLOSERS and not has_selection:
            if self._handle_closing_bracket(char):
                return "break"
        return None

    def _insert_bracket_pair(self, opener: str, has_selection: bool) -> None:
        closer = BRACKET_PAIRS[opener]
        if has_selection:
            first = self.text.index("sel.first")
            last = self.text.index("sel.last")
            selected = self.text.get(first, last)
            self.text.delete(first, last)
            self.text.insert(first, opener + selected + closer)
            new_first = self.text.index(f"{first}+1c")
            new_last = self.text.index(f"{first}+{len(selected) + 1}c")
            self.text.tag_remove("sel", "1.0", "end")
            self.text.tag_add("sel", new_first, new_last)
            self.text.mark_set("insert", new_last)
            self.text.see("insert")
            return
        next_char = self.text.get("insert", "insert+1c")
        if next_char == closer:
            self.text.insert("insert", opener)
        else:
            self.text.insert("insert", opener + closer)
            self.text.mark_set("insert", "insert-1c")
        self.text.see("insert")

    def _handle_closing_bracket(self, char: str) -> bool:
        """Return True if handled (skip or dedent+skip); False lets Tk insert."""
        line = int(self.text.index("insert").split(".")[0])
        prefix = self.text.get(f"{line}.0", "insert")
        next_char = self.text.get("insert", "insert+1c")
        if next_char == char:
            if char == "}":
                dedented = dedent_only_whitespace_prefix(prefix, self.TAB_SPACES)
                if dedented != prefix:
                    self.text.delete(f"{line}.{len(dedented)}", "insert")
            self.text.mark_set("insert", "insert+1c")
            self.text.see("insert")
            return True
        if char == "}" and prefix.strip(" \t") == "":
            dedented = dedent_only_whitespace_prefix(prefix, self.TAB_SPACES)
            if dedented != prefix:
                self.text.delete(f"{line}.{len(dedented)}", "insert")
        return False

    def _on_backspace(self, event=None):
        if event is not None and getattr(event, "state", 0) & 0x4:
            return None
        if self.text.tag_ranges("sel"):
            return None
        before = self.text.get("insert-1c", "insert")
        after = self.text.get("insert", "insert+1c")
        if before in OPENERS and after == BRACKET_PAIRS[before]:
            self.text.delete("insert-1c", "insert+1c")
            return "break"
        return None

    def _auto_indent_return(self, event=None):
        if event is not None and getattr(event, "state", 0) & 0x4:
            return None
        if self.text.tag_ranges("sel"):
            self.text.delete("sel.first", "sel.last")
        position = self.text.index("insert")
        line = int(position.split(".")[0])
        prefix = self.text.get(f"{line}.0", position)
        suffix = self.text.get(position, f"{line}.end")
        indent = indent_for_enter(prefix, suffix, self.TAB_SPACES)
        self.text.insert(position, "\n" + indent)
        self.text.mark_set("insert", f"{line + 1}.{len(indent)}")
        self.text.see("insert")
        return "break"

    def _selected_line_range(self) -> tuple[int, int]:
        first = self.text.index("sel.first")
        last = self.text.index("sel.last")
        first_line = int(first.split(".")[0])
        last_line_text, last_column_text = last.split(".")
        last_line = int(last_line_text)
        if last_column_text == "0" and last_line > first_line:
            last_line -= 1
        return first_line, last_line

    def _insert_tab(self, _event=None):
        if not self.text.tag_ranges("sel"):
            self.text.insert("insert", " " * self.TAB_SPACES)
            return "break"
        first_line, last_line = self._selected_line_range()
        for line in range(last_line, first_line - 1, -1):
            self.text.insert(f"{line}.0", " " * self.TAB_SPACES)
        return "break"

    def _dedent_tab(self, _event=None):
        if self.text.tag_ranges("sel"):
            first_line, last_line = self._selected_line_range()
        else:
            current_line = int(self.text.index("insert").split(".")[0])
            first_line = last_line = current_line
        for line in range(last_line, first_line - 1, -1):
            text = self.text.get(f"{line}.0", f"{line}.end")
            whitespace = leading_whitespace(text)
            dedented = dedent_whitespace(whitespace, self.TAB_SPACES)
            removed = len(whitespace) - len(dedented)
            if removed:
                self.text.delete(f"{line}.0", f"{line}.{removed}")
        return "break"

    def _on_modified(self, _event=None) -> None:
        if not self.text.edit_modified():
            return
        self.text.edit_modified(False)
        self.clear_search_highlights()
        self._refresh_line_numbers()
        self._update_current_line(notify=False)
        self._notify_cursor()
        if not self._silent and self.on_content_changed is not None:
            self.on_content_changed()

    def _on_cursor_moved(self, _event=None) -> None:
        self._update_current_line(notify=True)

    def _notify_cursor(self) -> None:
        if self.on_cursor_changed is None:
            return
        line_text, column_text = self.text.index("insert").split(".")
        self.on_cursor_changed(int(line_text), int(column_text) + 1)

    # ---------------------------------------------------------- presentation
    def _on_vertical_scroll(self, first: str, last: str) -> None:
        self.vscroll.set(first, last)
        self.gutter.yview_moveto(first)
        self.fold_gutter.yview_moveto(first)

    def _on_horizontal_scroll(self, first: str, last: str) -> None:
        self.hscroll.set(first, last)
        # PyCharm-style overlay scrollbars only appear when the editor really
        # overflows horizontally; a permanently visible bar looks dated.
        should_show = not (float(first) <= 0.0001 and float(last) >= 0.9999)
        if should_show != self._hscroll_shown:
            self._hscroll_shown = should_show
            if should_show:
                self.hscroll.grid()
            else:
                self.hscroll.grid_remove()

    def _refresh_line_numbers(self) -> None:
        total_lines = int(self.text.index("end-1c").split(".")[0])
        numbers = "\n".join(str(number) for number in range(1, total_lines + 1))
        self.gutter.configure(state="normal")
        self.gutter.delete("1.0", "end")
        self.gutter.insert("1.0", numbers)
        self.gutter.configure(state="disabled")
        self.gutter.configure(width=max(3, len(str(total_lines))) + 1)
        self.gutter.tag_remove("fold_hidden", "1.0", "end")
        if self._problem_line is not None:
            problem_line = min(self._problem_line, total_lines)
            self.gutter.tag_add("problem_lineno", f"{problem_line}.0", f"{problem_line}.end + 1c")
        self._render_fold_state()
        first = self.text.yview()[0]
        self.gutter.yview_moveto(first)
        self.fold_gutter.yview_moveto(first)

    def _update_current_line(self, notify: bool = True) -> None:
        line = int(self.text.index("insert").split(".")[0])
        self.text.tag_remove("current_line", "1.0", "end")
        self.text.tag_add("current_line", f"{line}.0", f"{line}.end + 1c")
        self.gutter.tag_remove("current_lineno", "1.0", "end")
        self.gutter.tag_add("current_lineno", f"{line}.0", f"{line}.end + 1c")
        self._update_bracket_match()
        if notify:
            self._notify_cursor()

    def _update_bracket_match(self) -> None:
        self.text.tag_remove("bracket_match", "1.0", "end")
        counted = self.text.count("1.0", "insert", "chars")
        offset = counted[0] if counted else 0
        match = find_bracket_match(self.get_content(), offset)
        if match is None:
            return
        for position in match:
            index = self.text.index(f"1.0 + {position} chars")
            self.text.tag_add("bracket_match", index, f"{index}+1c")
