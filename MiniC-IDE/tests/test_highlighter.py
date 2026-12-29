from __future__ import annotations

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))

from minic_ide.highlighter import (
    PortInfo,
    TokenSpan,
    load_port_catalog,
    load_port_names,
    tokenize_mini_c,
)
from minic_ide.toolchain import DEFAULT_PORTS_FILE


def chosen(text: str, spans: list[TokenSpan], kind: str) -> list[str]:
    return [text[span.start:span.end] for span in spans if span.kind == kind]


class HighlighterTests(unittest.TestCase):
    def test_only_real_keywords_are_coloured(self) -> None:
        text = (
            "void int short char if else while break continue return "
            "main interruptServer0 KEY_STATUS intx for unsigned"
        )
        spans = tokenize_mini_c(text)
        self.assertEqual(
            chosen(text, spans, "keyword"),
            ["void", "int", "short", "char", "if", "else", "while", "break", "continue", "return"],
        )

    def test_comments_win_over_keywords_and_can_span_lines(self) -> None:
        text = "int before; // int after\n/* while\n return */ int after_comment;"
        spans = tokenize_mini_c(text)
        self.assertEqual(chosen(text, spans, "comment"), ["// int after", "/* while\n return */"])
        self.assertEqual(chosen(text, spans, "keyword"), ["int", "int"])

    def test_unterminated_block_comment_extends_to_eof(self) -> None:
        text = "int a; /* not closed yet\nwhile"
        spans = tokenize_mini_c(text)
        self.assertEqual(chosen(text, spans, "comment"), ["/* not closed yet\nwhile"])
        self.assertEqual(chosen(text, spans, "keyword"), ["int"])

    def test_longest_operator_match(self) -> None:
        text = ">>> >> > << < ++ -- == != <= >= && || + - * / % = ! ~ & ^ | < >"
        spans = tokenize_mini_c(text)
        self.assertEqual(chosen(text, spans, "operator"), text.split())

    def test_numbers_and_hexadecimal(self) -> None:
        text = "a=0; b=42; c=0x1A; d=0XFFFFFC60;"
        spans = tokenize_mini_c(text)
        self.assertEqual(chosen(text, spans, "number"), ["0", "42", "0x1A", "0XFFFFFC60"])

    def test_known_symbol_port_is_one_span(self) -> None:
        text = "x = $LED_LOW; y = $0xfffffc60; z = $UNKNOWN; LED_LOW = 1;"
        spans = tokenize_mini_c(text, {"LED_LOW"})
        self.assertEqual(chosen(text, spans, "port"), ["$LED_LOW", "$0xfffffc60"])
        # Unknown name: only '$' is an operator; the name stays normal text.
        self.assertEqual(chosen(text, spans, "operator").count("$"), 1)
        self.assertEqual([s for s in spans if s.kind == "port"][0].start, text.index("$LED_LOW"))

    def test_spans_are_sorted_non_overlapping_and_unicode_offsets_hold(self) -> None:
        text = "/* 中文注释 */\n$LED_LOW = 0x10; // 尾注\nint x;"
        spans = tokenize_mini_c(text, {"LED_LOW"})
        self.assertTrue(spans)
        for left, right in zip(spans, spans[1:]):
            self.assertLessEqual(left.end, right.start)
        self.assertTrue(all(0 <= span.start < span.end <= len(text) for span in spans))
        self.assertEqual(chosen(text, spans, "comment"), ["/* 中文注释 */", "// 尾注"])
        self.assertEqual(chosen(text, spans, "port"), ["$LED_LOW"])
        self.assertEqual(chosen(text, spans, "keyword"), ["int"])
        self.assertEqual(chosen(text, spans, "number"), ["0x10"])

    def test_empty_text_and_plain_punctuation(self) -> None:
        self.assertEqual(tokenize_mini_c(""), [])
        self.assertEqual(chosen("x = a[0];", tokenize_mini_c("x = a[0];"), "keyword"), [])
        self.assertEqual(tokenize_mini_c("(,){}[];"), [])

    def test_load_real_port_catalogue(self) -> None:
        ports = load_port_names(DEFAULT_PORTS_FILE)
        self.assertIn("LED_LOW", ports)
        self.assertIn("UART_STATUS", ports)
        self.assertIn("PIC_ACK", ports)
        self.assertEqual(
            load_port_names(ROOT / "test-data" / "inputs" / "ports_test_catalog.txt"),
            frozenset({"LED_LOW", "_SPACE_PORT"}),
        )

    def test_full_port_catalogue_has_tooltip_metadata(self) -> None:
        catalog = load_port_catalog(DEFAULT_PORTS_FILE)
        by_name = {port.name: port for port in catalog}
        self.assertEqual(len(catalog), 27)
        led = by_name["LED_LOW"]
        self.assertIsInstance(led, PortInfo)
        self.assertEqual(led.address, 0xFFFFFC60)
        self.assertEqual(led.width, 16)
        self.assertEqual(led.access, "rw")
        self.assertEqual(led.access_label, "读写")
        self.assertEqual(by_name["SW_LOW"].access_label, "只读")
        self.assertEqual(by_name["WDT_FEED"].access_label, "只写")
        small = {port.name: port for port in load_port_catalog(ROOT / "test-data" / "inputs" / "ports_test_catalog.txt")}
        self.assertEqual(small["_SPACE_PORT"].address, 0xFFFFFC00)


if __name__ == "__main__":
    unittest.main()
