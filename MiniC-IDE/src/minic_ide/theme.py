"""Visual system for the MiniC IDE.

The layout takes cues from JetBrains' "New UI" as documented for PyCharm:
quiet layers of charcoal, a single blue accent, compact top toolbar, lighter
tool windows around a darker editor, and a thin status bar.  This module owns
only colours, fonts, DPI handling and ttk styles -- never build behaviour.
"""

from __future__ import annotations

import ctypes
import sys
import tkinter as tk
from ctypes import wintypes
from tkinter import ttk


COLORS = {
    # Main surfaces: tool windows are one step lighter than the editor.
    "bg": "#1E1F22",
    "panel": "#2B2D30",
    "panel_alt": "#25272A",
    "chrome": "#2B2D30",
    "gutter": "#1E1F22",
    "gutter_fg": "#7E8490",
    "gutter_active": "#D7D9DD",
    "border": "#3C3F45",
    "border_soft": "#32343A",
    "text": "#DADDE2",
    "text_strong": "#FFFFFF",
    "muted": "#A5ABB5",
    "faint": "#858B96",
    "disabled": "#656B75",
    "separator": "#4B5059",
    "hover": "#35373C",
    "hover_strong": "#3D4047",
    "accent": "#3574F0",
    "accent_hover": "#4A80F5",
    "accent_pressed": "#2F65D0",
    "accent_soft": "#253A5E",
    "accent_soft_hover": "#2E4771",
    "accent_text": "#A8C7FF",
    "selection": "#214283",
    "current_line": "#26282E",
    "keyword": "#CF8E6D",
    "comment": "#8A9099",
    "number": "#2AACB8",
    "operator": "#C3C8D1",
    "port": "#C77DBB",
    "function": "#66B5FF",
    "global_var": "#BA9DFF",
    "bracket_match": "#334D73",
    "search_match": "#3B3522",
    "search_current": "#6B5420",
    "fold_gutter": "#6F737A",
    "fold_gutter_active": "#A8C7FF",
    "success": "#6AAB73",
    "success_soft": "#253729",
    "error": "#F26D74",
    "error_soft": "#3B2B2F",
    "warning": "#E5C07B",
    "warning_soft": "#3A3325",
    "danger": "#F28B82",
    "input_bg": "#1E1F22",
}

EDITOR_FONT_FAMILY = "Cascadia Code"
UI_FONT_FAMILY = "Microsoft YaHei UI"

# Updated by configure_theme() once a Tk root exists.  At 96 DPI it is 1.0;
# on 125%/150% Windows displays pixel metrics are scaled while point-sized
# fonts continue to be handled by Tk itself.
UI_SCALE = 1.0


def ui_px(value: int | float) -> int:
    """Scale a design pixel measurement for the current display."""
    return max(1, int(round(value * UI_SCALE)))


def editor_font(size: int = 12, weight: str = "normal"):
    """Return the editor font tuple (Tk falls back if it is not installed)."""
    return (EDITOR_FONT_FAMILY, size, weight)


def ui_font(size: int = 10, weight: str = "normal"):
    """Return the interface font tuple."""
    return (UI_FONT_FAMILY, size, weight)


def enable_high_dpi() -> None:
    """Make Tk render natively on scaled Windows displays.

    Tk is not per-monitor DPI aware by default on Windows.  Without this call
    Windows bitmap-stretches the whole window at 125%/150%, which is the usual
    cause of blurry text.  Must run before ``tk.Tk()`` is created and is
    deliberately best-effort on non-Windows systems.
    """
    if sys.platform != "win32":
        return
    try:
        # PROCESS_PER_MONITOR_DPI_AWARE = 2.  Already-set awareness raises
        # E_ACCESSDENIED, which is harmless and handled by the fallback.
        ctypes.windll.shcore.SetProcessDpiAwareness(2)
        return
    except Exception:
        pass
    try:
        ctypes.windll.user32.SetProcessDPIAware()
    except Exception:
        pass


