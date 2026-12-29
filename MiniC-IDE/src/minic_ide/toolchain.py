"""Adapter around the existing MiniC command-line toolchain.

The IDE does not implement any compiler logic.  This module owns the narrow
boundary to ``minic.exe``: validate paths, build an argument list, execute the
one-shot ``--emit-coe`` mode and return a structured result for the UI.  Tests
exercise the very same public functions with the real executable.
"""

from __future__ import annotations

import locale
import os
import shutil
import subprocess
import threading
import time
import uuid
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Sequence


PACKAGE_DIR = Path(__file__).resolve().parent
IDE_ROOT = PACKAGE_DIR.parents[1]
WORKSPACE_ROOT = IDE_ROOT.parent


def _default_toolchain_paths(ide_root: Path) -> tuple[Path, Path]:
    """Return defaults for both supported checkouts.

    ``MiniC-IDE/`` can live either next to a separate ``MiniC/`` checkout
    (the original course workspace) or inside the MiniC repository's root
    (the layout used when the IDE is contributed to that repository).
    Prefer whichever layout actually has a compiler or port catalog on disk,
    and fall back to the classic sibling layout when neither exists yet.
    """
    workspace_root = ide_root.parent
    sibling = (
        workspace_root / "MiniC" / "bin" / "minic.exe",
        workspace_root / "MiniC" / "docs" / "ports_minisys_rv.txt",
    )
    in_minic_repo = (
        workspace_root / "bin" / "minic.exe",
        workspace_root / "docs" / "ports_minisys_rv.txt",
    )
    if sibling[0].is_file() or sibling[1].is_file():
        return sibling
    if in_minic_repo[0].is_file() or in_minic_repo[1].is_file():
        return in_minic_repo
    return sibling


DEFAULT_MINIC_EXE, DEFAULT_PORTS_FILE = _default_toolchain_paths(IDE_ROOT)
DEFAULT_BUILD_ROOT = IDE_ROOT / "build"


class ToolchainError(RuntimeError):
    """A preflight or process-launch problem that the UI can display."""


def _os_error_text(error: OSError) -> str:
    """Return the readable OS description without a bracketed WinError code."""
    return error.strerror or str(error)


@dataclass(frozen=True)
class BuildResult:
    """Everything the UI needs to report one build attempt."""

    returncode: int
    stdout: str
    stderr: str
    prgm_coe: Path
    dmem_coe: Path
    success: bool
    message: str
    command: tuple[str, ...]
    cancelled: bool = False


def absolute_path(path: Path | str) -> Path:
    """Return a normalised absolute path without requiring it to exist."""
    return Path(path).expanduser().resolve()


def build_command(
    minic_exe: Path | str,
    ports_file: Path | str,
    source_file: Path | str,
    output_dir: Path | str,
) -> list[str]:
    """Build the explicit one-shot command line as an argument list.

    Paths are passed as individual arguments (never through a shell), which
    keeps spaces and non-ASCII characters safe on Windows.
    """
    exe = absolute_path(minic_exe)
    ports = absolute_path(ports_file)
    source = absolute_path(source_file)
    out_dir = absolute_path(output_dir)
    prgm_coe = out_dir / "prgmip32.coe"
    dmem_coe = out_dir / "dmem32.coe"
    return [
        str(exe),
        f"--ports={ports}",
        "--opt",
        "--emit-coe",
        f"--prgmip32={prgm_coe}",
        f"--dmem32={dmem_coe}",
        str(source),
    ]


