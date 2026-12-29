from __future__ import annotations

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))

from minic_ide.search import find_matches, replace_all_text


class SearchTests(unittest.TestCase):
    def test_case_insensitive_default_and_case_sensitive_option(self) -> None:
        text = "Total total TOTAL total"
        self.assertEqual(len(find_matches(text, "total")), 4)
        self.assertEqual(len(find_matches(text, "total", case_sensitive=True)), 2)

    def test_whole_word_uses_identifier_boundaries(self) -> None:
        text = "total subtotal total_x x_total total; (total)"
        self.assertEqual(len(find_matches(text, "total")), 6)
        whole = find_matches(text, "total", whole_word=True)
        self.assertEqual(len(whole), 3)
        self.assertEqual([text[s:e] for s, e in whole], ["total", "total", "total"])
        self.assertEqual(len(find_matches(text, "total", whole_word=True, case_sensitive=True)), 3)

    def test_ignores_empty_query_and_treats_query_literally(self) -> None:
        self.assertEqual(find_matches("a.b aXb", ""), [])
        self.assertEqual(find_matches("a.b aXb", "a.b"), [(0, 3)])
        self.assertEqual(find_matches("a+b aab", "a+b"), [(0, 3)])

    def test_non_overlapping_matches_and_unicode_offsets(self) -> None:
        self.assertEqual(find_matches("aaaa", "aa"), [(0, 2), (2, 4)])
        text = "值 = 甲 + 甲;"
        self.assertEqual(find_matches(text, "甲"), [(4, 5), (8, 9)])

    def test_replace_all_returns_new_text_and_count(self) -> None:
        text = "total = total + subtotal;\n"
        new_text, count = replace_all_text(text, "total", "counter", whole_word=True)
        self.assertEqual(count, 2)
        self.assertEqual(new_text, "counter = counter + subtotal;\n")
        unchanged, none = replace_all_text(text, "missing", "x")
        self.assertEqual((unchanged, none), (text, 0))

    def test_replace_all_supports_empty_replacement_and_dollar_literals(self) -> None:
        new_text, count = replace_all_text("a$1 b$1", "$1", "")
        self.assertEqual(count, 2)
        self.assertEqual(new_text, "a b")


if __name__ == "__main__":
    unittest.main()
