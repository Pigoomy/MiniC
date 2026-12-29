from __future__ import annotations

import shutil
import sys
import time
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
INPUTS = ROOT / "test-data" / "inputs"
# Synthetic child-process outputs belong in scratch, not in the archived
# artifact tree: only real toolchain builds and real screenshots go there.
ARTIFACTS = ROOT / "test-data" / "tmp" / "build_job_unittest"
sys.path.insert(0, str(ROOT / "src"))

from minic_ide.build_job import BuildJob
from minic_ide.toolchain import Toolchain


def wait_until(predicate, timeout: float = 5.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return True
        time.sleep(0.01)
    return bool(predicate())


class BuildJobTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        ARTIFACTS.mkdir(parents=True, exist_ok=True)

    def _fake_build(self, label: str, code: str):
        out = ARTIFACTS / f"build_job_{label}"
        if out.exists():
            shutil.rmtree(out)
        out.mkdir(parents=True)
        command = [sys.executable, "-c", code]
        return out, Toolchain(build_root=out.parent), command

    def test_cancel_kills_the_real_child_and_marks_cancelled(self) -> None:
        out = ARTIFACTS / "build_job_cancel"
        if out.exists():
            shutil.rmtree(out)
        out.mkdir(parents=True)
        toolchain = Toolchain(build_root=out.parent)
        slow = [
            sys.executable,
            "-c",
            "import time; print('fake build started', flush=True); time.sleep(30)",
        ]
        with patch("minic_ide.toolchain.build_command", return_value=slow):
            job = BuildJob(toolchain, INPUTS / "valid_basic.mc", out).start()
            self.assertTrue(wait_until(lambda: job._process is not None), "child never started")
            self.assertFalse(job.done)
            job.cancel()
            self.assertTrue(job.join(5.0), "worker did not exit after cancel")
        self.assertIsNone(job.error)
        self.assertIsNotNone(job.result)
        assert job.result is not None
        self.assertTrue(job.result.cancelled)
        self.assertFalse(job.result.success)
        self.assertFalse(job.result.message.startswith("构建成功"))
        self.assertLess(job.elapsed, 5.0)
        self.assertIsNotNone(job._process.returncode)
        self.assertFalse((out / "prgmip32.coe").exists())
        self.assertFalse((out / "dmem32.coe").exists())

    def test_cancel_before_process_registration_also_stops_it(self) -> None:
        out = ARTIFACTS / "build_job_cancel_early"
        if out.exists():
            shutil.rmtree(out)
        out.mkdir(parents=True)
        toolchain = Toolchain(build_root=out.parent)
        slow = [sys.executable, "-c", "import time; time.sleep(20)"]
        with patch("minic_ide.toolchain.build_command", return_value=slow):
            job = BuildJob(toolchain, INPUTS / "valid_basic.mc", out)
            job.cancel()
            job.start()
            self.assertTrue(job.join(5.0))
        self.assertIsNone(job.error)
        self.assertTrue(job.result.cancelled)
        self.assertFalse(job.result.success)

    def _run_fake(self, label: str, code: str):
        out, toolchain, command = self._fake_build(label, code)
        with patch("minic_ide.toolchain.build_command", return_value=command):
            result = toolchain.build(INPUTS / "valid_basic.mc", out)
        return out, result

    def test_exit_zero_without_fresh_nonempty_artifacts_is_not_success(self) -> None:
        out, result = self._run_fake("no_artifacts", "print('pretend success')")
        self.assertEqual(result.returncode, 0)
        self.assertFalse(result.success)
        self.assertIn("没有生成完整的两份 COE", result.message)
        self.assertFalse(result.prgm_coe.exists())
        self.assertFalse(result.dmem_coe.exists())

    def test_preexisting_outputs_do_not_turn_exit_zero_into_success(self) -> None:
        out, toolchain, command = self._fake_build("stale_fake", "print('did nothing')")
        (out / "prgmip32.coe").write_text("stale program", encoding="utf-8")
        (out / "dmem32.coe").write_text("stale data", encoding="utf-8")
        with patch("minic_ide.toolchain.build_command", return_value=command):
            result = toolchain.build(INPUTS / "valid_basic.mc", out)
        self.assertFalse(result.success)
        self.assertFalse(result.prgm_coe.exists())
        self.assertFalse(result.dmem_coe.exists())

    def test_empty_or_partial_artifacts_are_not_success(self) -> None:
        cases = {
            "empty_outputs": "open('prgmip32.coe','w').close(); open('dmem32.coe','w').close()",
            "partial_outputs": "open('prgmip32.coe','w').write('only one')",
            "one_empty": "open('prgmip32.coe','w').write('x'); open('dmem32.coe','w').close()",
        }
        for label, code in cases.items():
            with self.subTest(label=label):
                _, result = self._run_fake(label, code)
                self.assertEqual(result.returncode, 0)
                self.assertFalse(result.success)
                self.assertFalse(result.prgm_coe.exists())
                self.assertFalse(result.dmem_coe.exists())

    def test_failure_exit_removes_partial_outputs(self) -> None:
        code = (
            "open('prgmip32.coe','w').write('partial program'); "
            "open('dmem32.coe','w').write('partial data'); "
            "raise SystemExit(1)"
        )
        out, result = self._run_fake("nonzero_partial", code)
        self.assertEqual(result.returncode, 1)
        self.assertFalse(result.success)
        self.assertFalse(result.prgm_coe.exists())
        self.assertFalse(result.dmem_coe.exists())

    def test_exit_zero_with_two_fresh_nonempty_artifacts_is_success(self) -> None:
        code = "open('prgmip32.coe','w').write('fresh program'); open('dmem32.coe','w').write('fresh data')"
        out, result = self._run_fake("fresh_ok", code)
        self.assertEqual(result.returncode, 0)
        self.assertTrue(result.success)
        self.assertEqual(result.prgm_coe.read_text(encoding="utf-8"), "fresh program")
        self.assertEqual(result.dmem_coe.read_text(encoding="utf-8"), "fresh data")


if __name__ == "__main__":
    unittest.main()
