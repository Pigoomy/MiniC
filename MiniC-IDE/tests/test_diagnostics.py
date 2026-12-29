from __future__ import annotations

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))

from minic_ide.diagnostics import Problem, parse_problems
from minic_ide.toolchain import Toolchain


INPUTS = ROOT / "test-data" / "inputs"
ARTIFACTS = ROOT / "test-data" / "artifacts" / "v0_5_1" / "unittest"


class DiagnosticsTests(unittest.TestCase):
    def test_real_compiler_formats_are_parsed(self) -> None:
        source = r"D:\综合课程设计大作业\MiniC-IDE\test-data\inputs\invalid_lexical.mc"
        text = "\n".join(
            [
                f"{source}:4:13: lexical error: leading-zero/octal literals are not supported near '012'",
                f"{source}:4:13: syntax error, unexpected INVALID_TOKEN",
                f"{source}:1:1: error [SS-FUNC-02]: program must define exactly one void main(void)",
                f"{source}:7:4: warning [SS-GEN-01]: sample warning",
                f"{source}:9:1: assembly error: bad instruction",
                "plain tool text without a location",
            ]
        )
        problems = parse_problems(text)
        self.assertEqual(len(problems), 5)
        self.assertIsInstance(problems[0], Problem)
        self.assertEqual((problems[0].category, problems[0].line, problems[0].column), ("词法", 4, 13))
        self.assertIn("leading-zero/octal literals", problems[0].message)
        self.assertEqual(problems[0].severity, "error")
        self.assertEqual(problems[0].level_label, "错误")

        self.assertEqual(problems[1].category, "语法")
        self.assertEqual(problems[1].message, "unexpected INVALID_TOKEN")
        self.assertEqual(problems[2].category, "语义")
        self.assertEqual(problems[2].code, "SS-FUNC-02")
        self.assertEqual(problems[2].description, "语义  [SS-FUNC-02] program must define exactly one void main(void)")
        self.assertEqual(problems[3].severity, "warning")
        self.assertEqual(problems[3].level_label, "警告")
        self.assertEqual(problems[4].category, "汇编")

    def test_windows_drive_letter_spaces_and_quotes(self) -> None:
        text = '"C:\\My Projects\\hello world.mc":12:7: error [SS-1]: broken token'
        problems = parse_problems(text)
        self.assertEqual(len(problems), 1)
        self.assertEqual(problems[0].file, Path(r"C:\My Projects\hello world.mc"))
        self.assertEqual(problems[0].line, 12)
        self.assertEqual(problems[0].column, 7)
        self.assertEqual(problems[0].code, "SS-1")

    def test_relative_paths_use_base_dir(self) -> None:
        base = ROOT / "test-data" / "inputs"
        problems = parse_problems("demo.mc:2:5: error: generic compiler failure", base_dir=base)
        self.assertEqual(problems[0].file, (base / "demo.mc").resolve())
        self.assertEqual(problems[0].category, "编译器")
        self.assertEqual(problems[0].message, "generic compiler failure")

    def test_non_location_lines_are_not_invented_as_problems(self) -> None:
        text = "\n".join(
            [
                "error: failed to open file",
                "file.mc:0:1: zero line is invalid",
                "file.mc:2:0: zero column is invalid",
                "  -- some note",
                "",
                "link failed",
            ]
        )
        self.assertEqual(parse_problems(text), [])

    def test_ansi_codes_and_crlf_are_tolerated(self) -> None:
        text = "\x1b[31mC:\\work\\x.mc:3:2: error [SS-X]: oops\x1b[0m\r\n"
        problems = parse_problems(text)
        self.assertEqual(len(problems), 1)
        self.assertEqual(problems[0].raw, r"C:\work\x.mc:3:2: error [SS-X]: oops")
        self.assertEqual(problems[0].message, "oops")

    def test_real_lexical_failure_has_two_clickable_rows(self) -> None:
        output = ARTIFACTS / "diagnostic_parse_lexical"
        result = Toolchain().build(INPUTS / "invalid_lexical.mc", output)
        self.assertFalse(result.success)
        problems = parse_problems(result.stderr, base_dir=output)
        self.assertEqual([(p.line, p.column) for p in problems], [(4, 13), (4, 13)])
        self.assertEqual([p.category for p in problems], ["词法", "语法"])
        self.assertTrue(all(p.file == (INPUTS / "invalid_lexical.mc").resolve() for p in problems))

    def test_real_semantic_failure_keeps_rule_number(self) -> None:
        output = ARTIFACTS / "diagnostic_parse_semantic"
        result = Toolchain().build(INPUTS / "invalid_semantic.mc", output)
        problems = parse_problems(result.stderr)
        self.assertEqual(len(problems), 1)
        self.assertEqual(problems[0].code, "SS-FUNC-02")
        self.assertEqual(problems[0].category, "语义")
        self.assertEqual((problems[0].line, problems[0].column), (1, 1))


if __name__ == "__main__":
    unittest.main()
