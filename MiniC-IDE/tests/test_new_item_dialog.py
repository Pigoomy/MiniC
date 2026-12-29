from __future__ import annotations

import shutil
import sys
import tkinter as tk
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
TMP = ROOT / "test-data" / "tmp" / "new_item_dialog_tests"
sys.path.insert(0, str(ROOT / "src"))

from minic_ide.new_item_dialog import NewItemDialog
from minic_ide.theme import configure_theme


class NewItemDialogTests(unittest.TestCase):
    def setUp(self) -> None:
        if TMP.exists():
            shutil.rmtree(TMP)
        TMP.mkdir(parents=True, exist_ok=True)
        self.root = tk.Tk()
        self.root.withdraw()
        configure_theme(self.root)

    def tearDown(self) -> None:
        try:
            self.root.destroy()
        except tk.TclError:
            pass
        shutil.rmtree(TMP, ignore_errors=True)

    def _dialog(self, directory: Path | None = None) -> NewItemDialog:
        dialog = NewItemDialog(self.root, directory or TMP)
        self.root.update()
        return dialog

    def test_file_mode_defaults_and_submit_appends_mc_without_creating_it(self) -> None:
        dialog = self._dialog()
        try:
            self.assertEqual(dialog.mode, "file")
            self.assertEqual(dialog.location_var.get(), str(TMP))
            self.assertEqual(dialog.name_var.get(), "untitled.mc")
            dialog.name_var.set("my_program")
            self.assertTrue(dialog.submit())
        finally:
            if dialog.winfo_exists():
                dialog.destroy()
        self.assertTrue(dialog.saved)
        self.assertEqual(dialog.target_path, TMP / "my_program.mc")
        self.assertFalse(dialog.target_path.exists())  # the main window creates it

    def test_folder_mode_uses_folder_default_and_keeps_name_as_is(self) -> None:
        dialog = self._dialog()
        try:
            dialog._set_mode("folder")
            self.assertEqual(dialog.mode, "folder")
            self.assertTrue(dialog.folder_button.selected)
            self.assertFalse(dialog.file_button.selected)
            self.assertEqual(dialog.name_var.get(), "new_folder")
            self.assertIn("新文件夹", dialog.hint_var.get())
            dialog.name_var.set("modules")
            self.assertTrue(dialog.submit())
        finally:
            if dialog.winfo_exists():
                dialog.destroy()
        self.assertTrue(dialog.saved)
        self.assertEqual(dialog.target_path, TMP / "modules")
        dialog2 = self._dialog()
        try:
            dialog2._set_mode("folder")
            dialog2.name_var.set("nested.v2")
            self.assertTrue(dialog2.submit())
        finally:
            if dialog2.winfo_exists():
                dialog2.destroy()
        self.assertEqual(dialog2.target_path, TMP / "nested.v2")

    def test_switching_mode_updates_only_the_default_name(self) -> None:
        dialog = self._dialog()
        try:
            dialog._set_mode("folder")
            self.assertEqual(dialog.name_var.get(), "new_folder")
            dialog.name_var.set("custom_name")
            dialog._set_mode("file")
            self.assertEqual(dialog.name_var.get(), "custom_name")
            dialog._set_mode("folder")
            self.assertEqual(dialog.name_var.get(), "custom_name")
        finally:
            if dialog.winfo_exists():
                dialog.destroy()

    def test_initial_mode_can_open_directly_as_folder(self) -> None:
        dialog = NewItemDialog(self.root, TMP, initial_mode="folder")
        self.root.update()
        try:
            self.assertEqual(dialog.mode, "folder")
            self.assertTrue(dialog.folder_button.selected)
            self.assertFalse(dialog.file_button.selected)
            self.assertEqual(dialog.name_var.get(), "new_folder")
            self.assertIn("新文件夹", dialog.hint_var.get())
        finally:
            if dialog.winfo_exists():
                dialog.destroy()

    def test_rejects_invalid_names_missing_location_and_existing_target(self) -> None:
        dialog = self._dialog()
        try:
            for bad in ("", "foo/bar", "foo:bar", "..", "name?"):
                with self.subTest(name=bad):
                    dialog.name_var.set(bad)
                    self.assertFalse(dialog.submit())
                    self.assertTrue(dialog.error_var.get())
                    self.assertFalse(dialog.saved)
            dialog.name_var.set("ok.mc")
            dialog.location_var.set(str(TMP / "does-not-exist"))
            self.assertFalse(dialog.submit())
            self.assertIn("新建位置", dialog.error_var.get())

            existing = TMP / "exists.mc"
            existing.write_text("do not overwrite", encoding="utf-8")
            dialog.location_var.set(str(TMP))
            dialog.name_var.set("exists.mc")
            self.assertFalse(dialog.submit())
            self.assertIn("已存在", dialog.error_var.get())
            self.assertEqual(existing.read_text(encoding="utf-8"), "do not overwrite")
            self.assertFalse(dialog.saved)
        finally:
            if dialog.winfo_exists():
                dialog.destroy()

    def test_existing_folder_with_same_name_is_rejected(self) -> None:
        (TMP / "assets").mkdir()
        dialog = self._dialog()
        try:
            dialog._set_mode("folder")
            dialog.name_var.set("assets")
            self.assertFalse(dialog.submit())
            self.assertIn("已存在", dialog.error_var.get())
        finally:
            if dialog.winfo_exists():
                dialog.destroy()

    def test_browse_uses_directory_dialog_and_cancel_does_not_save(self) -> None:
        chosen = TMP / "chosen"
        chosen.mkdir()
        dialog = self._dialog()
        try:
            with patch("minic_ide.new_item_dialog.filedialog.askdirectory", return_value=str(chosen)) as chooser:
                dialog._browse_location()
            chooser.assert_called_once()
            self.assertEqual(dialog.location_var.get(), str(chosen))
            dialog.cancel()
        finally:
            if dialog.winfo_exists():
                dialog.destroy()
        self.assertFalse(dialog.saved)
        self.assertIsNone(dialog.target_path)


if __name__ == "__main__":
    unittest.main()
