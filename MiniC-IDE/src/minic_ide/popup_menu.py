"""Dark, anchored drop-down menus for the top menu bar.

Tk's native menus ignore the dark palette on Windows and look out of place in
this workbench, so the IDE draws its own rounded popup with regular Tk widgets.
"""

from __future__ import annotations

import ctypes
import sys
import tkinter as tk
from dataclasses import dataclass
from typing import Callable, Sequence

from .theme import COLORS, ui_font, ui_px


@dataclass
class MenuItem:
    """One actionable row in a :class:`PopupMenu`."""

    label: str
    command: Callable[[], object] | None = None
    shortcut: str = ""
    checked: Callable[[], bool] | None = None
    enabled: Callable[[], bool] | None = None

    def is_checked(self) -> bool:
        return bool(self.checked()) if self.checked is not None else False

    def is_enabled(self) -> bool:
        return bool(self.enabled()) if self.enabled is not None else True


class PopupMenu:
    """A dark, rounded popup menu under an anchor widget.

    ``None`` entries in ``items`` render as separators.  The popup is modal
    while open: clicks outside close it, Escape closes it, and choosing an
    enabled item closes it before invoking the command.
    """

    def __init__(
        self,
        master: tk.Misc,
        anchor: tk.Misc,
        items: Sequence[MenuItem | None],
        *,
        min_width: int = 260,
        on_close: Callable[[], None] | None = None,
    ) -> None:
        self.master = master
        self.anchor = anchor
        self.items = list(items)
        self.min_width = min_width
        self.on_close = on_close
        self._closed = False
        self._grabbed = False
        try:
            self._previous_focus = master.focus_get()
        except (tk.TclError, KeyError):
            self._previous_focus = None

        window = tk.Toplevel(master)
        self.window = window
        window.withdraw()
        window.overrideredirect(True)
        window.configure(bg=COLORS["border"])
        try:
            window.attributes("-topmost", True)
        except tk.TclError:
            pass

        # A 1px border frame around the actual menu surface.
        self.surface = tk.Frame(window, bg=COLORS["panel"])
        self.surface.pack(fill="both", expand=True, padx=1, pady=1)
        self._row_widgets: list[list[tk.Widget]] = []
        self._build_rows()

        window.update_idletasks()
        width = max(window.winfo_reqwidth(), ui_px(min_width))
        height = window.winfo_reqheight()
        try:
            anchor_x = anchor.winfo_rootx()
            anchor_y = anchor.winfo_rooty() + anchor.winfo_height() + ui_px(3)
        except tk.TclError:
            anchor_x, anchor_y = 100, 50
        # At high DPI winfo_screenwidth() is reported in physical pixels after
        # DPI awareness; keep the menu fully on screen either way.
        screen_w = master.winfo_screenwidth()
        screen_h = master.winfo_screenheight()
        x = min(max(0, anchor_x), max(0, screen_w - width - 8))
        y = min(max(0, anchor_y), max(0, screen_h - height - 8))
        window.geometry(f"{width}x{height}+{x}+{y}")
        window.deiconify()
        window.update_idletasks()
        self._round_corners()

        window.bind("<ButtonPress-1>", self._on_window_press)
        window.bind("<Escape>", self._on_escape)
        window.bind("<FocusOut>", self._on_focus_out)
        try:
            window.grab_set()
            self._grabbed = True
        except tk.TclError:
            pass
        try:
            window.focus_force()
        except tk.TclError:
            pass

    # ----------------------------------------------------------------- layout
    def _build_rows(self) -> None:
        for item in self.items:
            if item is None:
                separator = tk.Frame(self.surface, bg=COLORS["border"], height=1)
                separator.pack(fill="x", padx=ui_px(12), pady=ui_px(4))
                continue
            self._add_row(item)

    def _add_row(self, item: MenuItem) -> None:
        enabled = item.is_enabled()
        checked = item.is_checked()
        base_bg = COLORS["panel"]
        label_fg = COLORS["text"] if enabled else COLORS["disabled"]
        marker_fg = COLORS["accent_text"] if checked else base_bg

        row = tk.Frame(self.surface, bg=base_bg)
        row.pack(fill="x", padx=ui_px(4), pady=ui_px(1))
        marker = tk.Label(
            row,
            text="✓" if checked else "",
            bg=base_bg,
            fg=marker_fg,
            font=ui_font(9, "bold"),
            width=2,
            anchor="center",
        )
        marker.pack(side="left", padx=(ui_px(6), 0), pady=ui_px(7))
        label = tk.Label(
            row,
            text=item.label,
            bg=base_bg,
            fg=label_fg,
            font=ui_font(10),
            anchor="w",
        )
        label.pack(side="left", padx=(ui_px(2), ui_px(14)), pady=ui_px(7))
        shortcut = None
        if item.shortcut:
            shortcut = tk.Label(
                row,
                text=item.shortcut,
                bg=base_bg,
                fg=COLORS["disabled"] if not enabled else COLORS["faint"],
                font=ui_font(9),
                anchor="e",
            )
            shortcut.pack(side="right", padx=(ui_px(16), ui_px(12)), pady=ui_px(7))
        widgets: list[tk.Widget] = [row, marker, label]
        if shortcut is not None:
            widgets.append(shortcut)
        self._row_widgets.append(widgets)

        def restore() -> None:
            for widget in widgets:
                widget.configure(bg=base_bg)
            label.configure(fg=label_fg)
            marker.configure(fg=marker_fg)
            if shortcut is not None:
                shortcut.configure(fg=COLORS["faint"] if enabled else COLORS["disabled"])

        def enter(_event=None) -> None:
            if not enabled:
                return
            hover_bg = COLORS["hover_strong"]
            for widget in widgets:
                widget.configure(bg=hover_bg)
            label.configure(fg=COLORS["text_strong"])
            if checked:
                marker.configure(fg=COLORS["accent_text"])
            if shortcut is not None:
                shortcut.configure(fg=COLORS["text"])

        def leave(_event=None) -> None:
            # The last Leave/Enter pair determines the final hover state; if
            # the pointer is still inside the row, another Enter follows.
            restore()

        for widget in widgets:
            widget.configure(cursor="hand2" if enabled else "arrow")
            widget.bind("<Enter>", enter, add="+")
            widget.bind("<Leave>", leave, add="+")
            widget.bind("<ButtonPress-1>", lambda _e, it=item: self._activate(it), add="+")

    # --------------------------------------------------------------- placement
    def _round_corners(self) -> None:
        """Best-effort Win32 rounded window region matching the dark chrome."""
        if sys.platform != "win32":
            return
        try:
            user32 = ctypes.windll.user32
            gdi32 = ctypes.windll.gdi32
            user32.GetParent.argtypes = [ctypes.c_void_p]
            user32.GetParent.restype = ctypes.c_void_p
            widget_id = self.window.winfo_id()
            hwnd = user32.GetParent(widget_id) or widget_id
            width = max(1, self.window.winfo_width())
            height = max(1, self.window.winfo_height())
            radius = max(5, ui_px(8))
            gdi32.CreateRoundRectRgn.argtypes = [ctypes.c_int] * 6
            gdi32.CreateRoundRectRgn.restype = ctypes.c_void_p
            user32.SetWindowRgn.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int]
            user32.SetWindowRgn.restype = ctypes.c_int
            gdi32.DeleteObject.argtypes = [ctypes.c_void_p]
            region = gdi32.CreateRoundRectRgn(0, 0, width + 1, height + 1, radius, radius)
            if region and not user32.SetWindowRgn(hwnd, region, True):
                gdi32.DeleteObject(region)
        except Exception:
            pass

    # ---------------------------------------------------------------- actions
    def _activate(self, item: MenuItem):
        if not item.is_enabled():
            return "break"
        self.close(restore_focus=True)
        if item.command is not None:
            item.command()
        return "break"

    def _on_window_press(self, event):
        try:
            left = self.window.winfo_rootx()
            top = self.window.winfo_rooty()
            right = left + self.window.winfo_width()
            bottom = top + self.window.winfo_height()
        except tk.TclError:
            self.close(restore_focus=False)
            return "break"
        if not (left <= event.x_root < right and top <= event.y_root < bottom):
            self.close(restore_focus=False)
        return "break"

    def _on_escape(self, _event=None):
        self.close(restore_focus=True)
        return "break"

    def _on_focus_out(self, event) -> None:
        # Only react when the whole popup loses focus, not an internal widget.
        if event.widget is self.window and not self._closed:
            self.window.after(20, self._close_if_unfocused)

    def _close_if_unfocused(self) -> None:
        if self._closed:
            return
        try:
            if self.window.focus_get() is None:
                self.close(restore_focus=False)
        except (tk.TclError, KeyError):
            pass

    def close(self, *, restore_focus: bool = True) -> None:
        if self._closed:
            return
        self._closed = True
        if self._grabbed:
            try:
                self.window.grab_release()
            except tk.TclError:
                pass
            self._grabbed = False
        try:
            self.window.destroy()
        except tk.TclError:
            pass
        if self.on_close is not None:
            self.on_close()
        if restore_focus and self._previous_focus is not None:
            try:
                if self._previous_focus.winfo_exists():
                    self._previous_focus.focus_set()
            except tk.TclError:
                pass
