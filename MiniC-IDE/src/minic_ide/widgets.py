"""Small hand-built Tk controls that give the IDE a consistent modern chrome."""

from __future__ import annotations

import tkinter as tk
from typing import Callable

from .icons import draw_icon
from .theme import COLORS, ui_font, ui_px


class FlatButton(tk.Button):
    """A borderless, hover-aware button with normal / accent / toggle looks."""

    _PALETTES = {
        "normal": {
            "bg": COLORS["chrome"],
            "hover": COLORS["hover"],
            "fg": COLORS["text"],
            "selected_bg": COLORS["accent_soft"],
            "selected_hover": COLORS["accent_soft_hover"],
            "selected_fg": COLORS["accent_text"],
        },
        "accent": {
            "bg": COLORS["accent"],
            "hover": COLORS["accent_hover"],
            "fg": COLORS["text_strong"],
            "selected_bg": COLORS["accent_hover"],
            "selected_hover": COLORS["accent_hover"],
            "selected_fg": COLORS["text_strong"],
        },
        "toggle": {
            "bg": COLORS["chrome"],
            "hover": COLORS["hover"],
            "fg": COLORS["muted"],
            "selected_bg": COLORS["accent_soft"],
            "selected_hover": COLORS["accent_soft_hover"],
            "selected_fg": COLORS["accent_text"],
        },
        "danger": {
            "bg": COLORS["chrome"],
            "hover": COLORS["error_soft"],
            "fg": COLORS["danger"],
            "selected_bg": COLORS["error_soft"],
            "selected_hover": COLORS["error_soft"],
            "selected_fg": COLORS["danger"],
        },
        "ghost": {
            "bg": COLORS["chrome"],
            "hover": COLORS["hover"],
            "fg": COLORS["muted"],
            "selected_bg": COLORS["hover"],
            "selected_hover": COLORS["hover"],
            "selected_fg": COLORS["text"],
        },
        "raised": {
            "bg": COLORS["hover"],
            "hover": COLORS["hover_strong"],
            "fg": COLORS["text"],
            "selected_bg": COLORS["accent_soft"],
            "selected_hover": COLORS["accent_soft_hover"],
            "selected_fg": COLORS["accent_text"],
        },
        "link": {
            "bg": COLORS["panel"],
            "hover": COLORS["accent_soft"],
            "fg": COLORS["accent_text"],
            "selected_bg": COLORS["accent_soft"],
            "selected_hover": COLORS["accent_soft_hover"],
            "selected_fg": COLORS["accent_text"],
        },
        "editor_ghost": {
            "bg": COLORS["bg"],
            "hover": COLORS["hover"],
            "fg": COLORS["muted"],
            "selected_bg": COLORS["accent_soft"],
            "selected_hover": COLORS["accent_soft_hover"],
            "selected_fg": COLORS["accent_text"],
        },
    }

    def __init__(
        self,
        master: tk.Misc,
        text: str,
        command: Callable[[], object] | None = None,
        *,
        kind: str = "normal",
        selected: bool = False,
        bold: bool = False,
        font_size: int = 9,
        padx: int = 10,
        pady: int = 5,
        width: int | None = None,
    ) -> None:
        self._kind = kind if kind in self._PALETTES else "normal"
        self._selected = bool(selected)
        self._font_size = font_size
        self._bold = bold
        super().__init__(
            master,
            text=text,
            command=command,
            relief="flat",
            borderwidth=0,
            highlightthickness=0,
            bd=0,
            padx=ui_px(padx),
            pady=ui_px(pady),
            font=ui_font(font_size, "bold" if bold else "normal"),
            cursor="hand2",
            takefocus=True,
            disabledforeground=COLORS["disabled"],
            anchor="center",
            **({"width": width} if width is not None else {}),
        )
        self._apply_palette()
        self.bind("<Enter>", self._on_enter, add="+")
        self.bind("<Leave>", self._on_leave, add="+")

    # --------------------------------------------------------------- state
    def set_selected(self, selected: bool) -> None:
        self._selected = bool(selected)
        self._apply_palette()

    @property
    def selected(self) -> bool:
        return self._selected

    def set_enabled(self, enabled: bool) -> None:
        if enabled:
            self.configure(state="normal", cursor="hand2")
        else:
            self.configure(state="disabled", cursor="arrow")
        self._apply_palette()

    def set_text(self, text: str) -> None:
        self.configure(text=text)

    # ------------------------------------------------------------- painting
    def _palette(self) -> dict[str, str]:
        palette = self._PALETTES[self._kind]
        if self._selected:
            return {
                "bg": palette["selected_bg"],
                "hover": palette["selected_hover"],
                "fg": palette["selected_fg"],
            }
        return {"bg": palette["bg"], "hover": palette["hover"], "fg": palette["fg"]}

    def _apply_palette(self) -> None:
        palette = self._palette()
        disabled = str(self.cget("state")) == "disabled"
        bg = palette["bg"]
        fg = COLORS["disabled"] if disabled else palette["fg"]
        self.configure(
            bg=bg,
            fg=fg,
            activebackground=palette["hover"] if not disabled else bg,
            activeforeground=fg,
            disabledforeground=COLORS["disabled"],
        )

    def _on_enter(self, _event=None) -> None:
        if str(self.cget("state")) == "disabled":
            return
        self.configure(bg=self._palette()["hover"])

    def _on_leave(self, _event=None) -> None:
        self.configure(bg=self._palette()["bg"])


