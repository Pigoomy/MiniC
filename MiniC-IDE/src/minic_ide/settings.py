"""Persistent user settings for the MiniC IDE."""

from __future__ import annotations

import json
import os
from dataclasses import dataclass
from pathlib import Path

from .toolchain import DEFAULT_MINIC_EXE, DEFAULT_PORTS_FILE, absolute_path


class SettingsError(RuntimeError):
    """A readable settings read/write problem for the UI."""


def default_settings_path() -> Path:
    """Return the per-user settings file path on this platform."""
    if os.name == "nt":
        base = os.environ.get("APPDATA") or os.environ.get("LOCALAPPDATA")
        if base:
            return Path(base) / "MiniC-IDE" / "settings.json"
        return Path.home() / "AppData" / "Roaming" / "MiniC-IDE" / "settings.json"
    base = os.environ.get("XDG_CONFIG_HOME")
    return (Path(base) if base else Path.home() / ".config") / "minic-ide" / "settings.json"


@dataclass(frozen=True)
class AppSettings:
    minic_exe: Path
    ports_file: Path
    project_visible: bool = True
    line_numbers_visible: bool = True
    bottom_visible: bool = True
    tool_tab: str = "output"
    active_left_panel: str = "project"

    @classmethod
    def defaults(cls) -> "AppSettings":
        return cls(
            minic_exe=absolute_path(DEFAULT_MINIC_EXE),
            ports_file=absolute_path(DEFAULT_PORTS_FILE),
        )


class SettingsStore:
    """Load/save one JSON settings file without third-party dependencies."""

    def __init__(self, path: Path | str | None = None) -> None:
        self.path = absolute_path(path) if path is not None else default_settings_path()
        self.last_error: str | None = None

    def load(self) -> AppSettings:
        defaults = AppSettings.defaults()
        self.last_error = None
        try:
            raw_text = self.path.read_text(encoding="utf-8-sig")
        except FileNotFoundError:
            return defaults
        except OSError as exc:
            self.last_error = f"无法读取设置文件：{exc.strerror or exc}"
            return defaults
        try:
            raw = json.loads(raw_text)
        except (json.JSONDecodeError, UnicodeError) as exc:
            self.last_error = f"设置文件不是有效的 JSON，已使用默认值：{exc}"
            return defaults
        if not isinstance(raw, dict):
            self.last_error = "设置文件根节点不是对象，已使用默认值。"
            return defaults

        def pick_path(key: str, fallback: Path) -> Path:
            value = raw.get(key)
            if not isinstance(value, str) or not value.strip():
                return fallback
            candidate = Path(value).expanduser()
            if not candidate.is_absolute():
                candidate = absolute_path(Path.cwd() / candidate)
            else:
                candidate = absolute_path(candidate)
            return candidate

        tool_tab = raw.get("tool_tab", defaults.tool_tab)
        if tool_tab not in {"output", "problems"}:
            tool_tab = defaults.tool_tab
        active_left_panel = raw.get("active_left_panel", defaults.active_left_panel)
        if active_left_panel not in {"project", "outline"}:
            active_left_panel = defaults.active_left_panel
        return AppSettings(
            minic_exe=pick_path("minic_exe", defaults.minic_exe),
            ports_file=pick_path("ports_file", defaults.ports_file),
            project_visible=raw.get("project_visible", True) if isinstance(raw.get("project_visible", True), bool) else True,
            line_numbers_visible=raw.get("line_numbers_visible", True)
            if isinstance(raw.get("line_numbers_visible", True), bool)
            else True,
            bottom_visible=raw.get("bottom_visible", True) if isinstance(raw.get("bottom_visible", True), bool) else True,
            tool_tab=tool_tab,
            active_left_panel=active_left_panel,
        )

    def save(self, settings: AppSettings) -> None:
        payload = {
            "version": 1,
            "minic_exe": str(settings.minic_exe),
            "ports_file": str(settings.ports_file),
            "project_visible": bool(settings.project_visible),
            "line_numbers_visible": bool(settings.line_numbers_visible),
            "bottom_visible": bool(settings.bottom_visible),
            "tool_tab": settings.tool_tab if settings.tool_tab in {"output", "problems"} else "output",
            "active_left_panel": settings.active_left_panel
            if settings.active_left_panel in {"project", "outline"}
            else "project",
        }
        temporary = self.path.with_name(self.path.name + ".tmp")
        try:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            temporary.write_text(
                json.dumps(payload, ensure_ascii=False, indent=2) + "\n",
                encoding="utf-8",
                newline="\n",
            )
            os.replace(temporary, self.path)
        except OSError as exc:
            self.last_error = f"无法保存设置文件：{exc.strerror or exc}"
            try:
                temporary.unlink(missing_ok=True)
            except OSError:
                pass
            raise SettingsError(self.last_error) from exc
