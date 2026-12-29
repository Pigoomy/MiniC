"""Launch the MiniC IDE from a source checkout (no installation required)."""

from __future__ import annotations

import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parent
SRC = ROOT / "src"
if str(SRC) not in sys.path:
    sys.path.insert(0, str(SRC))

from minic_ide.app import main  # noqa: E402  (path setup must come first)


if __name__ == "__main__":
    main()
