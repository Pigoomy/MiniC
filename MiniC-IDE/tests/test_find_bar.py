from __future__ import annotations

import sys
import tkinter as tk
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))

from minic_ide.editor import CodeEditor
from minic_ide.find_bar import FindReplaceBar
from minic_ide.search import find_matches
from minic_ide.theme import configure_theme


class FindReplaceBarTests(unittest.TestCase):
    def setUp(self) -> None:
        self.root = tk.Tk()
        self.root.withdraw()
        configure_theme(self.root)
        self.container = tk.Frame(self.root)
        self.container.pack(fill="both", expand=True)
        self.container.columnconfigure(0, weight=1)
        self.container.rowconfigure(3, weight=1)
        self.editor = CodeEditor(self.container)
        self.editor.grid(row=3, column=0, sticky="nsew")
        self.bar = FindReplaceBar(self.container, self.editor)
        self.bar.grid(row=2, column=0, sticky="ew")
        self.bar.grid_remove()
        self.root.update()

    def tearDown(self) -> None:
        try:
            self.root.destroy()
        except tk.TclError:
            pass

    def _open(self, query: str, *, replace: bool = False) -> None:
        self.bar.show(show_replace=replace)
        self.bar.query_var.set(query)
        self.root.update()

    def test_find_highlights_all_matches_and_selects_first_from_cursor(self) -> None:
        text = "int total;\ntotal = total + 1;\n"
        self.editor.set_content(text)
        self.editor.text.mark_set("insert", "1.0")
        self._open("total")
        matches = find_matches(text, "total")
        self.assertEqual(len(matches), 3)
        self.assertEqual(len(self.bar._matches), 3)
        self.assertEqual(self.bar._current, 0)
        self.assertEqual(self.bar.count_var.get(), "1 / 3")
        self.assertEqual(self.editor.text.get("sel.first", "sel.last"), "total")
        self.assertTrue(self.editor.text.tag_ranges("search_match"))
        self.assertTrue(self.editor.text.tag_ranges("search_current"))

    def test_next_and_previous_wrap_around(self) -> None:
        text = "a x a x a"
        self.editor.set_content(text)
        self.editor.text.mark_set("insert", "1.0")
        self._open("a")
        self.assertEqual(self.bar._current, 0)
        self.assertTrue(self.bar.next_match())
        self.assertEqual(self.bar._current, 1)
        self.assertEqual(self.bar.count_var.get(), "2 / 3")
        self.assertTrue(self.bar.next_match())
        self.assertEqual(self.bar.count_var.get(), "3 / 3")
        self.assertTrue(self.bar.next_match())
        self.assertEqual(self.bar.count_var.get(), "1 / 3")
        self.assertTrue(self.bar.previous_match())
        self.assertEqual(self.bar.count_var.get(), "3 / 3")

    def test_show_seeds_query_from_single_line_selection_and_keeps_that_match_first(self) -> None:
        self.editor.set_content("total = 1;\ntotal = total + 1;\n")
        self.editor.text.tag_add("sel", "2.0", "2.5")
        self.editor.text.mark_set("insert", "2.5")
        self.bar.show(show_replace=False)
        self.root.update()
        self.assertEqual(self.bar.query_var.get(), "total")
        self.assertEqual(self.bar.count_var.get(), "2 / 3")
        self.assertEqual(self.bar._matches[self.bar._current][0], 11)
        self.assertEqual(self.editor.text.get("sel.first", "sel.last"), "total")

    def test_options_toggle_and_zero_results(self) -> None:
        text = "Total total total_x"
        self.editor.set_content(text)
        self._open("total")
        self.assertEqual(len(self.bar._matches), 3)
        self.bar.toggle_case_sensitive()
        self.root.update()
        self.assertTrue(self.bar.case_button.selected)
        self.assertEqual(len(self.bar._matches), 2)
        self.bar.toggle_whole_word()
        self.root.update()
        self.assertTrue(self.bar.word_button.selected)
        self.assertEqual(len(self.bar._matches), 1)
        self.assertEqual(self.bar.count_var.get(), "1 / 1")
        self.bar.query_var.set("does-not-exist")
        self.root.update()
        self.assertEqual(self.bar.count_var.get(), "无结果")
        self.assertEqual(self.editor.text.tag_ranges("search_match"), ())
        self.assertFalse(self.bar.next_match())

    def test_replace_current_replaces_selected_match_and_advances(self) -> None:
        text = "int total;\ntotal = total + 1;\n"
        self.editor.set_content(text)
        self.editor.text.mark_set("insert", "1.0")
        self._open("total", replace=True)
        self.assertTrue(self.bar.replace_shown)
        self.bar.replace_var.set("counter")
        self.assertTrue(self.bar.replace_current())
        self.root.update()
        self.assertEqual(self.editor.get_content(), "int counter;\ntotal = total + 1;\n")
        self.assertEqual(self.bar.count_var.get(), "1 / 2")
        self.assertEqual(self.editor.text.get("sel.first", "sel.last"), "total")
        self.assertEqual(len(find_matches(self.editor.get_content(), "total")), 2)
        self.assertTrue(self.bar.replace_current())
        self.root.update()
        self.assertEqual(self.editor.get_content(), "int counter;\ncounter = total + 1;\n")
        self.assertEqual(self.bar.count_var.get(), "1 / 1")

    def test_replace_all_updates_whole_document(self) -> None:
        self.editor.set_content("total = total + total;\n")
        self._open("total", replace=True)
        self.bar.replace_var.set("sum")
        self.assertEqual(self.bar.replace_all(), 3)
        self.root.update()
        self.assertEqual(self.editor.get_content(), "sum = sum + sum;\n")
        self.assertEqual(self.bar.count_var.get(), "无结果")
        self.assertEqual(self.editor.text.tag_ranges("search_match"), ())
        # Replace All is one undo step (not a separate delete and insert).
        self.editor.undo()
        self.root.update()
        self.assertEqual(self.editor.get_content(), "total = total + total;\n")

    def test_close_removes_highlights_and_hides_bar(self) -> None:
        self.editor.set_content("x x")
        self._open("x")
        self.assertTrue(self.bar.visible)
        self.bar.close(focus_editor=True)
        self.root.update()
        self.assertFalse(self.bar.visible)
        self.assertEqual(self.bar.grid_info(), {})
        self.assertEqual(self.editor.text.tag_ranges("search_match"), ())
        self.assertEqual(self.editor.text.tag_ranges("search_current"), ())

    def test_show_replace_false_hides_replace_row_again(self) -> None:
        self.bar.show(show_replace=True)
        self.root.update()
        self.assertTrue(self.bar.replace_shown)
        self.assertTrue(self.bar.replace_row.grid_info())
        self.bar.close(focus_editor=False)
        self.bar.show(show_replace=False)
        self.root.update()
        self.assertFalse(self.bar.replace_shown)
        self.assertEqual(self.bar.replace_row.grid_info(), {})

    def test_match_inside_folded_function_unfolds_when_selected(self) -> None:
        from minic_ide.analysis import analyze_mini_c

        sample = (ROOT / "test-data" / "inputs" / "highlight_sample.mc").read_text(encoding="utf-8")
        self.editor.set_content(sample)
        self.editor.set_fold_regions(analyze_mini_c(sample).folds)
        self.editor.toggle_fold_at_line(8)
        self.root.update()
        self.assertTrue(self.editor.is_line_folded(8))
        self._open("samples[0]")
        self.root.update()
        self.assertFalse(self.editor.is_line_folded(8))
        self.assertEqual(self.editor.text.get("sel.first", "sel.last"), "samples[0]")


if __name__ == "__main__":
    unittest.main()
