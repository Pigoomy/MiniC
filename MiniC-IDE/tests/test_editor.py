from __future__ import annotations

import sys
import tkinter as tk
import types
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
INPUTS = ROOT / "test-data" / "inputs"
sys.path.insert(0, str(ROOT / "src"))

from minic_ide.analysis import analyze_mini_c
from minic_ide.editor import CodeEditor
from minic_ide.theme import configure_theme


class EditorMechanicsTests(unittest.TestCase):
    def setUp(self) -> None:
        self.root = tk.Tk()
        self.root.withdraw()
        configure_theme(self.root)
        self.editor = CodeEditor(self.root)
        self.editor.pack(fill="both", expand=True)
        self.root.update()

    def tearDown(self) -> None:
        try:
            self.root.destroy()
        except tk.TclError:
            pass

    def _key(self, char: str, state: int = 0):
        return self.editor._on_key_press(types.SimpleNamespace(char=char, state=state))

    def _insert_at(self, index: str) -> None:
        self.editor.text.mark_set("insert", index)

    # ------------------------------------------------------------ auto-close
    def test_typing_open_bracket_inserts_pair_and_puts_cursor_inside(self) -> None:
        self.editor.set_content("")
        self.assertEqual(self._key("("), "break")
        self.root.update()
        self.assertEqual(self.editor.get_content(), "()")
        self.assertEqual(self.editor.text.index("insert"), "1.1")

        self._key("[")
        self._key("{")
        self.root.update()
        self.assertEqual(self.editor.get_content(), "([{}])")
        self.assertEqual(self.editor.text.index("insert"), "1.3")

    def test_typing_closer_skips_existing_auto_inserted_closer(self) -> None:
        self.editor.set_content("x")
        self._insert_at("1.1")
        self._key("(")
        self.root.update()
        self.assertEqual(self.editor.get_content(), "x()")
        self.assertEqual(self.editor.text.index("insert"), "1.2")
        self.assertEqual(self._key(")"), "break")
        self.root.update()
        self.assertEqual(self.editor.get_content(), "x()")
        self.assertEqual(self.editor.text.index("insert"), "1.3")

    def test_opening_before_existing_closer_does_not_duplicate(self) -> None:
        self.editor.set_content(")")
        self._insert_at("1.0")
        self._key("(")
        self.root.update()
        self.assertEqual(self.editor.get_content(), "()")
        self.assertEqual(self.editor.text.index("insert"), "1.1")

    def test_backspace_deletes_an_empty_pair_together(self) -> None:
        self.editor.set_content("()")
        self._insert_at("1.1")
        self.assertEqual(self.editor._on_backspace(), "break")
        self.root.update()
        self.assertEqual(self.editor.get_content(), "")

    def test_open_bracket_wraps_selection_and_keeps_inner_selection(self) -> None:
        self.editor.set_content("x = abc + 1;")
        self.editor.text.tag_add("sel", "1.4", "1.7")
        self.editor._insert_bracket_pair("(", True)
        self.root.update()
        self.assertEqual(self.editor.get_content(), "x = (abc) + 1;")
        self.assertEqual(self.editor.text.get("sel.first", "sel.last"), "abc")
        self.assertEqual(self.editor.text.index("sel.first"), "1.5")
        self.assertEqual(self.editor.text.index("sel.last"), "1.8")

    def test_control_modified_bracket_is_not_intercepted(self) -> None:
        self.editor.set_content("")
        self.assertIsNone(self._key("(", state=0x4))
        self.assertEqual(self.editor.get_content(), "")

    # ---------------------------------------------------------- auto-indent
    def test_enter_after_opening_brace_indents_new_line(self) -> None:
        self.editor.set_content("    if (x) {}")
        self._insert_at("1.12")  # between { and }
        self.assertEqual(self.editor._auto_indent_return(), "break")
        self.root.update()
        self.assertEqual(self.editor.get_content(), "    if (x) {\n        }")
        self.assertEqual(self.editor.text.index("insert"), "2.8")

    def test_enter_before_closing_brace_dedents_closing_line(self) -> None:
        self.editor.set_content("    x = 1;}")
        self._insert_at("1.10")  # directly before }
        self.editor._auto_indent_return()
        self.root.update()
        self.assertEqual(self.editor.get_content(), "    x = 1;\n}")
        self.assertEqual(self.editor.text.index("insert"), "2.0")

    def test_enter_keeps_indentation_inside_block(self) -> None:
        self.editor.set_content("    x = 1;")
        self._insert_at("1.10")
        self.editor._auto_indent_return()
        self.assertEqual(self.editor.get_content(), "    x = 1;\n    ")

    def test_typing_closing_brace_dedents_whitespace_only_line(self) -> None:
        self.editor.set_content("    x = 1;\n        ")
        self._insert_at("2.8")
        result = self._key("}", state=0)
        self.assertIsNone(result)
        # A real KeyPress would now fall through to Tk's class binding.
        self.editor.text.insert("insert", "}")
        self.root.update()
        # The handler removes one indentation level before Tk inserts the brace.
        self.assertEqual(self.editor.get_content(), "    x = 1;\n    }")

    def test_typing_closing_brace_skips_existing_auto_closer_and_dedents_it(self) -> None:
        self.editor.set_content("    if (x) {  }")
        # Simulate the indentation-only line + auto-closed brace state.
        self.editor.set_content("    if (x) {\n        }")
        self._insert_at("2.8")
        self.assertEqual(self._key("}"), "break")
        self.root.update()
        self.assertEqual(self.editor.get_content(), "    if (x) {\n    }")
        self.assertEqual(self.editor.text.index("insert"), "2.5")

    def test_tab_indents_all_selected_lines_and_shift_tab_dedents_them(self) -> None:
        self.editor.set_content("a\nb\nc")
        self.editor.text.tag_add("sel", "1.0", "3.0")
        self.editor._insert_tab()
        self.root.update()
        self.assertEqual(self.editor.get_content(), "    a\n    b\nc")
        self.editor.text.tag_add("sel", "1.0", "3.0")
        self.editor._dedent_tab()
        self.root.update()
        self.assertEqual(self.editor.get_content(), "a\nb\nc")

    def test_shift_tab_without_selection_dedents_current_line(self) -> None:
        self.editor.set_content("a\n        b")
        self._insert_at("2.10")
        self.editor._dedent_tab()
        self.assertEqual(self.editor.get_content(), "a\n    b")

    # ------------------------------------------------------------- brackets
    def test_matching_brackets_are_highlighted_when_cursor_is_adjacent(self) -> None:
        self.editor.set_content("int main(void) { return (1 + 2); }")
        open_index = self.editor.text.search("(1", "1.0", "end")
        self.editor.text.mark_set("insert", f"{open_index}+1c")
        self.editor._update_current_line(notify=False)
        ranges = self.editor.text.tag_ranges("bracket_match")
        self.assertEqual(len(ranges), 4)
        self.assertEqual(self.editor.text.get(ranges[0], ranges[1]), "(")
        self.assertEqual(self.editor.text.get(ranges[2], ranges[3]), ")")

    def test_brackets_inside_comments_are_not_highlighted(self) -> None:
        self.editor.set_content("// ( )\nint x;")
        self._insert_at("1.2")
        self.editor._update_current_line(notify=False)
        self.assertEqual(self.editor.text.tag_ranges("bracket_match"), ())

    # -------------------------------------------------------------- folding
    def test_fold_markers_and_collapsed_tags_use_matching_line_ranges(self) -> None:
        sample = (INPUTS / "highlight_sample.mc").read_text(encoding="utf-8")
        self.editor.set_content(sample)
        analysis = analyze_mini_c(sample)
        self.editor.set_fold_regions(analysis.folds)
        self.root.update()
        markers = self.editor.fold_gutter.get("1.0", "end-1c").split("\n")
        expected_lines = int(self.editor.text.index("end-1c").split(".")[0])
        self.assertEqual(len(markers), expected_lines)
        self.assertEqual(markers[0], "▾")
        self.assertEqual(markers[7], "▾")
        self.assertEqual(markers[4], " ")
        self.assertEqual(markers[13], "▾")  # nested if block
        self.assertEqual(markers[17], "▾")  # nested while block
        self.assertTrue(self.editor.toggle_fold_at_line(14))
        self.assertTrue(self.editor.is_line_folded(14))
        self.assertFalse(self.editor.is_line_folded(8))
        self.assertTrue(self.editor.toggle_fold_at_line(14))
        self.assertFalse(self.editor.is_line_folded(14))
        self.assertTrue(self.editor.toggle_fold_at_line(8))
        self.root.update()
        self.assertTrue(self.editor.is_line_folded(8))
        markers = self.editor.fold_gutter.get("1.0", "end-1c").split("\n")
        self.assertEqual(markers[7], "▸")
        self.assertTrue(self.editor.text.tag_ranges("fold_hidden"))
        self.assertTrue(self.editor.gutter.tag_ranges("fold_hidden"))
        self.assertTrue(self.editor.fold_gutter.tag_ranges("fold_hidden"))
        # The start line and comment marker remain visible; hidden body begins next line.
        ranges = self.editor.text.tag_ranges("fold_hidden")
        self.assertEqual(self.editor.text.index(ranges[0]), "9.0")
        # `.end + 1c` includes the closing brace's newline, so the half-open
        # tag ends at the start of the following line.
        self.assertEqual(self.editor.text.index(ranges[1]), "25.0")
        self.assertTrue(self.editor.toggle_fold_at_line(8))
        self.assertFalse(self.editor.is_line_folded(8))
        self.assertEqual(self.editor.text.tag_ranges("fold_hidden"), ())

    def test_collapsed_state_survives_identical_reanalysis_and_clears_when_region_changes(self) -> None:
        sample = (INPUTS / "highlight_sample.mc").read_text(encoding="utf-8")
        self.editor.set_content(sample)
        self.editor.set_fold_regions(analyze_mini_c(sample).folds)
        self.editor.toggle_fold_at_line(8)
        self.editor.set_fold_regions(analyze_mini_c(sample).folds)
        self.assertTrue(self.editor.is_line_folded(8))
        self.editor.set_fold_regions(analyze_mini_c("int g;\n").folds)
        self.assertEqual(self.editor._collapsed_folds, set())
        self.assertEqual(self.editor.fold_gutter.get("1.0", "end-1c").strip(), "")

    def test_reveal_location_unfolds_containing_function(self) -> None:
        sample = (INPUTS / "highlight_sample.mc").read_text(encoding="utf-8")
        self.editor.set_content(sample)
        self.editor.set_fold_regions(analyze_mini_c(sample).folds)
        self.editor.toggle_fold_at_line(8)
        self.assertTrue(self.editor.is_line_folded(8))
        self.editor.reveal_location(16, 7)
        self.assertFalse(self.editor.is_line_folded(8))
        self.assertEqual(self.editor.text.index("insert"), "16.6")
        self.assertEqual(self.editor.text.tag_ranges("fold_hidden"), ())

    def test_folding_column_hides_with_line_numbers(self) -> None:
        self.editor.set_gutter_visible(False)
        self.root.update()
        self.assertEqual(self.editor.gutter.grid_info(), {})
        self.assertEqual(self.editor.fold_gutter.grid_info(), {})
        self.editor.set_gutter_visible(True)
        self.root.update()
        self.assertEqual(self.editor.gutter.winfo_manager(), "grid")
        self.assertEqual(self.editor.fold_gutter.winfo_manager(), "grid")


if __name__ == "__main__":
    unittest.main()
