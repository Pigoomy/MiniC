"""Background build job used by the Tk main window.

Only the worker thread calls the blocking Toolchain method.  The UI polls
``done`` from a Tk ``after`` callback, so no worker ever touches a Tk widget.
"""

from __future__ import annotations

import threading
import time
from pathlib import Path

from .toolchain import BuildResult, Toolchain


class BuildJob:
    """Run one build attempt with cooperative cancellation support."""

    def __init__(
        self,
        toolchain: Toolchain,
        source_file: Path | str,
        output_dir: Path | str | None = None,
    ) -> None:
        self.toolchain = toolchain
        self.source_file = Path(source_file)
        self.output_dir = Path(output_dir) if output_dir is not None else None
        self.cancel_event = threading.Event()
        self.done_event = threading.Event()
        self._process = None
        self._lock = threading.Lock()
        self._started = False
        self.result: BuildResult | None = None
        self.error: BaseException | None = None
        self.elapsed = 0.0
        self._thread = threading.Thread(target=self._run, name="minic-build", daemon=True)

    @property
    def done(self) -> bool:
        return self.done_event.is_set()

    @property
    def started(self) -> bool:
        return self._started

    def start(self) -> "BuildJob":
        if self._started:
            raise RuntimeError("BuildJob can only be started once")
        self._started = True
        self._thread.start()
        return self

    def cancel(self) -> None:
        """Ask the worker to stop, then kill its live child process if any."""
        self.cancel_event.set()
        with self._lock:
            process = self._process
        if process is not None:
            try:
                if process.poll() is None:
                    process.kill()
            except OSError:
                # The process may have exited between poll() and kill().
                pass

    def _on_process(self, process) -> None:
        with self._lock:
            self._process = process
            cancelled = self.cancel_event.is_set()
        if cancelled:
            try:
                if process.poll() is None:
                    process.kill()
            except OSError:
                pass

    def _run(self) -> None:
        started = time.perf_counter()
        try:
            self.result = self.toolchain.build(
                self.source_file,
                self.output_dir,
                cancel_event=self.cancel_event,
                on_process=self._on_process,
            )
        except Exception as exc:  # delivered to the UI thread for display
            self.error = exc
        finally:
            self.elapsed = time.perf_counter() - started
            self.done_event.set()

    def join(self, timeout: float | None = None) -> bool:
        """Wait for completion (used in tests and when closing the window)."""
        if not self._started:
            return True
        self._thread.join(timeout)
        return not self._thread.is_alive()