def configure_theme(root: tk.Tk) -> None:
    """Configure shared Tk/ttk styling for the dark IDE."""
    global UI_SCALE

    root.configure(bg=COLORS["bg"])
    try:
        UI_SCALE = max(1.0, float(root.winfo_fpixels("1i")) / 96.0)
    except (tk.TclError, ValueError):
        UI_SCALE = 1.0
    root.option_add("*Font", ui_font(10))

    style = ttk.Style(root)
    try:
        style.theme_use("clam")
    except tk.TclError:
        pass

    for orientation in ("Vertical", "Horizontal"):
        style.configure(
            f"{orientation}.TScrollbar",
            background=COLORS["separator"],
            troughcolor=COLORS["bg"],
            bordercolor=COLORS["bg"],
            darkcolor=COLORS["separator"],
            lightcolor=COLORS["separator"],
            arrowcolor=COLORS["muted"],
            relief="flat",
            borderwidth=0,
            arrowsize=ui_px(10),
            width=ui_px(11),
        )
        style.map(
            f"{orientation}.TScrollbar",
            background=[("active", COLORS["muted"]), ("pressed", COLORS["accent"])],
        )

    tree_options = dict(
        background=COLORS["panel"],
        fieldbackground=COLORS["panel"],
        foreground=COLORS["text"],
        bordercolor=COLORS["panel"],
        lightcolor=COLORS["panel"],
        darkcolor=COLORS["panel"],
        borderwidth=0,
        relief="flat",
        rowheight=ui_px(27),
        font=ui_font(9),
    )
    style.configure("Project.Treeview", **tree_options)
    style.map(
        "Project.Treeview",
        background=[("selected", COLORS["accent_soft"])],
        foreground=[("selected", COLORS["text_strong"])],
    )
    # Remove clam's pale focus field border; the tool window already provides
    # its own quiet divider and the outline looks out of place in dark chrome.
    style.layout("Project.Treeview", [("Treeview.treearea", {"sticky": "nswe"})])
    style.configure(
        "Problems.Treeview",
        **{
            **tree_options,
            "background": COLORS["panel_alt"],
            "fieldbackground": COLORS["panel_alt"],
            "bordercolor": COLORS["panel_alt"],
            "lightcolor": COLORS["panel_alt"],
            "darkcolor": COLORS["panel_alt"],
        },
    )
    style.map(
        "Problems.Treeview",
        background=[("selected", COLORS["selection"])],
        foreground=[("selected", COLORS["text_strong"])],
    )
    style.configure(
        "Problems.Treeview.Heading",
        background=COLORS["panel_alt"],
        foreground=COLORS["muted"],
        font=ui_font(8),
        relief="flat",
        borderwidth=0,
        padding=(ui_px(8), ui_px(6)),
    )
    style.map(
        "Problems.Treeview.Heading",
        background=[("active", COLORS["hover"])],
        foreground=[("active", COLORS["text"])],
    )
    style.configure("Outline.Treeview", **tree_options)
    style.map(
        "Outline.Treeview",
        background=[("selected", COLORS["accent_soft"])],
        foreground=[("selected", COLORS["text_strong"])],
    )
    style.configure(
        "Outline.Treeview.Heading",
        background=COLORS["panel"],
        foreground=COLORS["faint"],
        font=ui_font(8),
        relief="flat",
        borderwidth=0,
        padding=(ui_px(6), ui_px(4)),
    )
    style.map(
        "Outline.Treeview.Heading",
        background=[("active", COLORS["hover"])],
        foreground=[("active", COLORS["text"])],
    )

    style.configure(
        "Dark.TEntry",
        fieldbackground=COLORS["input_bg"],
        foreground=COLORS["text_strong"],
        insertcolor=COLORS["text_strong"],
        bordercolor=COLORS["border"],
        lightcolor=COLORS["border"],
        darkcolor=COLORS["border"],
        padding=(ui_px(10), ui_px(7)),
    )
    style.map(
        "Dark.TEntry",
        bordercolor=[("focus", COLORS["accent"])],
        lightcolor=[("focus", COLORS["accent"])],
        darkcolor=[("focus", COLORS["accent"])],
    )


def enable_dark_title_bar(root: tk.Misc) -> None:
    """Ask Windows 10/11 to draw native title bars in dark mode.

    Cosmetic and strictly best-effort: a non-Windows platform, older DWM, or
    an unsupported build simply keeps the normal title bar.
    """
    if sys.platform != "win32":
        return
    try:
        root.update_idletasks()
        user32 = ctypes.windll.user32
        dwmapi = ctypes.windll.dwmapi
        user32.GetParent.argtypes = [wintypes.HWND]
        user32.GetParent.restype = wintypes.HWND
        dwmapi.DwmSetWindowAttribute.argtypes = [
            wintypes.HWND,
            wintypes.DWORD,
            ctypes.c_void_p,
            wintypes.DWORD,
        ]
        dwmapi.DwmSetWindowAttribute.restype = ctypes.c_long
        widget_id = root.winfo_id()
        hwnd = user32.GetParent(widget_id) or widget_id
        if not hwnd:
            return
        enabled = ctypes.c_int(1)
        # DWMWA_USE_IMMERSIVE_DARK_MODE: 20 on current Windows 10/11 builds.
        dwmapi.DwmSetWindowAttribute(
            hwnd, 20, ctypes.cast(ctypes.byref(enabled), ctypes.c_void_p), ctypes.sizeof(enabled)
        )
        # Windows 11 rounded corners; ignored on Windows 10.
        round_pref = ctypes.c_int(2)
        dwmapi.DwmSetWindowAttribute(
            hwnd, 33, ctypes.cast(ctypes.byref(round_pref), ctypes.c_void_p), ctypes.sizeof(round_pref)
        )
    except Exception:
        pass


def style_text_widget(widget: tk.Text) -> None:
    """Apply the shared dark editor surface to a Text widget."""
    widget.configure(
        bg=COLORS["bg"],
        fg=COLORS["text"],
        insertbackground=COLORS["text_strong"],
        insertwidth=2,
        selectbackground=COLORS["selection"],
        selectforeground=COLORS["text_strong"],
        relief="flat",
        borderwidth=0,
        highlightthickness=0,
        padx=ui_px(12),
        pady=ui_px(10),
        wrap="none",
    )
