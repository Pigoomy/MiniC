"""Main window for MiniC IDE: a focused, PyCharm-inspired desktop workbench."""

from __future__ import annotations

import os
import subprocess
import sys
import tkinter as tk
from dataclasses import replace
from pathlib import Path
from tkinter import filedialog, messagebox, ttk

from . import __version__
from .analysis import AnalysisResult
from .build_job import BuildJob
from .diagnostics import Problem, parse_problems
from .editor import CodeEditor
from .find_bar import FindReplaceBar
from .highlighter import MiniCHighlighter, PortInfo, load_port_catalog
from .icons import draw_icon
from .new_item_dialog import NewItemDialog
from .outline_panel import OutlinePanel
from .popup_menu import MenuItem, PopupMenu
from .project_panel import ProjectPanel
from .settings import AppSettings, SettingsError, SettingsStore
from .settings_dialog import ToolchainSettingsDialog
from .theme import (
    COLORS,
    configure_theme,
    editor_font,
    enable_dark_title_bar,
    enable_high_dpi,
    style_text_widget,
    ui_font,
    ui_px,
)
from .toolchain import (
    WORKSPACE_ROOT,
    BuildResult,
    Toolchain,
    ToolchainError,
    absolute_path,
    format_command,
)
from .widgets import FlatButton, IconButton, Tooltip


def _error_detail(error: BaseException) -> str:
    """Plain error text without bracketed OS error codes in user prompts."""
    return getattr(error, "strerror", None) or str(error)


def open_in_file_manager(path: Path) -> None:
    """Open a folder in the platform file manager (patchable in tests)."""
    if sys.platform == "win32":
        os.startfile(str(path))  # type: ignore[attr-defined]
    elif sys.platform == "darwin":
        subprocess.Popen(["open", str(path)])
    else:
        subprocess.Popen(["xdg-open", str(path)])


def _same_path(left: Path | None, right: Path | None) -> bool:
    if left is None or right is None:
        return False
    return os.path.normcase(os.path.abspath(str(left))) == os.path.normcase(
        os.path.abspath(str(right))
    )


def _rounded_rect(canvas: tk.Canvas, x1: int, y1: int, x2: int, y2: int, radius: int, **kwargs) -> int:
    points = [
        x1 + radius, y1, x2 - radius, y1, x2, y1, x2, y1 + radius,
        x2, y2 - radius, x2, y2, x2 - radius, y2, x1 + radius, y2,
        x1, y2, x1, y2 - radius, x1, y1 + radius, x1, y1,
    ]
    return canvas.create_polygon(points, smooth=True, splinesteps=24, **kwargs)


