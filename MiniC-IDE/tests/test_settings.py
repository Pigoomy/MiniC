from __future__ import annotations

import json
import shutil
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
INPUTS = ROOT / "test-data" / "inputs"
TMP = ROOT / "test-data" / "tmp"
sys.path.insert(0, str(ROOT / "src"))

from minic_ide.settings import AppSettings, SettingsError, SettingsStore
from minic_ide.toolchain import DEFAULT_MINIC_EXE, DEFAULT_PORTS_FILE


class SettingsTests(unittest.TestCase):
    def setUp(self) -> None:
        self.scratch = TMP / f"settings_{self._testMethodName}"
        if self.scratch.exists():
            shutil.rmtree(self.scratch)
        self.scratch.mkdir(parents=True, exist_ok=True)

    def tearDown(self) -> None:
        shutil.rmtree(self.scratch, ignore_errors=True)

    def test_defaults_point_to_the_workspace_toolchain(self) -> None:
        settings = AppSettings.defaults()
        self.assertEqual(settings.minic_exe, DEFAULT_MINIC_EXE.resolve())
        self.assertEqual(settings.ports_file, DEFAULT_PORTS_FILE.resolve())
        self.assertTrue(settings.project_visible)
        self.assertTrue(settings.line_numbers_visible)
        self.assertTrue(settings.bottom_visible)
        self.assertEqual(settings.tool_tab, "output")

    def test_missing_file_uses_defaults_without_an_error(self) -> None:
        store = SettingsStore(self.scratch / "does-not-exist" / "settings.json")
        self.assertEqual(store.load(), AppSettings.defaults())
        self.assertIsNone(store.last_error)

    def test_save_and_load_roundtrip(self) -> None:
        path = self.scratch / "nested" / "settings.json"
        store = SettingsStore(path)
        saved = AppSettings(
            minic_exe=DEFAULT_MINIC_EXE,
            ports_file=INPUTS / "ports_test_catalog.txt",
            project_visible=False,
            line_numbers_visible=False,
            bottom_visible=True,
            tool_tab="problems",
            active_left_panel="outline",
        )
        store.save(saved)
        raw = path.read_bytes()
        self.assertFalse(raw.startswith(b"\xef\xbb\xbf"))
        payload = json.loads(raw.decode("utf-8"))
        self.assertEqual(payload["version"], 1)
        self.assertEqual(payload["tool_tab"], "problems")
        self.assertEqual(payload["active_left_panel"], "outline")
        self.assertEqual(store.load(), saved)
        self.assertIsNone(store.last_error)

    def test_corrupt_json_falls_back_and_reports_readable_error(self) -> None:
        path = self.scratch / "broken.json"
        path.write_text("{this is not json", encoding="utf-8")
        store = SettingsStore(path)
        self.assertEqual(store.load(), AppSettings.defaults())
        self.assertIsNotNone(store.last_error)
        self.assertIn("JSON", store.last_error)

    def test_invalid_field_types_fall_back_safely(self) -> None:
        path = self.scratch / "partial.json"
        path.write_text(
            json.dumps(
                {
                    "minic_exe": str(DEFAULT_MINIC_EXE),
                    "ports_file": str(DEFAULT_PORTS_FILE),
                    "project_visible": "no",
                    "line_numbers_visible": 1,
                    "tool_tab": "something-else",
                    "active_left_panel": "other-else",
                }
            ),
            encoding="utf-8",
        )
        loaded = SettingsStore(path).load()
        self.assertTrue(loaded.project_visible)
        self.assertTrue(loaded.line_numbers_visible)
        self.assertEqual(loaded.tool_tab, "output")
        self.assertEqual(loaded.active_left_panel, "project")
        self.assertEqual(loaded.minic_exe, DEFAULT_MINIC_EXE.resolve())

    def test_unwritable_target_raises_settings_error(self) -> None:
        # Point the target at an existing directory: parent.mkdir passes but
        # replacing the directory with a file must fail cleanly.
        target = self.scratch / "is-a-directory"
        target.mkdir()
        store = SettingsStore(target)
        with self.assertRaises(SettingsError):
            store.save(AppSettings.defaults())
        self.assertIsNotNone(store.last_error)


if __name__ == "__main__":
    unittest.main()
