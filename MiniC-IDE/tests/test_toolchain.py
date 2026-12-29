from __future__ import annotations

import hashlib
import os
import shutil
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
WORKSPACE = ROOT.parent
sys.path.insert(0, str(ROOT / "src"))

from minic_ide.toolchain import (
    DEFAULT_MINIC_EXE,
    DEFAULT_PORTS_FILE,
    _default_toolchain_paths,
    Toolchain,
    ToolchainError,
    absolute_path,
    build_command,
    decode_tool_output,
)


VALID_SOURCE = ROOT / "test-data" / "inputs" / "valid_basic.mc"
HIGHLIGHT_SOURCE = ROOT / "test-data" / "inputs" / "highlight_sample.mc"
LOCAL_SIBLING = WORKSPACE / "MiniC"
if (LOCAL_SIBLING / "docs" / "ports_minisys_rv.txt").is_file():
    MINIC_ROOT = LOCAL_SIBLING
else:
    # This form applies when MiniC-IDE/ sits at the root of the MiniC repo.
    MINIC_ROOT = WORKSPACE
SEMANTIC_SOURCE = MINIC_ROOT / "examples" / "semantic_demo.mc"
INVALID_LEXICAL = ROOT / "test-data" / "inputs" / "invalid_lexical.mc"
INVALID_SYNTAX = ROOT / "test-data" / "inputs" / "invalid_syntax.mc"
INVALID_SEMANTIC = ROOT / "test-data" / "inputs" / "invalid_semantic.mc"
TEST_TMP = ROOT / "test-data" / "tmp"
ARTIFACTS = ROOT / "test-data" / "artifacts" / "v0_5_1" / "unittest"


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


class ToolchainTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        TEST_TMP.mkdir(parents=True, exist_ok=True)
        ARTIFACTS.mkdir(parents=True, exist_ok=True)

    def test_default_paths_exist(self) -> None:
        self.assertEqual(DEFAULT_MINIC_EXE, MINIC_ROOT / "bin" / "minic.exe")
        self.assertEqual(DEFAULT_PORTS_FILE, MINIC_ROOT / "docs" / "ports_minisys_rv.txt")
        self.assertTrue(DEFAULT_MINIC_EXE.is_file())
        self.assertTrue(DEFAULT_PORTS_FILE.is_file())
        # Pure detection logic covers both supported checkout layouts,
        # even when the compiler executable has not been built yet.
        fixture = TEST_TMP / f"default-path-detection-{os.getpid()}"
        shutil.rmtree(fixture, ignore_errors=True)
        try:
            sibling_ide = fixture / "sibling" / "MiniC-IDE"
            sibling_ports = fixture / "sibling" / "MiniC" / "docs" / "ports_minisys_rv.txt"
            sibling_ports.parent.mkdir(parents=True)
            sibling_ports.write_text("", encoding="utf-8")
            self.assertEqual(
                _default_toolchain_paths(sibling_ide),
                (
                    fixture / "sibling" / "MiniC" / "bin" / "minic.exe",
                    sibling_ports,
                ),
            )
            repo_ide = fixture / "repo" / "MiniC-IDE"
            repo_ports = fixture / "repo" / "docs" / "ports_minisys_rv.txt"
            repo_ports.parent.mkdir(parents=True)
            repo_ports.write_text("", encoding="utf-8")
            self.assertEqual(
                _default_toolchain_paths(repo_ide),
                (fixture / "repo" / "bin" / "minic.exe", repo_ports),
            )
        finally:
            shutil.rmtree(fixture, ignore_errors=True)

    def test_command_is_explicit_argument_list(self) -> None:
        output = ROOT / "test-data" / "artifacts" / "dummy"
        command = build_command(DEFAULT_MINIC_EXE, DEFAULT_PORTS_FILE, VALID_SOURCE, output)
        self.assertEqual(
            command,
            [
                str(absolute_path(DEFAULT_MINIC_EXE)),
                f"--ports={absolute_path(DEFAULT_PORTS_FILE)}",
                "--opt",
                "--emit-coe",
                f"--prgmip32={absolute_path(output / 'prgmip32.coe')}",
                f"--dmem32={absolute_path(output / 'dmem32.coe')}",
                str(absolute_path(VALID_SOURCE)),
            ],
        )
        self.assertEqual(len(command), 7)
        self.assertTrue(all(isinstance(part, str) for part in command))
        # Spaces stay inside a single argument, never joined into a shell string.
        spaced_source = ROOT / "test-data" / "folder with spaces" / "source.mc"
        spaced = build_command(DEFAULT_MINIC_EXE, DEFAULT_PORTS_FILE, spaced_source, output)
        self.assertEqual(spaced[-1], str(absolute_path(spaced_source)))
        self.assertEqual(len(spaced), 7)

    def test_decode_output_utf8_and_gbk(self) -> None:
        text = "错误路径示例：中文目录"
        self.assertEqual(decode_tool_output(text.encode("utf-8")), text)
        self.assertEqual(decode_tool_output(text.encode("gb18030")), text)
        self.assertEqual(decode_tool_output(b"a\r\nb\rc\n"), "a\nb\nc\n")
        self.assertEqual(decode_tool_output(b""), "")

    def test_real_toolchain_builds_valid_examples(self) -> None:
        for label, source in (("valid_basic", VALID_SOURCE), ("highlight_sample", HIGHLIGHT_SOURCE)):
            with self.subTest(label=label):
                output = ARTIFACTS / label
                result = Toolchain().build(source, output)
                self.assertTrue(result.success, result.stderr)
                self.assertEqual(result.returncode, 0)
                self.assertEqual(result.stdout, "")
                self.assertEqual(result.stderr, "")
                self.assertTrue(result.prgm_coe.is_file())
                self.assertTrue(result.dmem_coe.is_file())
                self.assertEqual(result.prgm_coe.stat().st_size, 163902)
                self.assertEqual(result.dmem_coe.stat().st_size, 163902)
                header = result.prgm_coe.read_text(encoding="ascii").splitlines()[:2]
                self.assertEqual(header, ["memory_initialization_radix=16;", "memory_initialization_vector="])
                self.assertEqual(result.prgm_coe.resolve(), (ARTIFACTS / label / "prgmip32.coe").resolve())

    def test_real_compiler_accepts_upstream_semantic_demo(self) -> None:
        result = Toolchain().build(SEMANTIC_SOURCE, ARTIFACTS / "semantic_demo")
        self.assertTrue(result.success, result.stderr)
        self.assertEqual(result.returncode, 0)
        print(f"\n[toolchain] semantic_demo sha256 prgm={sha256(result.prgm_coe)} dmem={sha256(result.dmem_coe)}")

    def test_three_invalid_programs_fail_and_leave_no_artifacts(self) -> None:
        expected = {
            INVALID_LEXICAL: "leading-zero/octal literals",
            INVALID_SYNTAX: "syntax error",
            INVALID_SEMANTIC: "SS-FUNC-02",
        }
        for source, message in expected.items():
            with self.subTest(source=source.name):
                result = Toolchain().build(source, ARTIFACTS / source.stem)
                self.assertFalse(result.success)
                self.assertEqual(result.returncode, 1)
                self.assertIn(message, result.stderr)
                self.assertFalse(result.prgm_coe.exists())
                self.assertFalse(result.dmem_coe.exists())

    def test_failure_removes_previous_outputs(self) -> None:
        output = ARTIFACTS / "stale_check"
        first = Toolchain().build(VALID_SOURCE, output)
        self.assertTrue(first.success)
        self.assertTrue(first.prgm_coe.is_file() and first.dmem_coe.is_file())
        second = Toolchain().build(INVALID_LEXICAL, output)
        self.assertFalse(second.success)
        self.assertFalse(second.prgm_coe.exists())
        self.assertFalse(second.dmem_coe.exists())

    def test_missing_compiler_is_a_readable_toolchain_error(self) -> None:
        missing = TEST_TMP / "no-such-minic.exe"
        toolchain = Toolchain(minic_exe=missing)
        with self.assertRaises(ToolchainError) as caught:
            toolchain.build(VALID_SOURCE)
        self.assertIn("找不到 MiniC 编译器", str(caught.exception))
        self.assertFalse(missing.exists())

    def test_missing_source_is_a_readable_toolchain_error(self) -> None:
        with self.assertRaises(ToolchainError) as caught:
            Toolchain().build(ROOT / "test-data" / "inputs" / "does-not-exist.mc")
        self.assertIn("找不到源文件", str(caught.exception))

    def test_build_uses_private_temp_not_an_unusable_shared_temp(self) -> None:
        """Regression: a bad system TEMP used to break the compiler's tmpfile."""
        output = ARTIFACTS / "isolated_temp"
        unusable = TEST_TMP / "no-such-shared-temp-for-test"
        with patch.dict(os.environ, {"TEMP": str(unusable), "TMP": str(unusable)}):
            result = Toolchain().build(VALID_SOURCE, output)
        self.assertTrue(result.success, result.stderr)
        self.assertTrue(result.prgm_coe.is_file())
        self.assertTrue(result.dmem_coe.is_file())
        self.assertFalse(any(p.name.startswith(".minic-tmp-") for p in output.iterdir()))


if __name__ == "__main__":
    unittest.main()