def decode_tool_output(raw: bytes) -> str:
    """Decode tool output on Windows without assuming one code page.

    The native compiler may emit UTF-8 (for UTF-8 paths/messages) while the
    Windows C runtime can also use the active ANSI code page for argv text.
    Try strict decoders first and fall back to replacement characters so the
    build output is never swallowed or turned into a Unicode exception.
    """
    candidates: list[str] = ["utf-8-sig"]
    preferred = locale.getpreferredencoding(False)
    if preferred:
        candidates.append(preferred)
    candidates.append("gb18030")
    for encoding in candidates:
        try:
            text = raw.decode(encoding)
            break
        except (UnicodeDecodeError, LookupError):
            continue
    else:
        text = raw.decode("utf-8", errors="replace")
    return text.replace("\r\n", "\n").replace("\r", "\n")


class Toolchain:
    """Run the real MiniC compiler and return a display-ready result."""

    def __init__(
        self,
        minic_exe: Path | str = DEFAULT_MINIC_EXE,
        ports_file: Path | str = DEFAULT_PORTS_FILE,
        build_root: Path | str = DEFAULT_BUILD_ROOT,
    ) -> None:
        self.minic_exe = absolute_path(minic_exe)
        self.ports_file = absolute_path(ports_file)
        self.build_root = absolute_path(build_root)

    def output_dir_for(self, source_file: Path | str) -> Path:
        """Return the dedicated per-file build directory."""
        return self.build_root / absolute_path(source_file).stem

    def validate(self, source_file: Path | str | None = None) -> None:
        """Raise a user-readable error before touching outputs or spawning."""
        if not self.minic_exe.is_file():
            raise ToolchainError(f"找不到 MiniC 编译器：{self.minic_exe}")
        if not self.ports_file.is_file():
            raise ToolchainError(f"找不到端口目录文件：{self.ports_file}")
        if source_file is not None and not absolute_path(source_file).is_file():
            raise ToolchainError(f"找不到源文件：{absolute_path(source_file)}")

    @staticmethod
    def _remove_outputs(paths: Sequence[Path], *, strict: bool) -> bool:
        """Remove old/partial COE files; optionally turn failures into errors."""
        clean = True
        for target in paths:
            try:
                if target.is_dir():
                    raise ToolchainError(f"输出位置被文件夹占用：{target}")
                if target.exists():
                    target.unlink()
            except ToolchainError:
                if strict:
                    raise
                clean = False
            except OSError as exc:
                if strict:
                    raise ToolchainError(f"无法清理旧产物：{target}\n{_os_error_text(exc)}") from exc
                clean = False
        return clean

    def build(
        self,
        source_file: Path | str,
        output_dir: Path | str | None = None,
        *,
        cancel_event: threading.Event | None = None,
        on_process: Callable[[subprocess.Popen], None] | None = None,
    ) -> BuildResult:
        """Compile one source file to COE images using the real toolchain.

        Existing IDE-generated COE files in the target directory are removed
        first, so a failed or cancelled later run can never expose stale
        images as a new success.  A build counts as successful only when the
        process exits with code 0 *and* both files were recreated non-empty by
        this attempt.  ``cancel_event``/``on_process`` let a background caller
        terminate the real child process without blocking the Tk main loop.
        """
        source = absolute_path(source_file)
        self.validate(source)
        out_dir = (
            absolute_path(output_dir)
            if output_dir is not None
            else self.output_dir_for(source)
        )
        try:
            out_dir.mkdir(parents=True, exist_ok=True)
        except OSError as exc:
            raise ToolchainError(f"无法创建输出目录：{out_dir}\n{_os_error_text(exc)}") from exc

        prgm_coe = out_dir / "prgmip32.coe"
        dmem_coe = out_dir / "dmem32.coe"
        output_paths = (prgm_coe, dmem_coe)
        self._remove_outputs(output_paths, strict=True)

        command = build_command(self.minic_exe, self.ports_file, source, out_dir)
        started_ns = time.time_ns()
        creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        try:
            # The compiler's one-shot pipeline uses the C runtime's tmpfile().
            # A shared system TEMP can be locked down or exhausted (observed
            # on Windows, and it made every --emit-coe fail inside the temp
            # stream stage).  Give each attempt its own writable temp folder
            # inside the output directory and remove it afterwards.  Use a
            # plain inherited-ACL mkdir (not tempfile.mkdtemp, whose restricted
            # permissions can block the child compiler on Windows).
            attempt_tmp: Path | None = None
            for _ in range(16):
                candidate = out_dir / f".minic-tmp-{os.getpid()}-{uuid.uuid4().hex[:10]}"
                try:
                    candidate.mkdir(exist_ok=False)
                except FileExistsError:
                    continue
                attempt_tmp = candidate
                break
            if attempt_tmp is None:
                raise OSError("无法生成唯一的构建临时目录")
        except OSError as exc:
            raise ToolchainError(f"无法创建构建临时目录：{_os_error_text(exc)}") from exc
        child_env = os.environ.copy()
        child_env["TEMP"] = str(attempt_tmp)
        child_env["TMP"] = str(attempt_tmp)
        try:
            try:
                process = subprocess.Popen(
                    command,
                    cwd=str(out_dir),
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    creationflags=creationflags,
                    env=child_env,
                )
            except OSError as exc:
                raise ToolchainError(f"无法启动 MiniC 编译器：{_os_error_text(exc)}") from exc

            if on_process is not None:
                try:
                    on_process(process)
                except Exception:
                    try:
                        process.kill()
                    finally:
                        process.communicate()
                    self._remove_outputs(output_paths, strict=False)
                    raise

            try:
                stdout_bytes, stderr_bytes = process.communicate()
            except BaseException:
                try:
                    process.kill()
                    process.communicate()
                finally:
                    self._remove_outputs(output_paths, strict=False)
                raise
            stdout = decode_tool_output(stdout_bytes or b"")
            stderr = decode_tool_output(stderr_bytes or b"")
            returncode = process.returncode if process.returncode is not None else -1

            if cancel_event is not None and cancel_event.is_set():
                self._remove_outputs(output_paths, strict=False)
                return BuildResult(
                    returncode=returncode,
                    stdout=stdout,
                    stderr=stderr,
                    prgm_coe=prgm_coe,
                    dmem_coe=dmem_coe,
                    success=False,
                    message="构建已取消。",
                    command=tuple(command),
                    cancelled=True,
                )

            # Both final names were deleted immediately before the process
            # started.  In addition to existence/non-empty checks, require a
            # timestamp from this attempt.  The one-second allowance covers
            # file systems with coarser timestamp resolution without letting
            # older files qualify (those were already removed just above).
            fresh_after_ns = started_ns - 1_000_000_000
            art_ok = True
            for artifact in output_paths:
                try:
                    stat = artifact.stat()
                    if not artifact.is_file() or stat.st_size <= 0 or stat.st_mtime_ns < fresh_after_ns:
                        art_ok = False
                        break
                except OSError:
                    art_ok = False
                    break
            success = returncode == 0 and art_ok
            if success:
                message = "构建成功：已生成两份 COE 文件。"
            elif returncode != 0:
                message = f"构建失败：minic.exe 退出码 {returncode}。"
            else:
                message = "构建失败：minic.exe 返回 0，但本次没有生成完整的两份 COE 文件。"
            if not success:
                # Never leave a partial or unexpectedly stale artifact behind
                # to be mistaken for this run's output on a later screen.
                self._remove_outputs(output_paths, strict=False)
            return BuildResult(
                returncode=returncode,
                stdout=stdout,
                stderr=stderr,
                prgm_coe=prgm_coe,
                dmem_coe=dmem_coe,
                success=success,
                message=message,
                command=tuple(command),
            )
        finally:
            shutil.rmtree(attempt_tmp, ignore_errors=True)


def format_command(command: Sequence[str]) -> str:
    """Render a command for display only; execution never uses this string."""
    def quote(part: str) -> str:
        return f'"{part}"' if any(ch.isspace() for ch in part) else part

    return " ".join(quote(part) for part in command)