class IconButton(tk.Frame):
    """Compact icon+label button that mirrors the FlatButton state API.

    Existing tests and window code use ``set_enabled``, ``set_selected``,
    ``set_text`` and ``cget('state')``; those small compatibility helpers keep
    toolbar buttons interchangeable while allowing crisp drawn icons.
    """

    def __init__(
        self,
        master: tk.Misc,
        text: str = "",
        command: Callable[[], object] | None = None,
        *,
        icon: str | None = None,
        icon_size: int = 16,
        kind: str = "normal",
        selected: bool = False,
        bold: bool = False,
        font_size: int = 9,
        padx: int = 9,
        pady: int = 5,
        icon_only: bool = False,
        tooltip: str | None = None,
    ) -> None:
        self._kind = kind if kind in FlatButton._PALETTES else "normal"
        self._selected = bool(selected)
        self._state = "normal"
        self._command = command
        self._icon_name = icon
        self._icon_size = icon_size
        self._text_value = text
        self._icon_only = bool(icon_only or not text)
        self._padx = padx
        self._pady = pady
        palette = self._palette()
        super().__init__(
            master,
            bg=palette["bg"],
            cursor="hand2",
            takefocus=1,
            highlightthickness=1,
            highlightbackground=palette["bg"],
            highlightcolor=COLORS["accent"],
            bd=0,
        )
        self._icon_canvas: tk.Canvas | None = None
        self._label: tk.Label | None = None
        if icon is not None:
            self._icon_canvas = tk.Canvas(
                self,
                width=ui_px(icon_size),
                height=ui_px(icon_size),
                bg=palette["bg"],
                highlightthickness=0,
                bd=0,
            )
            if self._icon_only:
                self._icon_canvas.pack(side="left", padx=ui_px(padx), pady=ui_px(pady))
            else:
                self._icon_canvas.pack(
                    side="left",
                    padx=(ui_px(padx), ui_px(5)),
                    pady=ui_px(pady),
                )
        if not self._icon_only:
            self._label = tk.Label(
                self,
                text=text,
                bg=palette["bg"],
                fg=palette["fg"],
                font=ui_font(font_size, "bold" if bold else "normal"),
            )
            self._label.pack(
                side="left",
                padx=ui_px(padx) if icon is None else (0, ui_px(padx)),
                pady=ui_px(pady),
            )
        for part in self._parts():
            part.bind("<Button-1>", self._on_click, add="+")
            part.bind("<Enter>", self._on_enter, add="+")
            part.bind("<Leave>", self._on_leave, add="+")
        self.bind("<Return>", self._on_key, add="+")
        self.bind("<space>", self._on_key, add="+")
        self._apply_palette(redraw=True)
        if tooltip:
            Tooltip(self, tooltip)

    # ------------------------------------------------------------- helpers
    def _parts(self) -> tuple[tk.Misc, ...]:
        parts: list[tk.Misc] = [self]
        if self._icon_canvas is not None:
            parts.append(self._icon_canvas)
        if self._label is not None:
            parts.append(self._label)
        return tuple(parts)

    def _palette(self) -> dict[str, str]:
        palette = FlatButton._PALETTES[self._kind]
        if self._selected:
            return {
                "bg": palette["selected_bg"],
                "hover": palette["selected_hover"],
                "fg": palette["selected_fg"],
            }
        return {"bg": palette["bg"], "hover": palette["hover"], "fg": palette["fg"]}

    def _apply_palette(self, *, redraw: bool = False) -> None:
        palette = self._palette()
        disabled = self._state == "disabled"
        bg = palette["bg"]
        fg = COLORS["disabled"] if disabled else palette["fg"]
        self.configure(bg=bg, cursor="arrow" if disabled else "hand2", highlightbackground=bg)
        if self._label is not None:
            self._label.configure(bg=bg, fg=fg)
        if self._icon_canvas is not None:
            self._icon_canvas.configure(bg=bg)
            self._icon_canvas.delete("all")
            size = ui_px(self._icon_size)
            if self._icon_name is not None:
                draw_icon(self._icon_canvas, self._icon_name, 0, 0, size, fg, max(1.25, ui_px(1.8)))

    # -------------------------------------------------------------- API
    @property
    def selected(self) -> bool:
        return self._selected

    def cget(self, key: str):
        if key == "state":
            return self._state
        if key == "text":
            return self._text_value
        if key == "fg":
            return self._palette()["fg"]
        if key == "bg":
            return self._palette()["bg"]
        return super().cget(key)

    def set_selected(self, selected: bool) -> None:
        self._selected = bool(selected)
        self._apply_palette()

    def set_enabled(self, enabled: bool) -> None:
        self._state = "normal" if enabled else "disabled"
        self._apply_palette()

    def set_text(self, text: str) -> None:
        self._text_value = text
        if self._label is not None:
            self._label.configure(text=text)

    def invoke(self):
        if self._state == "disabled" or self._command is None:
            return None
        return self._command()

    # ---------------------------------------------------------- interactions
    def _on_click(self, _event=None):
        if self._state == "disabled":
            return "break"
        self.focus_set()
        if self._command is not None:
            self._command()
        return "break"

    def _on_key(self, _event=None):
        self.invoke()
        return "break"

    def _on_enter(self, _event=None) -> None:
        if self._state == "disabled":
            return
        palette = self._palette()
        self.configure(bg=palette["hover"], highlightbackground=palette["hover"])
        if self._label is not None:
            self._label.configure(bg=palette["hover"])
        if self._icon_canvas is not None:
            self._icon_canvas.configure(bg=palette["hover"])

    def _on_leave(self, _event=None) -> None:
        palette = self._palette()
        bg = palette["bg"]
        self.configure(bg=bg, highlightbackground=bg)
        if self._label is not None:
            self._label.configure(bg=bg)
        if self._icon_canvas is not None:
            self._icon_canvas.configure(bg=bg)


