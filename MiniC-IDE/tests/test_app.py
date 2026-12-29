from __future__ import annotations

import json
import shutil
import sys
import time
import tkinter as tk
import types
import unittest
from contextlib import contextmanager
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))

from minic_ide.app import MainWindow
from minic_ide.highlighter import SEMANTIC_TAGS, SYNTAX_TAGS
from minic_ide.search import find_matches
from minic_ide.settings import SettingsStore
from minic_ide.settings_dialog import ToolchainSettingsDialog
from minic_ide.toolchain import (
    DEFAULT_MINIC_EXE,
    DEFAULT_PORTS_FILE,
    Toolchain,
)


INPUTS = ROOT / "test-data" / "inputs"
ARTIFACTS = ROOT / "test-data" / "artifacts" / "v0_5_1" / "unittest"
TEST_TMP = ROOT / "test-data" / "tmp"
HIGHLIGHT_SOURCE = INPUTS / "highlight_sample.mc"
VALID_SOURCE = INPUTS / "valid_basic.mc"
INVALID_LEXICAL = INPUTS / "invalid_lexical.mc"


def count_tag_spans(text_widget: tk.Text, tag: str) -> int:
    return len(text_widget.tag_ranges(tag)) // 2


@contextmanager
def fresh_directory(path: Path):
    """A plain project-local directory; Windows tempfile ACLs can be hostile here."""
    if path.exists():
        shutil.rmtree(path)
    path.mkdir(parents=True, exist_ok=True)
    try:
        yield path
    finally:
        shutil.rmtree(path, ignore_errors=True)


class AppTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        TEST_TMP.mkdir(parents=True, exist_ok=True)
        ARTIFACTS.mkdir(parents=True, exist_ok=True)

    def setUp(self) -> None:
        try:
            self.root = tk.Tk()
        except tk.TclError as exc:  # pragma: no cover - only on display-less CI
            self.skipTest(f"需要可用的桌面会话：{exc}")
        self.root.withdraw()
        self.scratch = TEST_TMP / "app_settings"
        self.scratch.mkdir(parents=True, exist_ok=True)
        self.settings_path = self.scratch / f"{self._testMethodName}.json"
        self.settings_path.unlink(missing_ok=True)
        self.app = MainWindow(
            self.root,
            start_maximized=False,
            settings_store=SettingsStore(self.settings_path),
        )
        self.root.update()
        # An unexpected modal dialog should fail a test quickly, never hang it.
        self._error_dialog = patch(
            "minic_ide.app.messagebox.showerror",
            side_effect=AssertionError("unexpected error dialog in test"),
        )
        self._info_dialog = patch(
            "minic_ide.app.messagebox.showinfo",
            side_effect=AssertionError("unexpected info dialog in test"),
        )
        self._error_dialog.start()
        self._info_dialog.start()

    def tearDown(self) -> None:
        self._info_dialog.stop()
        self._error_dialog.stop()
        try:
            if self.app.building:
                self.app.cancel_build()
                self.wait_until(lambda: not self.app.building, timeout=5.0)
        except Exception:
            pass
        try:
            self.root.destroy()
        except tk.TclError:
            pass
        self.settings_path.unlink(missing_ok=True)

    # --------------------------------------------------------------- helpers
    def wait_until(self, predicate, timeout: float = 15.0) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.root.update()
            if predicate():
                return True
            time.sleep(0.01)
        self.root.update()
        return bool(predicate())

    def wait_for_build(self, timeout: float = 15.0) -> None:
        self.assertTrue(self.wait_until(lambda: not self.app.building, timeout), "后台构建未在限定时间内结束")
        self.root.update()

    def _prepare_work_source(self, folder: str, source: Path, new_name: str | None = None) -> tuple[Path, Path]:
        work = ARTIFACTS / folder
        work.mkdir(parents=True, exist_ok=True)
        target = work / (new_name or source.name)
        shutil.copyfile(source, target)
        return work, target

    def _tool_item(self, label: str):
        return next(
            item for item in self.app._tool_menu_items()
            if item is not None and item.label == label
        )

    def _file_item(self, label: str):
        return next(
            item for item in self.app._file_menu_items()
            if item is not None and item.label == label
        )

    # ---------------------------------------------------------- base window
    def test_initial_window_state(self) -> None:
        self.assertEqual(self.root.title(), "未命名 — MiniC IDE")
        self.assertFalse(self.app.dirty)
        self.assertEqual(self.app.cursor_var.get(), "Ln 1, Col 1")
        self.assertEqual(self.app.build_badge.cget("text"), "尚未构建")
        self.assertEqual(self.app.status_var.get(), "就绪")
        self.assertIn("打开一个 .mc 文件", self.app.output.get("1.0", "end-1c"))
        self.assertEqual(self.app.toolchain_status_var.get(), "工具链就绪")
        self.assertEqual(self.app.problems_tree.get_children(), ())
        self.assertTrue(self.app.project_visible)
        self.assertTrue(self.app.line_numbers_visible)
        self.assertTrue(self.app.bottom_visible)
        self.assertEqual(self.app.active_tool_tab, "output")
        self.assertEqual(self.app.build_button.cget("state"), "normal")
        self.assertEqual(self.app.cancel_button.cget("state"), "disabled")
        self.assertTrue(self.app.project_rail_button.selected)
        self.assertEqual(self.app.active_left_panel, "project")
        self.assertFalse(self.app.outline_rail_button.selected)
        self.assertTrue(self._tool_item("项目").is_checked())
        self.assertFalse(self._tool_item("结构").is_checked())
        self.assertTrue(self._tool_item("行号").is_checked())
        self.assertTrue(self._tool_item("输出").is_checked())
        self.assertFalse(self._tool_item("问题").is_checked())

    def test_load_highlight_dirty_and_undo(self) -> None:
        self.assertTrue(self.app.load_file(HIGHLIGHT_SOURCE))
        self.root.update()
        self.assertFalse(self.app.dirty)
        self.assertEqual(self.root.title(), "highlight_sample.mc — MiniC IDE")
        self.assertEqual(self.app.tab_title_var.get(), "highlight_sample.mc")
        self.assertEqual(self.app.tab_dirty_dot.cget("text"), "")
        self.assertIn("highlight_sample.mc", self.app.breadcrumb_var.get())
        for tag in (*SYNTAX_TAGS, *SEMANTIC_TAGS):
            self.assertGreater(count_tag_spans(self.app.editor.text, tag), 0, tag)

        self.app.editor.text.insert("end", "\n// temporary edit")
        self.root.update()
        self.assertTrue(self.app.dirty)
        self.assertEqual(self.root.title(), "highlight_sample.mc * — MiniC IDE")
        self.assertEqual(self.app.tab_dirty_dot.cget("text"), "●")
        self.assertEqual(self.app.status_var.get(), "未保存的更改")

        self.app.editor.undo()
        self.root.update()
        self.assertFalse(self.app.dirty)
        self.assertEqual(self.root.title(), "highlight_sample.mc — MiniC IDE")
        self.assertEqual(self.app.tab_dirty_dot.cget("text"), "")

    def test_line_numbers_current_line_and_tab(self) -> None:
        self.app.editor.set_content("alpha\nbeta\ngamma")
        self.root.update()
        self.assertEqual(self.app.editor.gutter.get("1.0", "end-1c"), "1\n2\n3")
        self.app.editor.text.mark_set("insert", "2.0")
        self.app.editor._on_cursor_moved()
        self.root.update()
        self.assertEqual(self.app.cursor_var.get(), "Ln 2, Col 1")
        self.assertTrue(self.app.editor.text.tag_ranges("current_line"))
        self.assertTrue(self.app.editor.gutter.tag_ranges("current_lineno"))
        self.assertTrue(self.app.editor.text.tag_ranges("current_lineno") == ())
        self.app.editor._insert_tab()
        self.assertEqual(self.app.editor.get_content(), "alpha\n    beta\ngamma")

    def test_save_as_roundtrip_utf8_without_bom_and_save_prompt(self) -> None:
        content = "void main(void)\n{\n    // 中文注释\n}\n"
        self.app.editor.set_content(content)
        self.app._on_editor_changed()
        self.root.update()
        self.assertTrue(self.app.dirty)

        with fresh_directory(TEST_TMP / "save_as_case") as temp:
            target = temp / "含空格 文件.mc"
            self.assertTrue(self.app._write_to(target))
            self.root.update()
            self.assertFalse(self.app.dirty)
            raw = target.read_bytes()
            self.assertFalse(raw.startswith(b"\xef\xbb\xbf"))
            self.assertEqual(raw.decode("utf-8"), content)
            self.assertEqual(self.root.title(), "含空格 文件.mc — MiniC IDE")
            self.assertEqual(self.app.current_path, target.resolve())

            self.app.editor.text.insert("end", "// 修改")
            self.root.update()
            self.assertTrue(self.app.dirty)
            with patch("minic_ide.app.messagebox.askyesnocancel", return_value=None):
                self.assertFalse(self.app.confirm_discard())
            with patch("minic_ide.app.messagebox.askyesnocancel", return_value=False):
                self.assertTrue(self.app.confirm_discard())

    def test_new_file_chooses_location_and_opens_empty_file(self) -> None:
        self.app.load_file(VALID_SOURCE)
        self.root.update()
        with fresh_directory(TEST_TMP / "new_file_case") as temp:
            target = temp / "named_program.mc"
            with patch.object(self.app, "ask_new_item", return_value=("file", target)) as chooser:
                self.assertTrue(self.app.new_file())
            self.root.update()
            chooser.assert_called_once()
            self.assertTrue(target.is_file())
            self.assertEqual(target.read_bytes(), b"")
            self.assertEqual(self.app.current_path, target.resolve())
            self.assertEqual(self.app.editor.get_content(), "")
            self.assertFalse(self.app.dirty)
            self.assertEqual(self.root.title(), "named_program.mc — MiniC IDE")
            self.assertEqual(self.app.status_var.get(), "已新建：named_program.mc")

            # The newly created empty file is really the active editable buffer.
            self.app.editor.text.insert("1.0", "int fresh;")
            self.root.update()
            self.assertTrue(self.app.dirty)
            self.assertTrue(self.app.save_current())
            self.assertEqual(target.read_text(encoding="utf-8"), "int fresh;")

    def test_new_file_cancel_keeps_current_document(self) -> None:
        self.app.load_file(VALID_SOURCE)
        self.root.update()
        before = self.app.editor.get_content()
        with patch.object(self.app, "ask_new_item", return_value=None) as chooser:
            self.assertFalse(self.app.new_file())
        chooser.assert_called_once()
        self.assertEqual(self.app.current_path, VALID_SOURCE.resolve())
        self.assertEqual(self.app.editor.get_content(), before)
        self.assertFalse(self.app.dirty)

    def test_fullscreen_flag_roundtrip(self) -> None:
        self.assertFalse(self.app.fullscreen)
        self.app.toggle_fullscreen()
        self.assertTrue(self.app.fullscreen)
        self.app.exit_fullscreen()
        self.assertFalse(self.app.fullscreen)

    # -------------------------------------------------------- toolbar panels
    def test_toolbar_toggles_panels_and_remembers_state(self) -> None:
        self.assertIn("grid", str(self.app.project_panel.winfo_manager()))
        self.app.toggle_project_panel()
        self.root.update()
        self.assertFalse(self.app.project_visible)
        self.assertEqual(self.app.project_panel.grid_info(), {})
        self.assertFalse(self.app.project_rail_button.selected)
        self.assertFalse(self._tool_item("项目").is_checked())

        self.app.toggle_line_numbers()
        self.root.update()
        self.assertFalse(self.app.line_numbers_visible)
        self.assertEqual(self.app.editor.gutter.grid_info(), {})
        self.assertFalse(self._tool_item("行号").is_checked())

        self.app.toggle_output_panel()
        self.root.update()
        self.assertFalse(self.app.bottom_visible)
        self.assertEqual(self.app.bottom_panel.grid_info(), {})
        self.assertFalse(self._tool_item("输出").is_checked())
        self.assertFalse(self._tool_item("问题").is_checked())

        payload = json.loads(self.settings_path.read_text(encoding="utf-8"))
        self.assertFalse(payload["project_visible"])
        self.assertFalse(payload["line_numbers_visible"])
        self.assertFalse(payload["bottom_visible"])

        # A fresh window using the same settings file must start with the
        # same layout, proving the view state survives a restart.
        root2 = tk.Tk()
        root2.withdraw()
        app2 = MainWindow(root2, start_maximized=False, settings_store=SettingsStore(self.settings_path))
        root2.update()
        try:
            self.assertFalse(app2.project_visible)
            self.assertFalse(app2.line_numbers_visible)
            self.assertFalse(app2.bottom_visible)
            self.assertEqual(app2.project_panel.grid_info(), {})
            self.assertEqual(app2.bottom_panel.grid_info(), {})
            self.assertEqual(app2.editor.gutter.grid_info(), {})
            self.assertFalse(app2.editor._gutter_visible)

            app2.show_tool_window("problems")
            root2.update()
            self.assertTrue(app2.bottom_visible)
            self.assertEqual(app2.active_tool_tab, "problems")
            problems_item = next(i for i in app2._tool_menu_items() if i is not None and i.label == "问题")
            output_item = next(i for i in app2._tool_menu_items() if i is not None and i.label == "输出")
            self.assertTrue(problems_item.is_checked())
            self.assertFalse(output_item.is_checked())

            app2.toggle_project_panel()
            app2.toggle_line_numbers()
            root2.update()
            self.assertTrue(app2.project_visible)
            self.assertTrue(app2.line_numbers_visible)
            self.assertEqual(app2.project_panel.winfo_manager(), "grid")
            self.assertEqual(app2.editor.gutter.winfo_manager(), "grid")
        finally:
            root2.destroy()

    def test_problems_and_output_commands_activate_their_menu_tabs(self) -> None:
        self.assertEqual(self.app.active_tool_tab, "output")
        self.app.toggle_problems_panel()
        self.root.update()
        self.assertTrue(self.app.bottom_visible)
        self.assertEqual(self.app.active_tool_tab, "problems")
        self.assertTrue(self._tool_item("问题").is_checked())
        self.assertFalse(self._tool_item("输出").is_checked())

        self.app.toggle_output_panel()
        self.root.update()
        self.assertEqual(self.app.active_tool_tab, "output")
        self.assertTrue(self._tool_item("输出").is_checked())
        self.assertFalse(self._tool_item("问题").is_checked())

        # Clicking the already active toolbar button closes the tool window.
        self.app.toggle_output_panel()
        self.root.update()
        self.assertFalse(self.app.bottom_visible)
        self.assertFalse(self._tool_item("输出").is_checked())
        self.app.toggle_output_panel()
        self.root.update()
        self.assertTrue(self.app.bottom_visible)
        self.assertEqual(self.app.active_tool_tab, "output")

    # --------------------------------------------------------- real toolchain
    def test_real_build_from_ui_success(self) -> None:
        work = ARTIFACTS / "ui_build"
        work.mkdir(parents=True, exist_ok=True)
        source = work / "valid_basic.mc"
        # Deliberately use CRLF here: a clean file must not be rewritten just
        # because the user pressed Build.
        original_bytes = VALID_SOURCE.read_bytes().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
        source.write_bytes(original_bytes)
        self.app.toolchain = Toolchain(build_root=work)
        self.assertTrue(self.app.load_file(source))
        self.root.update()
        self.assertFalse(self.app.dirty)
        self.assertTrue(self.app.build_current())
        self.assertTrue(self.app.building)
        self.assertEqual(self.app.build_button.cget("state"), "disabled")
        self.assertEqual(self.app.cancel_button.cget("state"), "normal")
        self.wait_for_build()
        self.assertEqual(self.app.build_badge.cget("text"), "构建成功")
        self.assertEqual(self.app.status_var.get(), "构建成功")
        self.assertEqual(self.app.build_button.cget("state"), "normal")
        self.assertEqual(self.app.cancel_button.cget("state"), "disabled")
        self.assertTrue(self._tool_item("输出").is_checked())
        self.assertEqual(self.app.problems_tree.get_children(), ())
        self.assertEqual(self.app.active_tool_tab, "output")

        output_dir = work / "valid_basic"
        self.assertTrue((output_dir / "prgmip32.coe").is_file())
        self.assertTrue((output_dir / "dmem32.coe").is_file())
        output = self.app.output.get("1.0", "end-1c")
        self.assertIn("退出码：0", output)
        self.assertIn("指令映像  prgmip32.coe  163,902 字节", output)
        self.assertIn("数据映像  dmem32.coe  163,902 字节", output)
        self.assertIn("命令行", output)
        self.assertRegex(output, r"耗时：\d+\.\d{2} 秒")
        for bracket in "()（）[]【】":
            self.assertNotIn(bracket, output)
        self.assertEqual(source.read_bytes(), original_bytes)

        with patch("minic_ide.app.open_in_file_manager") as opener:
            self.app.open_output_folder()
        opener.assert_called_once_with(output_dir.resolve())

    def test_build_autosaves_dirty_file_before_compiling(self) -> None:
        work, source = self._prepare_work_source("ui_autosave", VALID_SOURCE)
        self.app.toolchain = Toolchain(build_root=work)
        self.assertTrue(self.app.load_file(source))
        self.app.editor.text.insert("end", "\n// autosave check\n")
        self.root.update()
        self.assertTrue(self.app.dirty)
        self.assertTrue(self.app.build_current())
        self.wait_for_build()
        self.assertFalse(self.app.dirty)
        self.assertEqual(self.app.build_badge.cget("text"), "构建成功")
        self.assertEqual(source.read_text(encoding="utf-8"), self.app.editor.get_content())

    def test_real_build_from_ui_failure_builds_problem_list(self) -> None:
        work, source = self._prepare_work_source("ui_failure", INVALID_LEXICAL)
        self.app.toolchain = Toolchain(build_root=work)
        self.assertTrue(self.app.load_file(source))
        self.root.update()
        self.assertTrue(self.app.build_current())
        self.wait_for_build()
        self.assertEqual(self.app.build_badge.cget("text"), "构建失败")
        self.assertEqual(self.app.status_var.get(), "构建失败，退出码 1")
        self.assertEqual(self.app.active_tool_tab, "problems")
        output = self.app.output.get("1.0", "end-1c")
        self.assertIn("退出码：1", output)
        self.assertIn("lexical error", output)
        self.assertIn("leading-zero/octal literals", output)
        self.assertIn("未生成", output)
        self.assertLess(output.index("leading-zero/octal literals"), output.index("命令行"))
        for bracket in "()（）[]【】":
            self.assertNotIn(bracket, output)
        self.assertFalse((work / "invalid_lexical" / "prgmip32.coe").exists())
        self.assertFalse((work / "invalid_lexical" / "dmem32.coe").exists())

        rows = self.app.problems_tree.get_children()
        self.assertEqual(len(rows), 2)
        values = self.app.problems_tree.item(rows[0], "values")
        self.assertEqual(values[0], "错误")
        self.assertIn("词法", values[1])
        self.assertIn("leading-zero/octal literals", values[1])
        self.assertTrue(values[2].endswith("invalid_lexical.mc:4:13"))
        second = self.app.problems_tree.item(rows[1], "values")
        self.assertIn("语法", second[1])
        self.assertIn("2", self.app.problems_tab_button.cget("text"))
        self.assertEqual(self.app.problem_summary_var.get(), "错误 2  警告 0")
        self.assertEqual(self.app.open_output_button.cget("state"), "normal")

    def test_missing_toolchain_is_shown_in_ui(self) -> None:
        with fresh_directory(TEST_TMP / "missing_toolchain_case") as temp:
            source = temp / "valid_basic.mc"
            shutil.copyfile(VALID_SOURCE, source)
            self.app.toolchain = Toolchain(minic_exe=Path(temp) / "missing.exe")
            self.assertTrue(self.app.load_file(source))
            self.assertFalse(self.app.build_current())
            self.root.update()
            self.assertFalse(self.app.building)
            self.assertEqual(self.app.build_badge.cget("text"), "构建未启动")
            self.assertIn("找不到 MiniC 编译器", self.app.output.get("1.0", "end-1c"))
            self.assertEqual(self.app.active_tool_tab, "output")
            self.assertEqual(self.app.open_output_button.cget("state"), "disabled")
            self.assertEqual(self.app.build_button.cget("state"), "normal")

    # ------------------------------------------- async / cancel / duplicate
    def test_background_build_is_responsive_ignores_duplicates_and_cancels(self) -> None:
        work, source = self._prepare_work_source("ui_cancel", VALID_SOURCE)
        self.app.toolchain = Toolchain(build_root=work)
        self.assertTrue(self.app.load_file(source))
        self.root.update()
        slow_code = "import time; print('fake build started', flush=True); time.sleep(30)"
        slow_command = [sys.executable, "-c", slow_code]
        with patch("minic_ide.toolchain.build_command", return_value=slow_command):
            self.assertTrue(self.app.build_current())
            job = self.app._build_job
            token = self.app._build_token
            self.assertIsNotNone(job)
            self.assertTrue(self.app.building)
            self.assertEqual(self.app.build_badge.cget("text"), "正在构建…")
            self.assertEqual(self.app.build_button.cget("state"), "disabled")
            self.assertEqual(self.app.cancel_button.cget("state"), "normal")
            self.assertFalse(self._tool_item("工具链设置…").is_enabled())

            # Duplicate clicks/F5 invocations are rejected while one build runs.
            self.assertFalse(self.app.build_current())
            self.assertIs(self.app._build_job, job)
            self.assertEqual(self.app._build_token, token)

            # The Tk event loop keeps running while the child process works.
            responsive = tk.BooleanVar(value=False)
            self.root.after(10, lambda: responsive.set(True))
            self.assertTrue(self.wait_until(responsive.get, timeout=2.0))
            self.assertTrue(self.app.building)
            self.assertTrue(self.wait_until(lambda: job._process is not None, timeout=3.0))

            self.assertTrue(self.app.cancel_build())
            self.assertFalse(self.app.cancel_build())
            self.assertEqual(self.app.build_badge.cget("text"), "正在取消…")
            self.wait_for_build()
            self.assertFalse(self.app.building)
            self.assertTrue(job.result is not None and job.result.cancelled)
            self.assertEqual(self.app.build_badge.cget("text"), "已取消")
            self.assertEqual(self.app.status_var.get(), "已取消构建")
            self.assertIn("构建已取消", self.app.output.get("1.0", "end-1c"))
            self.assertEqual(self.app.build_button.cget("state"), "normal")
            self.assertEqual(self.app.cancel_button.cget("state"), "disabled")
            self.assertTrue(self._tool_item("工具链设置…").is_enabled())
            self.assertFalse((work / "valid_basic" / "prgmip32.coe").exists())
            self.assertFalse((work / "valid_basic" / "dmem32.coe").exists())

        # After cancellation the same window can start a fresh real build.
        self.app.toolchain = Toolchain(build_root=work)
        self.assertTrue(self.app.build_current())
        self.wait_for_build()
        self.assertEqual(self.app.build_badge.cget("text"), "构建成功")
        self.assertTrue((work / "valid_basic" / "prgmip32.coe").is_file())

    # ---------------------------------------------------- settings + dialog
    def test_toolchain_settings_dialog_validates_and_persists(self) -> None:
        self.assertFalse(self.settings_path.exists())
        dialog = ToolchainSettingsDialog(
            self.root,
            self.app.toolchain.minic_exe,
            self.app.toolchain.ports_file,
            self.app.apply_toolchain_config,
        )
        self.root.update()
        try:
            dialog.exe_var.set(str(TEST_TMP / "missing" / "minic.exe"))
            dialog.ports_var.set(str(DEFAULT_PORTS_FILE))
            self.assertFalse(dialog.submit())
            self.assertIn("找不到 MiniC 编译器", dialog.error_var.get())
            self.assertFalse(dialog.saved)
            self.assertFalse(self.settings_path.exists())

            dialog.exe_var.set(str(DEFAULT_MINIC_EXE))
            dialog.ports_var.set(str(INPUTS / "ports_test_catalog.txt"))
            self.assertTrue(dialog.submit())
        finally:
            if dialog.winfo_exists():
                dialog.destroy()
        self.assertTrue(dialog.saved)
        self.assertEqual(self.app.toolchain.ports_file, (INPUTS / "ports_test_catalog.txt").resolve())
        self.assertEqual(self.app.highlighter.port_names, frozenset({"LED_LOW", "_SPACE_PORT"}))
        self.assertEqual(set(self.app._port_by_name), {"LED_LOW", "_SPACE_PORT"})
        self.assertEqual(self.app._port_by_name["_SPACE_PORT"].address, 0xFFFFFC00)
        self.assertEqual(self.app.status_var.get(), "工具链设置已保存")
        self.assertEqual(self.app.toolchain_status_var.get(), "工具链就绪")

        payload = json.loads(self.settings_path.read_text(encoding="utf-8"))
        self.assertEqual(Path(payload["ports_file"]), (INPUTS / "ports_test_catalog.txt").resolve())
        self.assertEqual(Path(payload["minic_exe"]), DEFAULT_MINIC_EXE.resolve())

        # The persisted config is loaded by the next window.
        root2 = tk.Tk()
        root2.withdraw()
        app2 = MainWindow(root2, start_maximized=False, settings_store=SettingsStore(self.settings_path))
        root2.update()
        try:
            self.assertEqual(app2.toolchain.ports_file, (INPUTS / "ports_test_catalog.txt").resolve())
            self.assertEqual(app2.highlighter.port_names, frozenset({"LED_LOW", "_SPACE_PORT"}))
            self.assertEqual(set(app2._port_by_name), {"LED_LOW", "_SPACE_PORT"})
        finally:
            root2.destroy()

    def test_invalid_toolchain_config_keeps_previous_settings(self) -> None:
        original = self.app.toolchain
        result = self.app.apply_toolchain_config(str(TEST_TMP / "nope" / "minic.exe"), str(DEFAULT_PORTS_FILE))
        self.assertIsNotNone(result)
        self.assertIn("找不到 MiniC 编译器", result)
        self.assertIs(self.app.toolchain, original)
        result = self.app.apply_toolchain_config(str(DEFAULT_MINIC_EXE), str(TEST_TMP / "nope" / "ports.txt"))
        self.assertIsNotNone(result)
        self.assertIn("找不到端口目录文件", result)
        self.assertIs(self.app.toolchain, original)
        self.assertFalse(self.settings_path.exists())

    # ---------------------------------------------------- problems / navigation
    def test_problem_rows_jump_to_exact_position_and_open_other_file(self) -> None:
        work, source = self._prepare_work_source("ui_problem_jump", INVALID_LEXICAL)
        self.app.toolchain = Toolchain(build_root=work)
        self.assertTrue(self.app.load_file(source))
        self.root.update()
        self.assertTrue(self.app.build_current())
        self.wait_for_build()
        rows = self.app.problems_tree.get_children()
        self.assertEqual(len(rows), 2)

        # Simulate the double-click handler on the first row.  identify_row is
        # patched because a withdrawn test window has no pixel coordinates.
        with patch.object(self.app.problems_tree, "identify_row", return_value=rows[0]):
            event = types.SimpleNamespace(y=12)
            result = self.app._on_problem_double_click(event)
        self.assertEqual(result, "break")
        self.assertEqual(tuple(self.app.problems_tree.selection()), (rows[0],))
        self.assertEqual(self.app.editor.text.index("insert"), "4.12")
        self.assertEqual(self.app.cursor_var.get(), "Ln 4, Col 13")
        self.assertTrue(self.app.editor.text.tag_ranges("problem_line"))
        self.assertTrue(self.app.editor.text.tag_ranges("current_line"))
        self.assertTrue(self.app.editor.gutter.tag_ranges("problem_lineno"))
        self.assertIn("已定位：invalid_lexical.mc 第 4 行，第 13 列", self.app.status_var.get())

        # Problems persist while another file is open.  Jumping to a problem in
        # the previous source opens it automatically and then places the caret.
        self.assertTrue(self.app.load_file(VALID_SOURCE))
        self.root.update()
        self.assertEqual(len(self.app.problems_tree.get_children()), 2)
        self.assertEqual(self.app.current_path, VALID_SOURCE.resolve())
        self.assertTrue(self.app.jump_to_problem(rows[1]))
        self.assertEqual(self.app.current_path, source.resolve())
        self.assertEqual(self.app.editor.text.index("insert"), "4.12")
        self.assertTrue(self.app.editor.text.tag_ranges("problem_line"))
        self.assertIn("invalid_lexical.mc", self.app.tab_title_var.get())

    def test_problem_jump_clamps_location_and_reports_missing_file(self) -> None:
        from minic_ide.diagnostics import Problem

        with fresh_directory(TEST_TMP / "clamp_case") as temp:
            target = temp / "tiny.mc"
            target.write_text("int x;", encoding="utf-8")
            self.app.current_path = target.resolve()
            self.app.editor.set_content("int x;")
            self.app.saved_text = self.app.editor.get_content()
            problem = Problem(
                file=target.resolve(),
                line=999,
                column=50,
                severity="error",
                category="编译器",
                code="",
                message="past EOF",
                raw="synthetic",
            )
            self.app._populate_problems([problem])
            self.assertTrue(self.app.jump_to_problem("problem-0"))
            self.assertEqual(self.app.editor.text.index("insert").split(".")[0], "1")
            self.assertLessEqual(int(self.app.editor.text.index("insert").split(".")[1]), 6)

        missing = Problem(
            file=TEST_TMP / "no_such_problem_file.mc",
            line=1,
            column=1,
            severity="error",
            category="编译器",
            code="",
            message="gone",
            raw="synthetic",
        )
        self.app._populate_problems([missing])
        with patch("minic_ide.app.messagebox.showerror") as error_dialog:
            self.assertFalse(self.app.jump_to_problem("problem-0"))
        error_dialog.assert_called_once()
        self.assertFalse(self.app.jump_to_problem("problem-999"))

    # ------------------------------------------------ V0.5 editor workbench
    def test_semantic_highlighting_outline_and_folding_work_together(self) -> None:
        self.assertTrue(self.app.load_file(HIGHLIGHT_SOURCE))
        self.root.update()
        text = self.app.editor.text
        self.assertEqual(count_tag_spans(text, "function"), 1)
        self.assertEqual(count_tag_spans(text, "global_var"), 8)
        self.assertEqual(
            [(r.kind, r.start_line, r.end_line) for r in self.app.editor.fold_regions()],
            [
                ("comment", 1, 4),
                ("function", 8, 24),
                ("block", 14, 17),
                ("block", 18, 20),
            ],
        )
        markers = self.app.editor.fold_gutter.get("1.0", "end-1c").split("\n")
        self.assertEqual(markers[0], "▾")
        self.assertEqual(markers[7], "▾")
        self.assertTrue(self.app.editor.toggle_fold_at_line(8))
        self.root.update()
        self.assertTrue(self.app.editor.is_line_folded(8))
        self.assertTrue(self.app.editor.text.tag_ranges("fold_hidden"))
        self.assertTrue(self.app.editor.gutter.tag_ranges("fold_hidden"))

        tree = self.app.outline_panel.tree
        self.assertEqual(tree.get_children(""), ("functions", "globals"))
        function_rows = tree.get_children("functions")
        self.assertEqual(len(function_rows), 1)
        self.assertEqual(tree.item(function_rows[0], "text"), "void main(void)")
        self.assertEqual(tuple(tree.item(function_rows[0], "values")), ("8",))
        global_rows = tree.get_children("globals")
        self.assertEqual(
            [tree.item(iid, "text") for iid in global_rows],
            ["int total", "short samples[4]"],
        )
        self.assertEqual(
            [tuple(tree.item(iid, "values")) for iid in global_rows],
            [("5",), ("6",)],
        )
        self.assertEqual(self.app.outline_panel.activate_iid(function_rows[0]), "break")
        self.root.update()
        self.assertEqual(self.app.editor.text.index("insert"), "8.5")
        self.assertIn("已跳转到结构", self.app.status_var.get())
        # A jump inside the collapsed function unfolds it before placing the caret.
        self.app.editor.reveal_location(16, 7)
        self.root.update()
        self.assertFalse(self.app.editor.is_line_folded(8))
        self.assertEqual(self.app.editor.text.index("insert"), "16.6")

    def test_outline_tool_window_can_replace_project_pane_and_remembers_choice(self) -> None:
        self.app.toggle_outline_panel()
        self.root.update()
        self.assertTrue(self.app.project_visible)
        self.assertEqual(self.app.active_left_panel, "outline")
        self.assertEqual(self.app.outline_panel.winfo_manager(), "grid")
        self.assertEqual(self.app.project_panel.grid_info(), {})
        self.assertTrue(self.app.outline_rail_button.selected)
        self.assertFalse(self.app.project_rail_button.selected)
        self.assertTrue(self._tool_item("结构").is_checked())
        self.assertFalse(self._tool_item("项目").is_checked())
        payload = json.loads(self.settings_path.read_text(encoding="utf-8"))
        self.assertEqual(payload["active_left_panel"], "outline")

        self.app.toggle_outline_panel()
        self.root.update()
        self.assertFalse(self.app.project_visible)
        self.assertEqual(self.app.outline_panel.grid_info(), {})
        self.assertFalse(self.app.outline_rail_button.selected)
        self.assertFalse(self._tool_item("结构").is_checked())

        self.app.toggle_project_panel()
        self.root.update()
        self.assertTrue(self.app.project_visible)
        self.assertEqual(self.app.active_left_panel, "project")
        self.assertEqual(self.app.project_panel.winfo_manager(), "grid")
        self.assertEqual(self.app.outline_panel.grid_info(), {})
        self.assertTrue(self.app.project_rail_button.selected)
        self.assertTrue(self._tool_item("项目").is_checked())

        root2 = tk.Tk()
        root2.withdraw()
        app2 = MainWindow(
            root2,
            start_maximized=False,
            settings_store=SettingsStore(self.settings_path),
        )
        root2.update()
        try:
            self.assertEqual(app2.active_left_panel, "project")
            self.assertEqual(app2.file_menu_button.cget("text"), "文件")
            self.assertEqual(app2.tools_menu_button.cget("text"), "工具")
        finally:
            root2.destroy()

    def test_outline_folds_and_semantic_tags_refresh_after_typing(self) -> None:
        self.assertTrue(self.app.load_file(VALID_SOURCE))
        self.root.update()
        self.assertEqual(
            [self.app.outline_panel.tree.item(i, "text") for i in self.app.outline_panel.tree.get_children("functions")],
            ["void main(void)"],
        )
        self.app.editor.text.insert(
            "end-1c",
            "\nint beta;\nvoid helper(int n)\n{\n    beta = n;\n}\n",
        )
        self.root.update()
        self.assertTrue(
            self.wait_until(
                lambda: any(
                    "helper" in self.app.outline_panel.tree.item(i, "text")
                    for i in self.app.outline_panel.tree.get_children("functions")
                ),
                timeout=2.0,
            )
        )
        tree = self.app.outline_panel.tree
        self.assertEqual(
            [tree.item(i, "text") for i in tree.get_children("functions")],
            ["void main(void)", "void helper(int n)"],
        )
        self.assertIn("int beta", [tree.item(i, "text") for i in tree.get_children("globals")])
        self.assertTrue(
            any(region.kind == "function" and region.name == "helper" for region in self.app.editor.fold_regions())
        )
        self.assertGreater(count_tag_spans(self.app.editor.text, "function"), 0)
        self.assertGreater(count_tag_spans(self.app.editor.text, "global_var"), 0)

    def test_find_and_replace_bar_integration_and_cleanup_on_file_switch(self) -> None:
        self.assertTrue(self.root.bind("<Control-f>"))
        self.assertTrue(self.root.bind("<Control-h>"))
        self.assertTrue(self.root.bind("<Alt-7>"))
        self.assertTrue(self.app.load_file(HIGHLIGHT_SOURCE))
        self.root.update()
        original = self.app.editor.get_content()
        matches = find_matches(original, "total")
        self.assertGreater(len(matches), 1)

        self.app.open_find()
        self.root.update()
        bar = self.app.find_bar
        self.assertTrue(bar.visible)
        self.assertFalse(bar.replace_shown)
        bar.query_var.set("total")
        self.root.update()
        self.assertEqual(len(bar._matches), len(matches))
        self.assertEqual(bar.count_var.get(), f"1 / {len(matches)}")
        self.assertEqual(self.app.editor.text.get("sel.first", "sel.last"), "total")

        self.app.open_replace()
        self.root.update()
        self.assertTrue(bar.replace_shown)
        bar.replace_var.set("counter")
        replaced = bar.replace_all()
        self.root.update()
        self.assertEqual(replaced, len(matches))
        self.assertNotIn("total", self.app.editor.get_content())
        self.assertIn("counter", self.app.editor.get_content())
        self.assertTrue(self.app.dirty)
        self.assertEqual(bar.count_var.get(), "无结果")

        bar.close()
        self.root.update()
        self.assertFalse(bar.visible)
        self.app.open_find()
        self.root.update()
        self.assertTrue(bar.visible)
        self.assertTrue(self.app.load_file(VALID_SOURCE))
        self.root.update()
        self.assertFalse(bar.visible)
        self.assertEqual(self.app.editor.text.tag_ranges("search_match"), ())
        self.assertEqual(self.app.editor.text.tag_ranges("search_current"), ())

    def test_port_catalogue_hover_details_for_named_numeric_and_unknown_ports(self) -> None:
        self.assertTrue(self.app.load_file(HIGHLIGHT_SOURCE))
        self.root.update()
        text = self.app.editor.get_content()
        offset = text.index("$LED_LOW")
        details = self.app._port_hover_details(offset)
        self.assertIsNotNone(details)
        info, address, raw = details
        self.assertEqual(info.name, "LED_LOW")
        self.assertEqual(info.address, 0xFFFFFC60)
        self.assertEqual(info.width, 16)
        self.assertEqual(info.access_label, "读写")
        self.assertIsNone(address)
        self.assertEqual(raw, "$LED_LOW")
        self.assertIsNone(self.app._port_hover_details(0))

        self.app.editor.set_content("void main(void)\n{\n    int v;\n    v = $0xfffffc60;\n}\n")
        self.app.highlighter.apply_highlight()
        self.root.update()
        offset = self.app.editor.get_content().index("$0xfffffc60")
        info, address, raw = self.app._port_hover_details(offset)
        self.assertEqual(info.name, "LED_LOW")
        self.assertEqual(address, 0xFFFFFC60)
        self.assertEqual(raw, "$0xfffffc60")

        self.app.editor.set_content("void main(void)\n{\n    int v;\n    v = $0xdeadbeef;\n}\n")
        self.app.highlighter.apply_highlight()
        self.root.update()
        offset = self.app.editor.get_content().index("$0xdeadbeef")
        info, address, _raw = self.app._port_hover_details(offset)
        self.assertIsNone(info)
        self.assertEqual(address, 0xDEADBEEF)

        led_info = self.app._port_by_name["LED_LOW"]
        self.app._pending_hover = (120, 120, led_info, None, "$LED_LOW")
        self.app._show_port_hover()
        self.root.update()
        tip = self.app._hover_tip
        self.assertIsNotNone(tip)

        def labels(widget):
            values = []
            if isinstance(widget, tk.Label):
                values.append(widget.cget("text"))
            for child in widget.winfo_children():
                values.extend(labels(child))
            return values

        values = labels(tip)
        for expected in ("LED_LOW", "$LED_LOW  ·  MMIO 端口", "地址", "0xFFFFFC60", "位宽", "16 位", "访问", "读写"):
            self.assertIn(expected, values)
        self.app._hide_port_hover()
        self.assertIsNone(self.app._hover_tip)
        self.assertIsNone(self.app._pending_hover)

    def test_top_menu_bar_groups_file_and_tool_commands_and_shows_checks(self) -> None:
        self.assertEqual(self.app.file_menu_button.cget("text"), "文件")
        self.assertEqual(self.app.tools_menu_button.cget("text"), "工具")
        # The old standalone buttons are intentionally gone: the header should
        # stay as clean as the reference menu bar screenshot.
        for removed in (
            "new_button", "open_button", "save_button", "save_as_button",
            "project_button", "outline_button", "gutter_button",
            "problems_button", "output_button", "settings_button",
        ):
            self.assertFalse(hasattr(self.app, removed), removed)

        file_labels = [item.label for item in self.app._file_menu_items() if item is not None]
        self.assertEqual(
            file_labels,
            ["新建文件…", "新建文件夹…", "打开…", "保存", "另存为…", "退出"],
        )
        tool_labels = [item.label for item in self.app._tool_menu_items() if item is not None]
        self.assertEqual(
            tool_labels,
            ["项目", "结构", "行号", "问题", "输出", "查找…", "替换…", "工具链设置…"],
        )
        self.assertTrue(self._tool_item("项目").is_checked())
        self.assertTrue(self._tool_item("行号").is_checked())
        self.assertTrue(self._tool_item("输出").is_checked())
        with patch.object(self.app, "ask_new_item", return_value=None) as asked:
            self.assertFalse(self.app.new_file("folder"))
        asked.assert_called_once_with("folder")

        # Clicking the top menu opens a real dropdown and highlights its top button.
        self.app.file_menu_button.invoke()
        self.root.update()
        menu = self.app._popup_menu
        self.assertIsNotNone(menu)
        self.assertFalse(menu._closed)
        self.assertTrue(self.app.file_menu_button.selected)
        self.assertFalse(self.app.tools_menu_button.selected)
        self.assertEqual(
            [item.label for item in menu.items if item is not None],
            file_labels,
        )
        menu.close(restore_focus=False)
        self.root.update()
        self.assertIsNone(self.app._popup_menu)
        self.assertFalse(self.app.file_menu_button.selected)

        # Choosing a checked tool entry runs the real toggle and closes the menu.
        self.app.tools_menu_button.invoke()
        self.root.update()
        menu = self.app._popup_menu
        self.assertIsNotNone(menu)
        line_item = next(item for item in menu.items if item is not None and item.label == "行号")
        self.assertTrue(line_item.is_checked())
        self.assertEqual(menu._activate(line_item), "break")
        self.root.update()
        self.assertFalse(self.app.line_numbers_visible)
        self.assertIsNone(self.app._popup_menu)
        self.assertFalse(self.app.tools_menu_button.selected)
        self.assertFalse(self._tool_item("行号").is_checked())
        self.app.toggle_line_numbers()

    def test_new_folder_keeps_dirty_document_and_file_mode_respects_unsaved_prompt(self) -> None:
        self.assertTrue(self.app.load_file(VALID_SOURCE))
        self.app.editor.text.insert("end", "\n// unsaved while creating folder\n")
        self.root.update()
        original = self.app.editor.get_content()
        self.assertTrue(self.app.dirty)
        with fresh_directory(TEST_TMP / "new_folder_flow") as temp:
            target = temp / "modules"
            with patch.object(self.app, "ask_new_item", return_value=("folder", target)):
                self.assertTrue(self.app.new_file())
            self.root.update()
            self.assertTrue(target.is_dir())
            self.assertEqual(self.app.current_path, VALID_SOURCE.resolve())
            self.assertEqual(self.app.editor.get_content(), original)
            self.assertTrue(self.app.dirty)
            self.assertEqual(self.app.status_var.get(), "已新建文件夹：modules")
            self.assertEqual(self.app.active_left_panel, "project")
            self.assertTrue(self.app.project_visible)

        target = TEST_TMP / "must_not_be_created_after_cancel.mc"
        target.unlink(missing_ok=True)
        try:
            with patch.object(self.app, "ask_new_item", return_value=("file", target)), patch(
                "minic_ide.app.messagebox.askyesnocancel", return_value=None
            ):
                self.assertFalse(self.app.new_file())
            self.assertFalse(target.exists())
            self.assertEqual(self.app.current_path, VALID_SOURCE.resolve())
            self.assertEqual(self.app.editor.get_content(), original)
            self.assertTrue(self.app.dirty)
        finally:
            target.unlink(missing_ok=True)


if __name__ == "__main__":
    unittest.main()
