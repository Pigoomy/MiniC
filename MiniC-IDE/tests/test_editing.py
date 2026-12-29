from __future__ import annotations

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))

from minic_ide.editing import (
    dedent_only_whitespace_prefix,
    dedent_whitespace,
    find_bracket_match,
    indent_for_enter,
    leading_whitespace,
)


class EditingRuleTests(unittest.TestCase):
    def test_find_matching_brackets_nested(self) -> None:
        text = "f(a[1], (b + 2)) + [x]"
        open_paren = text.index("(")
        close_paren = text.rindex(")")
        self.assertEqual(find_bracket_match(text, open_paren), (open_paren, close_paren))
        self.assertEqual(find_bracket_match(text, open_paren + 1), (open_paren, close_paren))
        inner = text.index("(b")
        self.assertEqual(find_bracket_match(text, inner), (inner, text.index("2)") + 1))
        bracket = text.index("[1")
        self.assertEqual(find_bracket_match(text, bracket), (bracket, text.index("1]") + 1))
        self.assertEqual(find_bracket_match(text, text.rindex("[")), (text.rindex("["), text.rindex("]")))

    def test_brackets_in_comments_and_non_brackets_are_ignored(self) -> None:
        text = "int x; // ([\n/* ] ) { } */\nx = y;"
        self.assertIsNone(find_bracket_match(text, text.index("(")))
        self.assertIsNone(find_bracket_match(text, text.index("]")))
        self.assertIsNone(find_bracket_match(text, 3))
        self.assertIsNone(find_bracket_match(text, len(text)))

    def test_unmatched_and_mismatched_brackets(self) -> None:
        self.assertIsNone(find_bracket_match("(()", 0))
        self.assertIsNone(find_bracket_match("())", 2))
        self.assertIsNone(find_bracket_match("([)]", 0))  # same-type depth never closes
        self.assertIsNone(find_bracket_match("(]", 0))

    def test_indent_after_opening_brace_and_in_front_of_closer(self) -> None:
        self.assertEqual(indent_for_enter("    if (x) {", ""), "        ")
        self.assertEqual(indent_for_enter("    x = 1;", ""), "    ")
        self.assertEqual(indent_for_enter("        ", "}"), "    ")
        self.assertEqual(indent_for_enter("    x = 1;", "}"), "")
        self.assertEqual(indent_for_enter("x = 1;", ""), "")
        self.assertEqual(indent_for_enter("\tif (x) {", ""), "\t    ")

    def test_whitespace_helpers(self) -> None:
        self.assertEqual(leading_whitespace("   int x;"), "   ")
        self.assertEqual(leading_whitespace("x"), "")
        self.assertEqual(dedent_whitespace("        "), "    ")
        self.assertEqual(dedent_whitespace("\t\t"), "\t")
        self.assertEqual(dedent_whitespace("  "), "")
        self.assertEqual(dedent_whitespace(""), "")
        self.assertEqual(dedent_only_whitespace_prefix("        "), "    ")
        self.assertEqual(dedent_only_whitespace_prefix("    int x;"), "    int x;")


if __name__ == "__main__":
    unittest.main()