class Tooltip:
    """A small delayed tooltip used for toolbar commands."""

    def __init__(self, widget: tk.Widget, text: str, delay_ms: int = 550) -> None:
        self.widget = widget
        self.text = text
        self.delay_ms = delay_ms
        self._job: str | None = None
        self._tip: tk.Toplevel | None = None
        widget.bind("<Enter>", self._schedule, add="+")
        widget.bind("<Leave>", self._hide, add="+")
        widget.bind("<ButtonPress>", self._hide, add="+")

    def _schedule(self, _event=None) -> None:
        self._cancel()
        self._job = self.widget.after(self.delay_ms, self._show)

    def _cancel(self) -> None:
        if self._job is not None:
            try:
                self.widget.after_cancel(self._job)
            except Exception:
                pass
            self._job = None

    def _show(self) -> None:
        self._job = None
        if self._tip is not None or not self.widget.winfo_exists():
            return
        try:
            if not self.widget.winfo_viewable():
                return
            x = self.widget.winfo_rootx() + ui_px(4)
            y = self.widget.winfo_rooty() + self.widget.winfo_height() + ui_px(6)
        except tk.TclError:
            return
        tip = tk.Toplevel(self.widget)
        tip.wm_overrideredirect(True)
        tip.configure(bg=COLORS["border"])
        try:
            tip.attributes("-topmost", True)
        except tk.TclError:
            pass
        label = tk.Label(
            tip,
            text=self.text,
            bg=COLORS["panel_alt"],
            fg=COLORS["text"],
            font=ui_font(9),
            padx=ui_px(9),
            pady=ui_px(5),
            justify="left",
        )
        label.pack(padx=1, pady=1)
        tip.update_idletasks()
        tip.geometry(f"+{x}+{y}")
        self._tip = tip

    def _hide(self, _event=None) -> None:
        self._cancel()
        if self._tip is not None:
            try:
                self._tip.destroy()
            except tk.TclError:
                pass
            self._tip = None