class MainWindow:
    """A focused desktop front end around the existing MiniC toolchain."""

    def __init__(
        self,
        root: tk.Tk,
        initial_path: Path | None = None,
        start_maximized: bool = True,
        settings_store: SettingsStore | None = None,
    ) -> None:
        self.root = root
        self.settings_store = settings_store or SettingsStore()
        self.settings: AppSettings = self.settings_store.load()
        self.toolchain = Toolchain(self.settings.minic_exe, self.settings.ports_file)
        self.current_path: Path | None = None
        self.saved_text = ""
        self.fullscreen = False

        self.building = False
        self._build_job: BuildJob | None = None
        self._build_after_id: str | None = None
        self._build_token = 0
        self._cancel_requested = False
        self._closing = False
        self._last_result: BuildResult | None = None
        self.problems: list[Problem] = []
        self.port_catalog: tuple[PortInfo, ...] = ()
        self._port_by_name: dict[str, PortInfo] = {}
        self._port_by_address: dict[int, PortInfo] = {}
        self._hover_job: str | None = None
        self._hover_tip: tk.Toplevel | None = None
        self._pending_hover: tuple[int, int] | None = None
        self._popup_menu: PopupMenu | None = None
        self._menu_buttons: dict[str, IconButton] = {}

        self.project_visible = bool(self.settings.project_visible)
        self.active_left_panel = (
            self.settings.active_left_panel
            if self.settings.active_left_panel in {"project", "outline"}
            else "project"
        )
        self.line_numbers_visible = bool(self.settings.line_numbers_visible)
        self.bottom_visible = bool(self.settings.bottom_visible)
        self.active_tool_tab = self.settings.tool_tab if self.settings.tool_tab in {"problems", "output"} else "output"

        root.title("MiniC IDE")
        configure_theme(root)
        root.geometry(f"{ui_px(1420)}x{ui_px(900)}")
        root.minsize(ui_px(1180), ui_px(700))
        self._install_window_icon()

        self._build_ui()
        self._bind_shortcuts()
        self.highlighter.on_analysis_updated = self._on_analysis_updated
        self._on_analysis_updated(self.highlighter.analysis)
        self._bind_port_hover()
        self._apply_saved_view_state()
        self._update_title()
        self._update_tab_label()
        self._update_breadcrumb()
        self._refresh_toolchain_indicator()
        self.status_var.set("就绪")
        self.root.protocol("WM_DELETE_WINDOW", self.close)

        if start_maximized:
            try:
                self.root.state("zoomed")
            except tk.TclError:
                pass
        enable_dark_title_bar(self.root)

        if initial_path is not None:
            self.load_file(Path(initial_path))
        if self.settings_store.last_error:
            self.status_var.set("设置文件读取失败，已使用默认值")
        self.editor.text.focus_set()

    def _install_window_icon(self) -> None:
        asset_size = 48 if ui_px(100) > 130 else 32
        icon_path = Path(__file__).resolve().parent / "assets" / f"app_icon_{asset_size}.png"
        try:
            self._app_icon = tk.PhotoImage(master=self.root, file=str(icon_path))
            self.root.iconphoto(True, self._app_icon)
        except tk.TclError:
            self._app_icon = None

    # ================================================================== layout
    def _build_ui(self) -> None:
        self.root.columnconfigure(0, weight=1)
        self.root.rowconfigure(1, weight=1)

        self._build_toolbar()

        workspace = tk.Frame(self.root, bg=COLORS["bg"])
        workspace.grid(row=1, column=0, sticky="nsew")
        workspace.rowconfigure(0, weight=1)
        workspace.columnconfigure(3, weight=1)
        self.workspace = workspace

        # PyCharm "New UI" style vertical tool-window bar.  It stays visible
        # when a pane is hidden so the tool windows can always be called back.
        rail = tk.Frame(workspace, bg=COLORS["panel"], width=ui_px(46), highlightthickness=0)
        rail.grid(row=0, column=0, sticky="ns")
        rail.grid_propagate(False)
        self.tool_rail = rail
        rail_inner = tk.Frame(rail, bg=COLORS["panel"])
        rail_inner.pack(fill="both", expand=True, padx=ui_px(4), pady=ui_px(6))
        self.project_rail_button = IconButton(
            rail_inner,
            "",
            self.toggle_project_panel,
            icon="project",
            icon_size=20,
            kind="toggle",
            selected=True,
            icon_only=True,
            padx=7,
            pady=8,
            tooltip="项目  Alt+1",
        )
        self.project_rail_button.pack(side="top", pady=(0, ui_px(5)))
        self.outline_rail_button = IconButton(
            rail_inner,
            "",
            self.toggle_outline_panel,
            icon="structure",
            icon_size=20,
            kind="toggle",
            icon_only=True,
            padx=7,
            pady=8,
            tooltip="结构 / 大纲  Alt+7",
        )
        self.outline_rail_button.pack(side="top")
        tk.Frame(rail_inner, bg=COLORS["border_soft"], height=1).pack(
            fill="x", pady=(ui_px(10), 0)
        )

        self.project_panel = ProjectPanel(
            workspace,
            WORKSPACE_ROOT,
            on_open_file=self._open_project_file,
            on_hide=lambda: self.set_left_panel(None),
        )
        self.project_panel.configure(width=ui_px(252))
        self.project_panel.grid_propagate(False)
        self.project_panel.grid(row=0, column=1, sticky="ns")

        self.outline_panel = OutlinePanel(
            workspace,
            on_activate=self._on_outline_activate,
            on_hide=lambda: self.set_left_panel(None),
        )
        self.outline_panel.configure(width=ui_px(252))
        self.outline_panel.grid_propagate(False)
        self.outline_panel.grid(row=0, column=1, sticky="ns")
        self.outline_panel.grid_remove()

        self.project_separator = tk.Frame(workspace, bg=COLORS["border"], width=1)
        self.project_separator.grid(row=0, column=2, sticky="ns")

        center = tk.Frame(workspace, bg=COLORS["bg"])
        center.grid(row=0, column=3, sticky="nsew")
        center.columnconfigure(0, weight=1)
        center.rowconfigure(0, weight=1)

        editor_chrome = tk.Frame(center, bg=COLORS["bg"])
        editor_chrome.grid(row=0, column=0, sticky="nsew")
        editor_chrome.columnconfigure(0, weight=1)
        editor_chrome.rowconfigure(3, weight=1)
        self.editor_chrome = editor_chrome

        tabbar = tk.Frame(editor_chrome, bg=COLORS["bg"], height=ui_px(37))
        tabbar.grid(row=0, column=0, sticky="ew")
        tabbar.grid_propagate(False)
        self.tab_title_var = tk.StringVar(value="未命名")
        tab = tk.Frame(tabbar, bg=COLORS["bg"])
        tab.pack(side="left", padx=(ui_px(12), 0), fill="y")
        self._tab_frame = tab
        tab_inner = tk.Frame(tab, bg=COLORS["bg"])
        tab_inner.pack(fill="both", expand=True, padx=ui_px(10), pady=(ui_px(7), 0))
        tab_icon = tk.Canvas(
            tab_inner, width=ui_px(14), height=ui_px(14), bg=COLORS["bg"], highlightthickness=0
        )
        draw_icon(tab_icon, "file", 0, 0, ui_px(14), COLORS["muted"], max(1.0, ui_px(1.2)))
        tab_icon.pack(side="left", padx=(0, ui_px(5)))
        self.tab_dirty_dot = tk.Label(
            tab_inner, text="", bg=COLORS["bg"], fg=COLORS["accent_text"], font=ui_font(8)
        )
        self.tab_dirty_dot.pack(side="left", padx=(0, ui_px(5)))
        tk.Label(
            tab_inner,
            textvariable=self.tab_title_var,
            bg=COLORS["bg"],
            fg=COLORS["text_strong"],
            font=ui_font(9),
        ).pack(side="left")
        tk.Frame(tab, bg=COLORS["accent"], height=ui_px(2)).pack(side="bottom", fill="x")
        tk.Frame(editor_chrome, bg=COLORS["border_soft"], height=1).grid(row=0, column=0, sticky="sew")

        self.find_button = IconButton(
            tabbar,
            "查找",
            self.open_find,
            icon="search",
            icon_size=14,
            kind="editor_ghost",
            font_size=8,
            padx=8,
            pady=4,
            tooltip="在当前文件中查找  Ctrl+F",
        )
        self.find_button.pack(side="right", padx=(0, ui_px(8)), pady=ui_px(4))

        breadcrumb = tk.Frame(editor_chrome, bg=COLORS["bg"], height=ui_px(28))
        breadcrumb.grid(row=1, column=0, sticky="ew")
        breadcrumb.grid_propagate(False)
        self.breadcrumb_var = tk.StringVar(value="未命名")
        tk.Label(
            breadcrumb,
            textvariable=self.breadcrumb_var,
            bg=COLORS["bg"],
            fg=COLORS["faint"],
            font=ui_font(8),
            anchor="w",
        ).pack(side="left", padx=(ui_px(16), ui_px(10)), pady=ui_px(5))
        self._breadcrumb_frame = breadcrumb

        self.editor = CodeEditor(editor_chrome)
        self.editor.grid(row=3, column=0, sticky="nsew")
        self.editor.on_content_changed = self._on_editor_changed
        self.editor.on_cursor_changed = self._on_cursor_changed
        self._refresh_port_catalog_lookup()
        self.highlighter = MiniCHighlighter(self.editor, self._port_by_name.keys())

        self.find_bar = FindReplaceBar(editor_chrome, self.editor)
        self.find_bar.grid(row=2, column=0, sticky="ew")
        self.find_bar.grid_remove()

        self._build_bottom_panel(center)
        self._build_status_bar()
        self._populate_problems([])

    def _build_toolbar(self) -> None:
        toolbar = tk.Frame(self.root, bg=COLORS["chrome"], height=ui_px(48), highlightthickness=0)
        toolbar.grid(row=0, column=0, sticky="ew")
        toolbar.pack_propagate(False)
        self.toolbar = toolbar

        brand_canvas = tk.Canvas(
            toolbar,
            width=ui_px(28),
            height=ui_px(28),
            bg=COLORS["chrome"],
            highlightthickness=0,
        )
        brand_canvas.pack(side="left", padx=(ui_px(14), ui_px(8)), pady=ui_px(10))
        _rounded_rect(
            brand_canvas,
            ui_px(1), ui_px(1), ui_px(27), ui_px(27), ui_px(7),
            fill=COLORS["accent"],
            outline=COLORS["accent"],
        )
        brand_canvas.create_text(
            ui_px(14), ui_px(14), text="M", fill="#FFFFFF", font=ui_font(11, "bold")
        )
        tk.Label(
            toolbar,
            text="MiniC IDE",
            bg=COLORS["chrome"],
            fg=COLORS["text_strong"],
            font=ui_font(10, "bold"),
        ).pack(side="left", pady=ui_px(11))
        tk.Label(
            toolbar,
            text=f"v{__version__}",
            bg=COLORS["chrome"],
            fg=COLORS["faint"],
            font=ui_font(8),
        ).pack(side="left", padx=(ui_px(6), ui_px(10)), pady=ui_px(14), anchor="s")

        self._toolbar_separator(toolbar)

        # Top menu bar: file commands and all view/tool commands live in two
        # anchored drop-down menus, keeping the header minimal like PyCharm.
        self.file_menu_button = IconButton(
            toolbar, "文件", lambda: self._open_popup_menu("file"),
            kind="toggle", font_size=10, padx=13, pady=6,
        )
        self.file_menu_button.pack(side="left", padx=ui_px(3))
        self.tools_menu_button = IconButton(
            toolbar, "工具", lambda: self._open_popup_menu("tools"),
            kind="toggle", font_size=10, padx=13, pady=6,
        )
        self.tools_menu_button.pack(side="left", padx=ui_px(3))
        self._menu_buttons = {
            "file": self.file_menu_button,
            "tools": self.tools_menu_button,
        }
        Tooltip(self.file_menu_button, "文件菜单：新建、打开、保存、另存为")
        Tooltip(self.tools_menu_button, "工具与视图：项目、结构、行号、问题、输出、查找、设置")

        self.build_button = IconButton(
            toolbar, "构建", self.build_current, icon="play", icon_size=15, kind="accent",
            bold=True, font_size=9, padx=12, pady=6,
        )
        self.build_button.pack(side="right", padx=(ui_px(4), ui_px(14)))
        self.cancel_button = IconButton(
            toolbar, "取消", self.cancel_build, icon="stop", icon_size=13, kind="danger",
            font_size=9, padx=9, pady=6,
        )
        self.cancel_button.pack(side="right", padx=ui_px(3))
        self.cancel_button.set_enabled(False)
        Tooltip(self.build_button, "保存并构建当前源文件  F5")
        Tooltip(self.cancel_button, "终止正在运行的构建  Ctrl+F2")

    @staticmethod
    def _toolbar_separator(parent: tk.Misc) -> None:
        tk.Frame(parent, bg=COLORS["border"], width=1, height=ui_px(22)).pack(
            side="left", padx=ui_px(7), pady=ui_px(13)
        )

    # --------------------------------------------------------------- top menus
    def _file_menu_items(self) -> list[MenuItem | None]:
        return [
            MenuItem("新建文件…", lambda: self.new_file("file"), "Ctrl+N"),
            MenuItem("新建文件夹…", lambda: self.new_file("folder")),
            None,
            MenuItem("打开…", self.open_file_dialog, "Ctrl+O"),
            None,
            MenuItem("保存", self.save_current, "Ctrl+S"),
            MenuItem("另存为…", self.save_file_as, "Ctrl+Shift+S"),
            None,
            MenuItem("退出", self.close),
        ]

    def _tool_menu_items(self) -> list[MenuItem | None]:
        return [
            MenuItem(
                "项目",
                self.toggle_project_panel,
                "Alt+1",
                checked=lambda: self.project_visible and self.active_left_panel == "project",
            ),
            MenuItem(
                "结构",
                self.toggle_outline_panel,
                "Alt+7",
                checked=lambda: self.project_visible and self.active_left_panel == "outline",
            ),
            MenuItem(
                "行号",
                self.toggle_line_numbers,
                checked=lambda: self.line_numbers_visible,
            ),
            MenuItem(
                "问题",
                self.toggle_problems_panel,
                "Alt+6",
                checked=lambda: self.bottom_visible and self.active_tool_tab == "problems",
            ),
            MenuItem(
                "输出",
                self.toggle_output_panel,
                "Alt+4",
                checked=lambda: self.bottom_visible and self.active_tool_tab == "output",
            ),
            None,
            MenuItem("查找…", self.open_find, "Ctrl+F"),
            MenuItem("替换…", self.open_replace, "Ctrl+H"),
            None,
            MenuItem(
                "工具链设置…",
                self.open_settings_dialog,
                "Ctrl+Alt+S",
                enabled=lambda: not self.building,
            ),
        ]

    def _open_popup_menu(self, name: str) -> None:
        if self._popup_menu is not None:
            self._popup_menu.close(restore_focus=False)
            self._popup_menu = None
        button = self._menu_buttons.get(name)
        if button is None:
            return
        self._hide_port_hover()
        for key, menu_button in self._menu_buttons.items():
            menu_button.set_selected(key == name)
        if name == "file":
            items = self._file_menu_items()
            min_width = 270
        else:
            items = self._tool_menu_items()
            min_width = 285
        self._popup_menu = PopupMenu(
            self.root,
            button,
            items,
            min_width=min_width,
            on_close=lambda: self._on_popup_closed(name),
        )

    def _on_popup_closed(self, name: str) -> None:
        self._popup_menu = None
        button = self._menu_buttons.get(name)
        if button is not None:
            button.set_selected(False)

    def _close_popup_menu(self) -> None:
        if self._popup_menu is not None:
            self._popup_menu.close(restore_focus=False)
            self._popup_menu = None

    def _build_bottom_panel(self, center: tk.Misc) -> None:
        bottom_panel = tk.Frame(center, bg=COLORS["panel"], height=ui_px(270))
        bottom_panel.grid(row=1, column=0, sticky="ew")
        bottom_panel.pack_propagate(False)
        self.bottom_panel = bottom_panel

        header = tk.Frame(bottom_panel, bg=COLORS["panel"], height=ui_px(37))
        header.pack(fill="x")
        header.pack_propagate(False)
        self._bottom_header = header

        tabs = tk.Frame(header, bg=COLORS["panel"])
        tabs.pack(side="left", fill="y", padx=(ui_px(6), 0))
        self._tool_tabs: dict[str, tuple[tk.Button, tk.Frame]] = {}
        self.problems_tab_button = self._make_tool_tab(tabs, "问题", "problems")
        self.output_tab_button = self._make_tool_tab(tabs, "构建输出", "output")

        self.hide_bottom_button = FlatButton(
            header, "×", lambda: self.set_bottom_visible(False), kind="ghost", font_size=11, padx=7, pady=0
        )
        self.hide_bottom_button.pack(side="right", padx=(0, ui_px(8)), pady=ui_px(4))
        Tooltip(self.hide_bottom_button, "隐藏工具窗口")

        self.build_badge = tk.Label(
            header,
            text="尚未构建",
            bg=COLORS["panel"],
            fg=COLORS["muted"],
            font=ui_font(8),
        )
        self.build_badge.pack(side="right", padx=(ui_px(4), ui_px(10)))

        self.open_output_button = FlatButton(
            header, "打开输出目录", self.open_output_folder, kind="link", font_size=8, padx=8, pady=4
        )
        self.open_output_button.pack(side="right", padx=ui_px(4))
        self.open_output_button.set_enabled(False)

        tk.Frame(bottom_panel, bg=COLORS["border_soft"], height=1).pack(fill="x")

        self.tool_content = tk.Frame(bottom_panel, bg=COLORS["panel_alt"])
        self.tool_content.pack(fill="both", expand=True)
        self.tool_content.grid_rowconfigure(0, weight=1)
        self.tool_content.grid_columnconfigure(0, weight=1)

        self._build_output_view(self.tool_content)
        self._build_problems_view(self.tool_content)

        self._set_output("尚未构建。\n打开一个 .mc 文件，保存后点击“构建”。", "muted")

    def _make_tool_tab(self, parent: tk.Misc, text: str, key: str) -> tk.Button:
        holder = tk.Frame(parent, bg=COLORS["panel"])
        holder.pack(side="left", fill="y", padx=(ui_px(2), ui_px(2)))
        button = tk.Button(
            holder,
            text=text,
            command=lambda: self._on_tool_tab_clicked(key),
            bg=COLORS["panel"],
            fg=COLORS["muted"],
            activebackground=COLORS["hover"],
            activeforeground=COLORS["text_strong"],
            relief="flat",
            bd=0,
            highlightthickness=0,
            padx=ui_px(11),
            pady=ui_px(5),
            font=ui_font(9),
            cursor="hand2",
            takefocus=True,
        )
        button.pack(side="top", fill="y", expand=True)
        indicator = tk.Frame(holder, bg=COLORS["panel"], height=ui_px(2))
        indicator.pack(side="bottom", fill="x")
        self._tool_tabs[key] = (button, indicator)
        return button

    def _build_output_view(self, parent: tk.Misc) -> None:
        view = tk.Frame(parent, bg=COLORS["panel_alt"])
        view.grid(row=0, column=0, sticky="nsew")
        view.grid_rowconfigure(0, weight=1)
        view.grid_columnconfigure(0, weight=1)
        self.output_view = view

        self.output = tk.Text(view, wrap="word", state="disabled", font=editor_font(10))
        style_text_widget(self.output)
        self.output.configure(
            bg=COLORS["panel_alt"],
            padx=ui_px(14),
            pady=ui_px(10),
            spacing1=ui_px(2),
            spacing3=ui_px(2),
        )
        self.output.grid(row=0, column=0, sticky="nsew")
        self.output_scroll = ttk.Scrollbar(view, orient="vertical", command=self.output.yview)
        self.output_scroll.grid(row=0, column=1, sticky="ns")
        self.output.configure(yscrollcommand=self.output_scroll.set)
        self.output.tag_configure("title", foreground=COLORS["text_strong"], font=ui_font(9, "bold"))
        self.output.tag_configure("success", foreground=COLORS["success"], font=ui_font(9, "bold"))
        self.output.tag_configure("error", foreground=COLORS["error"], font=ui_font(9, "bold"))
        self.output.tag_configure("warning", foreground=COLORS["warning"], font=ui_font(9, "bold"))
        self.output.tag_configure("muted", foreground=COLORS["muted"])

    def _build_problems_view(self, parent: tk.Misc) -> None:
        view = tk.Frame(parent, bg=COLORS["panel_alt"])
        view.grid(row=0, column=0, sticky="nsew")
        view.grid_rowconfigure(0, weight=1)
        view.grid_columnconfigure(0, weight=1)
        self.problems_view = view

        self.problems_tree = ttk.Treeview(
            view,
            columns=("level", "description", "location"),
            show="headings",
            style="Problems.Treeview",
            selectmode="browse",
        )
        self.problems_tree.heading("level", text="级别", anchor="center")
        self.problems_tree.heading("description", text="问题", anchor="w")
        self.problems_tree.heading("location", text="位置", anchor="w")
        self.problems_tree.column(
            "level", width=ui_px(62), minwidth=ui_px(52), anchor="center", stretch=False
        )
        self.problems_tree.column(
            "description", width=ui_px(560), minwidth=ui_px(220), anchor="w", stretch=True
        )
        self.problems_tree.column(
            "location", width=ui_px(210), minwidth=ui_px(130), anchor="w", stretch=False
        )
        self.problems_tree.tag_configure("error", foreground=COLORS["error"])
        self.problems_tree.tag_configure("warning", foreground=COLORS["warning"])
        self.problems_tree.tag_configure("info", foreground=COLORS["accent_text"])
        self.problems_tree.grid(row=0, column=0, sticky="nsew")
        self.problems_scroll = ttk.Scrollbar(view, orient="vertical", command=self.problems_tree.yview)
        self.problems_scroll.grid(row=0, column=1, sticky="ns")
        self.problems_hscroll = ttk.Scrollbar(view, orient="horizontal", command=self.problems_tree.xview)
        self.problems_hscroll.grid(row=1, column=0, sticky="ew")
        self._problems_hscroll_shown = True
        self.problems_tree.configure(
            yscrollcommand=self.problems_scroll.set,
            xscrollcommand=self._on_problems_xscroll,
        )

        self.problems_empty = tk.Label(
            view,
            text="还没有问题。\n构建后，编译器诊断会显示在这里。",
            bg=COLORS["panel_alt"],
            fg=COLORS["faint"],
            font=ui_font(9),
            justify="center",
            anchor="center",
        )
        self.problems_tree.bind("<Double-1>", self._on_problem_double_click, add="+")
        self.problems_tree.bind("<Return>", self._on_problem_return, add="+")

    def _on_problems_xscroll(self, first: str, last: str) -> None:
        self.problems_hscroll.set(first, last)
        # Like the code editor, hide the horizontal bar while the table fits.
        should_show = not (float(first) <= 0.0001 and float(last) >= 0.9999)
        if should_show != self._problems_hscroll_shown:
            self._problems_hscroll_shown = should_show
            if should_show:
                self.problems_hscroll.grid()
            else:
                self.problems_hscroll.grid_remove()

    def _build_status_bar(self) -> None:
        bar = tk.Frame(self.root, bg=COLORS["panel"], height=ui_px(25), highlightthickness=0)
        bar.grid(row=2, column=0, sticky="ew")
        bar.pack_propagate(False)
        self.status_bar = bar

        self.status_dot = tk.Canvas(
            bar, width=ui_px(8), height=ui_px(8), bg=COLORS["panel"], highlightthickness=0
        )
        self.status_dot.pack(side="left", padx=(ui_px(12), ui_px(6)), pady=ui_px(8))
        self._status_dot_id = self.status_dot.create_oval(
            ui_px(1), ui_px(1), ui_px(7), ui_px(7), fill=COLORS["accent"], outline=""
        )

        self.status_var = tk.StringVar(value="就绪")
        tk.Label(
            bar,
            textvariable=self.status_var,
            bg=COLORS["panel"],
            fg=COLORS["text"],
            font=ui_font(8),
            anchor="w",
        ).pack(side="left", padx=(0, ui_px(14)))

        self.toolchain_dot = tk.Canvas(
            bar, width=ui_px(8), height=ui_px(8), bg=COLORS["panel"], highlightthickness=0
        )
        self.toolchain_dot.pack(side="left", padx=(0, ui_px(5)), pady=ui_px(8))
        self._toolchain_dot_id = self.toolchain_dot.create_oval(
            ui_px(1), ui_px(1), ui_px(7), ui_px(7), fill=COLORS["success"], outline=""
        )
        self.toolchain_status_var = tk.StringVar(value="工具链就绪")
        self.toolchain_status_label = tk.Label(
            bar,
            textvariable=self.toolchain_status_var,
            bg=COLORS["panel"],
            fg=COLORS["muted"],
            font=ui_font(8),
            anchor="w",
        )
        self.toolchain_status_label.pack(side="left")

        tk.Label(bar, text="MiniC", bg=COLORS["panel"], fg=COLORS["muted"], font=ui_font(8)).pack(
            side="right", padx=(ui_px(7), ui_px(12))
        )
        tk.Label(bar, text="LF", bg=COLORS["panel"], fg=COLORS["muted"], font=ui_font(8)).pack(
            side="right", padx=ui_px(7)
        )
        tk.Label(bar, text="UTF-8", bg=COLORS["panel"], fg=COLORS["muted"], font=ui_font(8)).pack(
            side="right", padx=ui_px(7)
        )
        self.cursor_var = tk.StringVar(value="Ln 1, Col 1")
        tk.Label(
            bar,
            textvariable=self.cursor_var,
            bg=COLORS["panel"],
            fg=COLORS["text"],
            font=ui_font(8),
        ).pack(side="right", padx=(ui_px(7), ui_px(12)))
        self.problem_summary_var = tk.StringVar(value="错误 0  警告 0")
        tk.Label(
            bar,
            textvariable=self.problem_summary_var,
            bg=COLORS["panel"],
            fg=COLORS["muted"],
            font=ui_font(8),
        ).pack(side="right", padx=ui_px(7))

    def _bind_shortcuts(self) -> None:
        self.root.bind("<Control-n>", lambda _e: self._shortcut(self.new_file))
        self.root.bind("<Control-o>", lambda _e: self._shortcut(self.open_file_dialog))
        self.root.bind("<Control-s>", lambda _e: self._shortcut(self.save_current))
        self.root.bind("<Control-Shift-s>", lambda _e: self._shortcut(self.save_file_as))
        self.root.bind("<Control-Shift-S>", lambda _e: self._shortcut(self.save_file_as))
        self.root.bind("<Control-f>", lambda _e: self._shortcut(self.open_find))
        self.root.bind("<Control-h>", lambda _e: self._shortcut(self.open_replace))
        self.root.bind("<F5>", lambda _e: self._shortcut(self.build_current))
        self.root.bind("<Control-F2>", lambda _e: self._shortcut(self.cancel_build))
        self.root.bind("<Control-Alt-s>", lambda _e: self._shortcut(self.open_settings_dialog))
        self.root.bind("<Control-Alt-S>", lambda _e: self._shortcut(self.open_settings_dialog))
        self.root.bind("<Alt-1>", lambda _e: self._shortcut(self.toggle_project_panel))
        self.root.bind("<Alt-7>", lambda _e: self._shortcut(self.toggle_outline_panel))
        self.root.bind("<Alt-6>", lambda _e: self._shortcut(self.toggle_problems_panel))
        self.root.bind("<Alt-4>", lambda _e: self._shortcut(self.toggle_output_panel))
        self.root.bind("<F11>", self.toggle_fullscreen)
        self.root.bind("<Escape>", self.exit_fullscreen)

    @staticmethod
    def _shortcut(callback):
        callback()
        return "break"

    # ============================================================== view state
    @property
    def dirty(self) -> bool:
        return self.editor.get_content() != self.saved_text

    def _display_name(self) -> str:
        return self.current_path.name if self.current_path is not None else "未命名"

    def _update_title(self) -> None:
        marker = " *" if self.dirty else ""
        self.root.title(f"{self._display_name()}{marker} — MiniC IDE")

    def _update_tab_label(self) -> None:
        self.tab_title_var.set(self._display_name())
        self.tab_dirty_dot.configure(text="●" if self.dirty else "")

    def _update_breadcrumb(self) -> None:
        if self.current_path is None:
            self.breadcrumb_var.set("未命名  ›  尚未保存")
            return
        path = self.current_path
        try:
            relative = path.relative_to(WORKSPACE_ROOT)
            parts = [WORKSPACE_ROOT.name, *relative.parts]
        except ValueError:
            parts = list(path.parts)
        if len(parts) > 5:
            if len(parts) >= 2 and parts[1] in {"", "\\"}:
                parts = [parts[0], "…", *parts[-3:]]
            else:
                parts = ["…", *parts[-4:]]
        self.breadcrumb_var.set("  ›  ".join(parts))

    def _on_editor_changed(self) -> None:
        self._update_title()
        self._update_tab_label()
        self.editor.clear_problem_marker()
        if not self.building:
            self._set_status_tone("warning" if self.dirty else "accent")
        if self.dirty:
            self.status_var.set("未保存的更改")
        elif self.current_path is None:
            self.status_var.set("新建文件")
        else:
            self.status_var.set("已保存")
        bar = getattr(self, "find_bar", None)
        if bar is not None:
            bar.on_editor_changed()

    def _on_cursor_changed(self, line: int, column: int) -> None:
        self.cursor_var.set(f"Ln {line}, Col {column}")

    def _on_analysis_updated(self, analysis: AnalysisResult) -> None:
        """Apply fresh folding regions and outline entries on the Tk thread."""
        self.editor.set_fold_regions(analysis.folds)
        self.outline_panel.set_symbols(analysis.functions, analysis.globals)

    def _on_outline_activate(self, line: int, column: int) -> None:
        self.editor.reveal_location(line, column, mark=False)
        self.status_var.set(f"已跳转到结构：第 {line} 行，第 {column} 列")
        self._set_status_tone("accent")

    def open_find(self) -> None:
        self.find_bar.show(show_replace=False)

    def open_replace(self) -> None:
        self.find_bar.show(show_replace=True)

    def toggle_fullscreen(self, _event=None):
        self.fullscreen = not self.fullscreen
        self.root.attributes("-fullscreen", self.fullscreen)
        return "break"

    def exit_fullscreen(self, _event=None):
        if self.fullscreen:
            self.fullscreen = False
            self.root.attributes("-fullscreen", False)
        return None

    def _apply_saved_view_state(self) -> None:
        self.editor.set_gutter_visible(self.line_numbers_visible)
        self._apply_left_visibility()
        if not self.bottom_visible:
            self.bottom_panel.grid_remove()
        self._select_tool_tab(self.active_tool_tab, update_controls=False)
        self._update_view_controls()

    def _apply_left_visibility(self) -> None:
        if not self.project_visible:
            self.project_panel.grid_remove()
            self.outline_panel.grid_remove()
            self.project_separator.grid_remove()
            return
        if self.active_left_panel == "outline":
            self.project_panel.grid_remove()
            self.outline_panel.grid(row=0, column=1, sticky="ns")
        else:
            self.outline_panel.grid_remove()
            self.project_panel.grid(row=0, column=1, sticky="ns")
        self.project_separator.grid(row=0, column=2, sticky="ns")

    def _update_view_controls(self) -> None:
        project_active = self.project_visible and self.active_left_panel == "project"
        outline_active = self.project_visible and self.active_left_panel == "outline"
        self.project_rail_button.set_selected(project_active)
        self.outline_rail_button.set_selected(outline_active)

    def _persist_view_settings(self) -> None:
        self.settings = replace(
            self.settings,
            project_visible=self.project_visible,
            line_numbers_visible=self.line_numbers_visible,
            bottom_visible=self.bottom_visible,
            tool_tab=self.active_tool_tab,
            active_left_panel=self.active_left_panel,
        )
        try:
            self.settings_store.save(self.settings)
        except SettingsError as exc:
            self.status_var.set(str(exc))

    def set_left_panel(self, panel: str | None, persist: bool = True) -> None:
        """Show the left tool window on *panel*, or hide it with ``None``."""
        if panel is None:
            self.project_visible = False
        elif panel in {"project", "outline"}:
            self.active_left_panel = panel
            self.project_visible = True
        else:
            return
        self._apply_left_visibility()
        self._update_view_controls()
        if persist:
            self._persist_view_settings()

    def set_project_visible(self, visible: bool, persist: bool = True) -> None:
        """Compatibility helper: False hides only while Project is active."""
        if visible:
            self.set_left_panel("project", persist=persist)
        elif self.active_left_panel == "project":
            self.set_left_panel(None, persist=persist)

    def toggle_project_panel(self) -> None:
        if self.project_visible and self.active_left_panel == "project":
            self.set_left_panel(None)
        else:
            self.set_left_panel("project")

    def toggle_outline_panel(self) -> None:
        if self.project_visible and self.active_left_panel == "outline":
            self.set_left_panel(None)
        else:
            self.set_left_panel("outline")

    def set_line_numbers_visible(self, visible: bool, persist: bool = True) -> None:
        self.line_numbers_visible = bool(visible)
        self.editor.set_gutter_visible(self.line_numbers_visible)
        self._update_view_controls()
        if persist:
            self._persist_view_settings()

    def toggle_line_numbers(self) -> None:
        self.set_line_numbers_visible(not self.line_numbers_visible)

    def set_bottom_visible(self, visible: bool, persist: bool = True) -> None:
        self.bottom_visible = bool(visible)
        if self.bottom_visible:
            self.bottom_panel.grid()
        else:
            self.bottom_panel.grid_remove()
        self._update_view_controls()
        if persist:
            self._persist_view_settings()

    def _select_tool_tab(self, tab: str, *, update_controls: bool = True) -> None:
        if tab not in {"problems", "output"}:
            tab = "output"
        self.active_tool_tab = tab
        if tab == "problems":
            self.problems_view.tkraise()
        else:
            self.output_view.tkraise()
        for key, (button, indicator) in self._tool_tabs.items():
            active = key == tab
            button.configure(
                fg=COLORS["text_strong"] if active else COLORS["muted"],
                bg=COLORS["panel"],
                activebackground=COLORS["hover"],
                activeforeground=COLORS["text_strong"],
            )
            indicator.configure(bg=COLORS["accent"] if active else COLORS["panel"])
        if update_controls:
            self._update_view_controls()

    def _on_tool_tab_clicked(self, tab: str) -> None:
        self._select_tool_tab(tab)
        self._persist_view_settings()

    def show_tool_window(self, tab: str) -> None:
        """Open the bottom tool window on the requested tab (toolbar action)."""
        self.bottom_visible = True
        self.bottom_panel.grid()
        self._select_tool_tab(tab)
        self._persist_view_settings()

    def toggle_problems_panel(self) -> None:
        if self.bottom_visible and self.active_tool_tab == "problems":
            self.set_bottom_visible(False)
        else:
            self.show_tool_window("problems")

    def toggle_output_panel(self) -> None:
        if self.bottom_visible and self.active_tool_tab == "output":
            self.set_bottom_visible(False)
        else:
            self.show_tool_window("output")

    # =================================================================== files
    def _default_dialog_dir(self) -> str:
        if self.current_path is not None:
            return str(self.current_path.parent)
        examples = self.toolchain.minic_exe.parent.parent / "examples"
        if examples.is_dir():
            return str(examples)
        return str(WORKSPACE_ROOT)

    def confirm_discard(self) -> bool:
        """Return True when the pending action may proceed."""
        if not self.dirty:
            return True
        choice = messagebox.askyesnocancel(
            "未保存的更改",
            f"“{self._display_name()}”有未保存的更改，是否先保存？",
            parent=self.root,
        )
        if choice is None:
            return False
        if choice:
            return self.save_current()
        return True

    def _reveal_current_in_project(self) -> None:
        if self.current_path is not None:
            self.project_panel.reveal_path(self.current_path)

    def _refresh_project_after_new_path(self) -> None:
        self.project_panel.refresh()
        self._reveal_current_in_project()

    def _default_new_dir(self) -> str:
        if self.current_path is not None:
            return str(self.current_path.parent)
        return str(WORKSPACE_ROOT)

    def ask_new_item(self, initial_mode: str = "file") -> tuple[str, Path] | None:
        """Show the New dialog and return (mode, target) or None on cancel."""
        dialog = NewItemDialog(self.root, self._default_new_dir(), initial_mode)
        dialog.show_modal()
        if not dialog.saved or dialog.target_path is None:
            return None
        return dialog.mode, dialog.target_path

    def new_file(self, initial_mode: str = "file") -> bool:
        choice = self.ask_new_item(initial_mode)
        if choice is None:
            return False
        return self.create_new_item(*choice)

    def create_new_item(self, mode: str, target: Path) -> bool:
        if mode == "folder":
            return self.create_new_folder_at(target)
        if mode != "file":
            return False
        if not self.confirm_discard():
            return False
        return self.create_new_file_at(target)

    def create_new_folder_at(self, target: Path) -> bool:
        target = absolute_path(target)
        if target.exists():
            messagebox.showerror(
                "无法新建文件夹",
                f"同名文件或文件夹已存在：\n{target}",
                parent=self.root,
            )
            return False
        try:
            target.mkdir(parents=False, exist_ok=False)
        except OSError as exc:
            messagebox.showerror(
                "无法新建文件夹", f"{target}\n{_error_detail(exc)}", parent=self.root
            )
            return False
        self.set_left_panel("project")
        self.project_panel.refresh()
        self.project_panel.reveal_path(target)
        self.status_var.set(f"已新建文件夹：{target.name}")
        if not self.building:
            self._set_status_tone("accent")
        return True

    def _close_find_for_document_change(self) -> None:
        bar = getattr(self, "find_bar", None)
        if bar is not None and bar.visible:
            bar.close(focus_editor=False)

    def create_new_file_at(self, target: Path) -> bool:
        """Create the chosen empty file and open it in the current editor."""
        target = Path(target).resolve()
        try:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text("", encoding="utf-8", newline="\n")
        except OSError as exc:
            messagebox.showerror("无法新建文件", f"{target}\n{_error_detail(exc)}", parent=self.root)
            return False
        self._close_find_for_document_change()
        self.current_path = target
        self.saved_text = ""
        self.editor.set_content("")
        self.highlighter.apply_highlight()
        self.editor.text.edit_modified(False)
        self._update_title()
        self._update_tab_label()
        self._update_breadcrumb()
        self._refresh_project_after_new_path()
        if self.project_visible and self.active_left_panel != "project":
            self.set_left_panel("project")
        self.status_var.set(f"已新建：{target.name}")
        if not self.building:
            self._set_status_tone("accent")
        self.editor.text.focus_set()
        return True

    def load_file(self, path: Path) -> bool:
        path = Path(path).resolve()
        try:
            with path.open("r", encoding="utf-8-sig", newline=None) as handle:
                text = handle.read()
        except (OSError, UnicodeError) as exc:
            messagebox.showerror("无法打开文件", f"{path}\n{_error_detail(exc)}", parent=self.root)
            return False
        self._close_find_for_document_change()
        self.current_path = path
        self.editor.set_content(text)
        self.highlighter.apply_highlight()
        self.saved_text = self.editor.get_content()
        self.editor.text.edit_modified(False)
        self._update_title()
        self._update_tab_label()
        self._update_breadcrumb()
        self._reveal_current_in_project()
        self.status_var.set(f"已打开：{path.name}")
        if not self.building:
            self._set_status_tone("accent")
        self.editor.text.focus_set()
        return True

    def _open_project_file(self, path: Path) -> None:
        target = Path(path).resolve()
        if _same_path(self.current_path, target):
            return
        if not self.confirm_discard():
            self._reveal_current_in_project()
            return
        self.load_file(target)

    def open_file_dialog(self) -> None:
        if not self.confirm_discard():
            return
        filename = filedialog.askopenfilename(
            parent=self.root,
            title="打开 MiniC 源文件",
            initialdir=self._default_dialog_dir(),
            filetypes=[("MiniC 源文件", "*.mc"), ("所有文件", "*.*")],
        )
        if filename:
            self.load_file(Path(filename))

    def _write_to(self, target: Path) -> bool:
        content = self.editor.get_content()
        old_path = self.current_path
        try:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(content, encoding="utf-8", newline="\n")
        except OSError as exc:
            messagebox.showerror("保存失败", f"{target}\n{_error_detail(exc)}", parent=self.root)
            return False
        self.current_path = target.resolve()
        self.saved_text = content
        self.editor.text.edit_modified(False)
        self._update_title()
        self._update_tab_label()
        self._update_breadcrumb()
        if not _same_path(old_path, self.current_path):
            self._refresh_project_after_new_path()
        self.status_var.set(f"已保存：{self.current_path.name}")
        if not self.building:
            self._set_status_tone("accent")
        return True

    def save_current(self) -> bool:
        if self.current_path is None:
            return self.save_file_as()
        return self._write_to(self.current_path)

    def save_file_as(self) -> bool:
        suggested = self.current_path.name if self.current_path is not None else "untitled.mc"
        filename = filedialog.asksaveasfilename(
            parent=self.root,
            title="另存为 MiniC 源文件",
            initialdir=self._default_dialog_dir(),
            initialfile=suggested,
            defaultextension=".mc",
            filetypes=[("MiniC 源文件", "*.mc"), ("所有文件", "*.*")],
        )
        if not filename:
            return False
        return self._write_to(Path(filename))

    # ========================================================== toolchain config
    def _load_current_port_catalog(self) -> tuple[PortInfo, ...]:
        try:
            return load_port_catalog(self.toolchain.ports_file)
        except (OSError, UnicodeError):
            return ()

    def _refresh_port_catalog_lookup(self) -> None:
        self.port_catalog = self._load_current_port_catalog()
        self._port_by_name = {port.name: port for port in self.port_catalog}
        self._port_by_address = {port.address: port for port in self.port_catalog}

    def _load_current_port_names(self) -> frozenset[str]:
        """Compatibility helper returning only catalogue names."""
        return frozenset(self._load_current_port_catalog_names())

    def _load_current_port_catalog_names(self) -> list[str]:
        try:
            return [port.name for port in load_port_catalog(self.toolchain.ports_file)]
        except (OSError, UnicodeError):
            return []

    # -------------------------------------------------------------- port hover
    def _bind_port_hover(self) -> None:
        self.editor.text.bind("<Motion>", self._on_editor_motion, add="+")
        self.editor.text.bind("<Leave>", lambda _e: self._hide_port_hover(), add="+")
        self.editor.text.bind("<ButtonPress>", lambda _e: self._hide_port_hover(), add="+")
        self.editor.text.bind("<MouseWheel>", lambda _e: self._hide_port_hover(), add="+")
        self.editor.text.bind("<KeyRelease>", lambda _e: self._hide_port_hover(), add="+")

    def _cancel_hover_job(self) -> None:
        if self._hover_job is not None:
            try:
                self.editor.text.after_cancel(self._hover_job)
            except (tk.TclError, ValueError):
                pass
            self._hover_job = None

    def _hide_hover_tip(self) -> None:
        if self._hover_tip is not None:
            try:
                self._hover_tip.destroy()
            except tk.TclError:
                pass
            self._hover_tip = None

    def _hide_port_hover(self) -> None:
        self._cancel_hover_job()
        self._hide_hover_tip()
        self._pending_hover = None

    def _port_hover_details(self, offset: int) -> tuple[PortInfo | None, int | None, str] | None:
        """Return (catalogue entry, numeric address, token text) at an offset."""
        token = self.highlighter.token_at_offset(offset)
        if token is None or token.kind != "port":
            return None
        raw = self.editor.get_content()[token.start:token.end]
        if not raw.startswith("$"):
            return None
        body = raw[1:]
        if body and body[0].isdigit():
            try:
                value = int(body, 0)
            except ValueError:
                return None
            return self._port_by_address.get(value), value, raw
        return self._port_by_name.get(body), None, raw

    def _on_editor_motion(self, event) -> None:
        self._hide_port_hover()
        try:
            index = self.editor.text.index(f"@{event.x},{event.y}")
            counted = self.editor.text.count("1.0", index, "chars")
            offset = counted[0] if counted else 0
        except tk.TclError:
            return
        details = self._port_hover_details(offset)
        if details is None:
            return
        info, address, raw = details
        if info is None and address is None:
            return
        self._pending_hover = (int(event.x_root), int(event.y_root), info, address, raw)
        self._hover_job = self.editor.text.after(450, self._show_port_hover)

    def _show_port_hover(self) -> None:
        self._hover_job = None
        pending = self._pending_hover
        if pending is None:
            return
        x_root, y_root, info, address, raw = pending
        self._hide_hover_tip()
        try:
            tip = tk.Toplevel(self.editor.text)
            tip.wm_overrideredirect(True)
            tip.configure(bg=COLORS["border"])
            try:
                tip.attributes("-topmost", True)
            except tk.TclError:
                pass
            card = tk.Frame(tip, bg=COLORS["panel_alt"])
            card.pack(padx=1, pady=1)
            padding = ui_px(12)
            if info is not None:
                title = info.name
                subtitle = f"{raw}  ·  MMIO 端口"
                shown_address = address if address is not None else info.address
                rows = (
                    ("地址", f"0x{shown_address:08X}"),
                    ("位宽", f"{info.width} 位"),
                    ("访问", info.access_label),
                )
            else:
                title = "MMIO 端口"
                subtitle = f"{raw}  ·  未在当前端口目录中找到"
                rows = (("地址", f"0x{address:08X}"),) if address is not None else ()
            tk.Label(
                card,
                text=title,
                bg=COLORS["panel_alt"],
                fg=COLORS["text_strong"],
                font=ui_font(10, "bold"),
                anchor="w",
            ).pack(fill="x", padx=padding, pady=(ui_px(9), 0))
            tk.Label(
                card,
                text=subtitle,
                bg=COLORS["panel_alt"],
                fg=COLORS["muted"],
                font=ui_font(8),
                anchor="w",
            ).pack(fill="x", padx=padding, pady=(ui_px(1), ui_px(6)))
            if rows:
                grid = tk.Frame(card, bg=COLORS["panel_alt"])
                grid.pack(fill="x", padx=padding, pady=(0, ui_px(10)))
                for row, (label, value) in enumerate(rows):
                    tk.Label(
                        grid,
                        text=label,
                        bg=COLORS["panel_alt"],
                        fg=COLORS["faint"],
                        font=ui_font(8),
                        anchor="w",
                        width=4,
                    ).grid(row=row, column=0, sticky="w", pady=ui_px(1))
                    tk.Label(
                        grid,
                        text=value,
                        bg=COLORS["panel_alt"],
                        fg=COLORS["text"],
                        font=ui_font(9),
                        anchor="w",
                    ).grid(row=row, column=1, sticky="w", padx=(ui_px(10), 0), pady=ui_px(1))
            else:
                tk.Frame(card, bg=COLORS["panel_alt"], height=ui_px(4)).pack()
            tip.update_idletasks()
            width = tip.winfo_reqwidth()
            height = tip.winfo_reqheight()
            screen_w = self.root.winfo_screenwidth()
            screen_h = self.root.winfo_screenheight()
            x = min(max(0, x_root + ui_px(14)), max(0, screen_w - width - 8))
            y = min(max(0, y_root + ui_px(20)), max(0, screen_h - height - 8))
            tip.geometry(f"+{x}+{y}")
            self._hover_tip = tip
        except tk.TclError:
            self._hover_tip = None

    def _refresh_toolchain_indicator(self) -> None:
        try:
            self.toolchain.validate()
        except ToolchainError as exc:
            self.toolchain_status_var.set("工具链未就绪")
            self._toolchain_state_error = str(exc)
            color = COLORS["warning"]
        else:
            self.toolchain_status_var.set("工具链就绪")
            self._toolchain_state_error = ""
            color = COLORS["success"]
        try:
            self.toolchain_dot.itemconfigure(self._toolchain_dot_id, fill=color)
            self.toolchain_dot.configure(bg=COLORS["panel"])
        except tk.TclError:
            pass

    def apply_toolchain_config(self, exe_text: str, ports_text: str) -> str | None:
        """Validate, persist and apply new toolchain paths.

        Returns ``None`` on success or a user-readable error for inline display
        in the settings dialog.  Called on the Tk main thread only.
        """
        candidate = Toolchain(exe_text, ports_text, self.toolchain.build_root)
        try:
            candidate.validate()
        except ToolchainError as exc:
            return str(exc)
        new_settings = replace(
            self.settings,
            minic_exe=candidate.minic_exe,
            ports_file=candidate.ports_file,
        )
        try:
            self.settings_store.save(new_settings)
        except SettingsError as exc:
            return str(exc)
        self.settings = new_settings
        self.toolchain = candidate
        self._refresh_port_catalog_lookup()
        self.highlighter.set_port_names(self._port_by_name.keys())
        self._hide_port_hover()
        self._refresh_toolchain_indicator()
        self.status_var.set("工具链设置已保存")
        if not self.building:
            self._set_status_tone("accent")
        return None

    def open_settings_dialog(self) -> None:
        if self.building:
            return
        dialog = ToolchainSettingsDialog(
            self.root,
            self.toolchain.minic_exe,
            self.toolchain.ports_file,
            self.apply_toolchain_config,
        )
        dialog.show_modal()

    # ================================================================== output
    def _set_output(self, text: str = "", tag: str | None = None) -> None:
        self.output.configure(state="normal")
        self.output.delete("1.0", "end")
        self.output.insert("end", text, (tag,) if tag else ())
        self.output.configure(state="disabled")

    def _set_status_tone(self, tone: str) -> None:
        color = COLORS.get(tone, COLORS["accent"])
        try:
            self.status_dot.itemconfigure(self._status_dot_id, fill=color)
        except (AttributeError, tk.TclError):
            pass

    def _render_build_output(self, result: BuildResult, elapsed_seconds: float) -> None:
        badge_tag = "success" if result.success else "warning" if result.cancelled else "error"
        self.output.configure(state="normal")
        self.output.delete("1.0", "end")
        self.output.insert("end", result.message + "\n", (badge_tag,))
        self.output.insert("end", f"耗时：{elapsed_seconds:.2f} 秒\n")
        self.output.insert("end", f"退出码：{result.returncode}\n", ("title",))

        if result.cancelled:
            self.output.insert("end", "\n本次构建已取消，未产出 COE 文件。\n", ("muted",))
            if result.stderr.strip():
                self.output.insert("end", "\n错误信息\n", ("title",))
                self.output.insert("end", result.stderr.rstrip() + "\n")
            if result.stdout.strip():
                self.output.insert("end", "\n标准输出\n", ("title",))
                self.output.insert("end", result.stdout.rstrip() + "\n")
        else:
            if result.stderr.strip():
                self.output.insert("end", "\n错误信息\n", ("title",))
                self.output.insert("end", result.stderr.rstrip() + "\n")
            elif not result.success:
                self.output.insert("end", "\n工具链没有提供更多错误信息。\n", ("muted",))

            self.output.insert("end", "\n输出文件\n", ("title",))
            for label, path in (("指令映像", result.prgm_coe), ("数据映像", result.dmem_coe)):
                if path.is_file():
                    self.output.insert(
                        "end", f"  {label}  {path.name}  {path.stat().st_size:,} 字节\n"
                    )
                    self.output.insert("end", f"  {path}\n", ("muted",))
                else:
                    self.output.insert("end", f"  {label}  {path.name}  未生成\n")
            if result.stdout.strip():
                self.output.insert("end", "\n标准输出\n", ("title",))
                self.output.insert("end", result.stdout.rstrip() + "\n")

        self.output.insert("end", "\n命令行\n", ("title",))
        self.output.insert("end", format_command(result.command) + "\n")
        self.output.configure(state="disabled")
        self.output.yview_moveto(0.0)

    def _clear_problems_ui(self, empty_text: str = "正在构建，完成后在此显示诊断。") -> None:
        self._populate_problems([], empty_text=empty_text)

    def _populate_problems(
        self,
        problems: list[Problem],
        *,
        empty_text: str = "还没有问题。\n构建后，编译器诊断会显示在这里。",
    ) -> None:
        self.problems = list(problems)
        for item in self.problems_tree.get_children(""):
            self.problems_tree.delete(item)
        for index, problem in enumerate(self.problems):
            self.problems_tree.insert(
                "",
                "end",
                iid=f"problem-{index}",
                values=(problem.level_label, problem.description, problem.location_label),
                tags=(problem.severity,),
            )
        if self.problems:
            self.problems_empty.place_forget()
        else:
            self.problems_empty.configure(text=empty_text)
            self.problems_empty.place(relx=0.5, rely=0.57, anchor="center")
            self.problems_empty.lift()
        count = len(self.problems)
        self.problems_tab_button.configure(text=f"问题  {count}" if count else "问题")
        errors = sum(1 for p in self.problems if p.severity == "error")
        warnings = sum(1 for p in self.problems if p.severity == "warning")
        self.problem_summary_var.set(f"错误 {errors}  警告 {warnings}")

    def open_output_folder(self) -> None:
        if self._last_result is None:
            return
        folder = self._last_result.prgm_coe.parent
        if not folder.is_dir():
            messagebox.showinfo("输出目录不存在", f"本次构建还没有输出目录：\n{folder}", parent=self.root)
            return
        try:
            open_in_file_manager(folder)
        except Exception as exc:
            messagebox.showerror("无法打开输出目录", f"{folder}\n{_error_detail(exc)}", parent=self.root)

    def _set_build_badge(self, text: str, color: str) -> None:
        self.build_badge.configure(text=text, fg=color)

    def _set_build_controls(self, running: bool) -> None:
        self.build_button.set_enabled(not running)
        self.cancel_button.set_enabled(running)
        if not running:
            self.cancel_button.set_text("取消")

    def _show_build_error(self, message: str, elapsed_seconds: float = 0.0, title: str = "构建未启动") -> None:
        self._last_result = None
        self._set_build_badge(title, COLORS["error"])
        self.status_var.set("构建失败")
        self._set_status_tone("error")
        self.open_output_button.set_enabled(False)
        text = title + "\n\n" + message
        if elapsed_seconds:
            text += f"\n\n耗时：{elapsed_seconds:.2f} 秒"
        self._set_output(text, "error")
        self._select_tool_tab("output")
        if not self.bottom_visible:
            self.set_bottom_visible(True, persist=False)
        self._populate_problems(
            [], empty_text="本次构建没有可定位的问题。\n请查看“构建输出”中的原文。"
        )

    def _show_build_result(self, result: BuildResult, elapsed_seconds: float) -> None:
        self._last_result = result
        if result.cancelled:
            self._set_build_badge("已取消", COLORS["warning"])
            self.status_var.set("已取消构建")
            self._set_status_tone("warning")
        elif result.success:
            self._set_build_badge("构建成功", COLORS["success"])
            self.status_var.set("构建成功")
            self._set_status_tone("success")
        else:
            self._set_build_badge("构建失败", COLORS["error"])
            self.status_var.set(f"构建失败，退出码 {result.returncode}")
            self._set_status_tone("error")

        self._render_build_output(result, elapsed_seconds)
        self.editor.clear_problem_marker()
        problems: list[Problem] = []
        if not result.cancelled:
            combined = "\n".join(part for part in (result.stderr, result.stdout) if part)
            problems = parse_problems(combined, base_dir=result.prgm_coe.parent)
        if result.cancelled:
            empty_message = "本次构建已取消，没有新的问题。"
        elif result.success:
            empty_message = "没有问题。本次构建未报告可定位的诊断。"
        elif problems:
            empty_message = "没有问题。"
        else:
            empty_message = "编译器没有提供可定位到源文件的问题。\n请查看“构建输出”中的原文。"
        self._populate_problems(problems, empty_text=empty_message)
        self.open_output_button.set_enabled(result.prgm_coe.parent.is_dir())

        if not result.success and not result.cancelled:
            if problems:
                # Bring the Problems tab forward without forcing the user's
                # tool window back open if they hid it during the build.
                self._select_tool_tab("problems")
            else:
                self._select_tool_tab("output")
        self.output.yview_moveto(0.0)
        if problems:
            self.problems_tree.selection_remove(self.problems_tree.selection())

    # ============================================================ problem jump
    def _problem_for_iid(self, iid: str | None) -> Problem | None:
        if not iid or not iid.startswith("problem-"):
            return None
        try:
            index = int(iid.split("-", 1)[1])
        except ValueError:
            return None
        if 0 <= index < len(self.problems):
            return self.problems[index]
        return None

    def _on_problem_double_click(self, event) -> str | None:
        iid = self.problems_tree.identify_row(event.y)
        if not iid:
            return None
        self.problems_tree.selection_set(iid)
        self.problems_tree.focus(iid)
        self.jump_to_problem(iid)
        return "break"

    def _on_problem_return(self, _event=None) -> str | None:
        iid = self.problems_tree.focus() or (self.problems_tree.selection() or [None])[0]
        if iid:
            self.jump_to_problem(iid)
            return "break"
        return None

    def jump_to_problem(self, iid: str) -> bool:
        """Open the diagnostic's file if needed and place the caret at its location."""
        problem = self._problem_for_iid(iid)
        if problem is None:
            return False
        target = absolute_path(problem.file)
        if not target.is_file():
            messagebox.showerror(
                "无法打开问题位置",
                f"找不到源文件：\n{target}",
                parent=self.root,
            )
            return False
        if not _same_path(self.current_path, target):
            if not self.confirm_discard():
                return False
            if not self.load_file(target):
                return False
        # A diagnostic line may point past the current end of file; the editor
        # clamps both line and column so the click always lands somewhere safe.
        self.editor.reveal_location(problem.line, problem.column, mark=True)
        self.status_var.set(
            f"已定位：{problem.file.name} 第 {problem.line} 行，第 {problem.column} 列"
        )
        self._set_status_tone("accent")
        return True

    # =================================================================== build
    def _show_building_ui(self, source: Path) -> None:
        self._last_result = None
        self._set_build_controls(True)
        self._set_build_badge("正在构建…", COLORS["warning"])
        self.status_var.set("正在构建…")
        self._set_status_tone("warning")
        self.open_output_button.set_enabled(False)
        self._set_output(
            "正在构建…\n\n源文件\n  "
            + str(source)
            + "\n\n正在后台调用 MiniC 工具链，请稍候。点击“取消”可终止本次构建。",
            "warning",
        )
        self._clear_problems_ui("正在构建，完成后在此显示诊断。")
        self._select_tool_tab("output")
        if not self.bottom_visible:
            self.set_bottom_visible(True, persist=False)
        self.editor.clear_problem_marker()

    def build_current(self) -> bool:
        """Start a saved source build on a worker thread.

        Repeated clicks/F5 while building are ignored.  This method returns as
        soon as the worker has been scheduled; the Tk main loop keeps painting
        and the result is delivered through ``after`` polling.
        """
        if self.building:
            return False
        if self.current_path is None:
            messagebox.showinfo("还没有源文件", "请先打开或保存一个 MiniC 源文件。", parent=self.root)
            return False
        if self.dirty and not self.save_current():
            return False
        source = self.current_path.resolve()
        try:
            self.toolchain.validate(source)
        except ToolchainError as exc:
            self._show_build_error(str(exc))
            return False

        output_dir = self.toolchain.output_dir_for(source)
        job = BuildJob(self.toolchain, source, output_dir)
        self._build_token += 1
        token = self._build_token
        self._build_job = job
        self.building = True
        self._cancel_requested = False
        self._show_building_ui(source)
        try:
            job.start()
        except Exception as exc:
            self._build_job = None
            self.building = False
            self._set_build_controls(False)
            self._show_build_error(f"无法启动后台构建：{_error_detail(exc)}")
            return False
        self._schedule_build_poll(token, 20)
        return True

    def _schedule_build_poll(self, token: int, delay_ms: int = 25) -> None:
        if self._closing:
            return
        self._build_after_id = self.root.after(delay_ms, lambda: self._poll_build(token))

    def _poll_build(self, token: int) -> None:
        self._build_after_id = None
        job = self._build_job
        if self._closing or job is None or token != self._build_token:
            return
        if not job.done:
            self._schedule_build_poll(token, 25)
            return
        self._finish_build(job)

    def _finish_build(self, job: BuildJob) -> None:
        if self._build_job is not job:
            return
        self._build_job = None
        self.building = False
        self._cancel_requested = False
        self._set_build_controls(False)
        if job.error is not None:
            if isinstance(job.error, ToolchainError):
                message = str(job.error)
            else:
                message = f"构建过程中发生错误：{_error_detail(job.error)}"
            self._show_build_error(message, elapsed_seconds=job.elapsed, title="构建失败")
            return
        if job.result is not None:
            self._show_build_result(job.result, job.elapsed)
        else:
            self._show_build_error(
                "后台构建没有返回结果。", elapsed_seconds=job.elapsed, title="构建失败"
            )

    def cancel_build(self) -> bool:
        if not self.building or self._cancel_requested or self._build_job is None:
            return False
        self._cancel_requested = True
        self.cancel_button.set_enabled(False)
        self.cancel_button.set_text("取消中…")
        self._set_build_badge("正在取消…", COLORS["warning"])
        self.status_var.set("正在取消构建…")
        self._set_status_tone("warning")
        self._build_job.cancel()
        return True

    # =================================================================== close
    def close(self, force: bool = False) -> bool:
        if self.building and not force:
            if not messagebox.askokcancel(
                "正在构建",
                "构建尚未完成。退出 IDE 将取消本次构建，是否继续？",
                parent=self.root,
            ):
                return False
        if not force and not self.confirm_discard():
            return False
        self._closing = True
        self._close_popup_menu()
        self._hide_port_hover()
        if self._build_after_id is not None:
            try:
                self.root.after_cancel(self._build_after_id)
            except tk.TclError:
                pass
            self._build_after_id = None
        if self._build_job is not None:
            self._build_job.cancel()
            self._build_job.join(2.0)
        try:
            self.settings_store.save(self.settings)
        except SettingsError:
            pass
        try:
            self.root.destroy()
        except tk.TclError:
            pass
        return True


def main(argv: list[str] | None = None) -> int:
    enable_high_dpi()
    args = list(sys.argv[1:] if argv is None else argv)
    initial_path = Path(args[0]) if args else None
    root = tk.Tk()
    MainWindow(root, initial_path)
    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
