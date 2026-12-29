from __future__ import annotations

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
INPUTS = ROOT / "test-data" / "inputs"
sys.path.insert(0, str(ROOT / "src"))

from minic_ide.analysis import analyze_mini_c, lex_code


def coloured_names(text: str, result, kind: str) -> list[str]:
    return [text[span.start:span.end] for span in result.semantic_spans if span.kind == kind]


class AnalysisTests(unittest.TestCase):
    def test_lexer_drops_comments_and_keeps_ports_as_one_token(self) -> None:
        text = "int x; // x is not code\n/* void g; */ x = $LED_LOW + $0xfffffc60;"
        tokens = lex_code(text)
        self.assertNotIn("g", [token.text for token in tokens])
        self.assertEqual([token.text for token in tokens if token.kind == "port"], ["$LED_LOW", "$0xfffffc60"])
        comments = [token for token in tokens if token.kind in {"ident", "keyword"}]
        self.assertEqual([token.text for token in comments], ["int", "x", "x"])

    def test_real_highlight_sample_structure(self) -> None:
        text = (INPUTS / "highlight_sample.mc").read_text(encoding="utf-8")
        result = analyze_mini_c(text)
        self.assertEqual([symbol.name for symbol in result.functions], ["main"])
        self.assertEqual([symbol.name for symbol in result.globals], ["total", "samples"])
        self.assertEqual(result.functions[0].signature, "void main(void)")
        self.assertEqual((result.functions[0].line, result.functions[0].column), (8, 6))
        self.assertEqual(result.functions[0].end_line, 24)
        self.assertEqual(result.globals[1].signature, "short samples[4]")
        self.assertEqual(coloured_names(text, result, "function"), ["main"])
        self.assertEqual(
            coloured_names(text, result, "global_var"),
            ["total", "samples", "total", "samples", "total", "total", "total", "samples"],
        )
        self.assertEqual(
            [(fold.kind, fold.start_line, fold.end_line) for fold in result.folds],
            [
                ("comment", 1, 4),
                ("function", 8, 24),
                ("block", 14, 17),
                ("block", 18, 20),
            ],
        )

    def test_local_variables_and_parameters_shadow_globals(self) -> None:
        text = (
            "int total;\n"
            "short samples[4];\n"
            "int max(int total, int samples[4])\n"
            "{\n"
            "    int local;\n"
            "    local = total + samples[0];\n"
            "    return local;\n"
            "}\n"
            "void main(void)\n"
            "{\n"
            "    int total;\n"
            "    total = max(1, samples[0]);\n"
            "}\n"
        )
        result = analyze_mini_c(text)
        self.assertEqual([s.name for s in result.functions], ["max", "main"])
        self.assertEqual([s.name for s in result.globals], ["total", "samples"])
        # total/samples in max() are parameters (shadowed); max() and the
        # globals used by main's expression are not.
        self.assertEqual(coloured_names(text, result, "global_var"), ["total", "samples", "samples"])
        self.assertEqual(coloured_names(text, result, "function"), ["max", "main", "max"])

    def test_prototypes_are_listed_and_dual_namespaces_choose_by_call_syntax(self) -> None:
        text = (
            "int value;\n"
            "int value(void);\n"
            "void main(void)\n"
            "{\n"
            "    value = value();\n"
            "}\n"
        )
        result = analyze_mini_c(text)
        self.assertEqual([s.name for s in result.functions], ["value", "main"])
        self.assertFalse(result.functions[0].is_definition)
        self.assertIsNone(result.functions[0].end_line)
        self.assertEqual([s.name for s in result.globals], ["value"])
        spans = [(text[s.start:s.end], s.kind) for s in result.semantic_spans]
        self.assertIn(("value", "function"), spans)
        self.assertIn(("value", "global_var"), spans)
        # The declaration name in `int value(void)` is followed by '(' and is a function.
        self.assertEqual(spans.count(("value", "function")), 2)

    def test_keywords_comments_ports_and_local_names_do_not_get_global_colour(self) -> None:
        text = (
            "int g;\n"
            "void main(void)\n"
            "{\n"
            "    int local;\n"
            "    // g local void\n"
            "    /* g() */\n"
            "    local = g + $g;\n"
            "    local = local + 1;\n"
            "}\n"
        )
        result = analyze_mini_c(text)
        self.assertEqual(coloured_names(text, result, "global_var"), ["g", "g"])
        self.assertEqual(coloured_names(text, result, "function"), ["main"])

    def test_multi_line_block_comments_fold_and_unclosed_comment_folds_to_eof(self) -> None:
        text = "int g;\n/* first\n second\n third */\nvoid main(void)\n{\n}\n/* open\n never closed"
        result = analyze_mini_c(text)
        comment_folds = [f for f in result.folds if f.kind == "comment"]
        self.assertEqual([(f.start_line, f.end_line) for f in comment_folds], [(2, 4), (8, 9)])
        # `void main(void)\n{` ends on line 7 and starts at 5.
        self.assertIn(("function", 5, 7), [(f.kind, f.start_line, f.end_line) for f in result.folds])

    def test_malformed_or_incomplete_code_stays_conservative(self) -> None:
        for text in ("int", "void main(", "int x = 1;", "void main(void) { int", "{ } } /*"):
            with self.subTest(text=text):
                result = analyze_mini_c(text)
                self.assertIsInstance(result.functions, tuple)
                self.assertIsInstance(result.globals, tuple)
        # An unfinished declaration must not be reported as a global symbol.
        self.assertEqual(analyze_mini_c("int x = 1;").globals, ())

    def test_local_arrays_and_function_parameter_types_are_not_globals(self) -> None:
        text = (
            "int buf[4];\n"
            "void use(int buf[4], short char_arg, char c)\n"
            "{\n"
            "    short extra[2];\n"
            "    extra[0] = char_arg;\n"
            "    buf[0] = 1;\n"
            "}\n"
        )
        result = analyze_mini_c(text)
        self.assertEqual(coloured_names(text, result, "global_var"), ["buf"])
        self.assertEqual([s.name for s in result.globals], ["buf"])


if __name__ == "__main__":
    unittest.main()
