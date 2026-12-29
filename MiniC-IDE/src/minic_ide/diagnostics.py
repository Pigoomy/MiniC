"""Turn MiniC's plain-text diagnostics into clickable problem entries.

The compiler is the authority on whether a program is valid.  This parser only
recognises the location-bearing lines it prints; every unrecognised line stays
untouched in the raw build output shown by the IDE.
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from pathlib import Path


_ANSI_RE = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]")
# Source paths on Windows start with a drive colon, so the file part cannot be
# split at the first colon.  Match the final-looking :line:column: sequence.
_LOCATION_RE = re.compile(
    r"^(?P<file>.+?):(?P<line>\d+):(?P<column>\d+):\s*(?P<body>.+?)\s*$"
)
_RULE_RE = re.compile(
    r"^(?P<severity>fatal error|error|warning|note|info)\s*\[(?P<code>[^\]]+)\]\s*:\s*(?P<message>.+)$",
    re.IGNORECASE,
)

# (regular expression for the start of the message, category, severity)
_PREFIX_RULES: tuple[tuple[re.Pattern[str], str, str], ...] = (
    (re.compile(r"^lexical error\s*:\s*(?P<message>.+)$", re.IGNORECASE), "词法", "error"),
    (re.compile(r"^syntax error(?:\s*[:,]\s*|\s*:\s*|\s+)(?P<message>.+)$", re.IGNORECASE), "语法", "error"),
    (re.compile(r"^(?:assembly|assembler) error\s*:\s*(?P<message>.+)$", re.IGNORECASE), "汇编", "error"),
    (re.compile(r"^link(?:er)? error\s*:\s*(?P<message>.+)$", re.IGNORECASE), "链接", "error"),
    (re.compile(r"^warning\s*:\s*(?P<message>.+)$", re.IGNORECASE), "编译器", "warning"),
    (re.compile(r"^(?:fatal )?error\s*:\s*(?P<message>.+)$", re.IGNORECASE), "编译器", "error"),
)


@dataclass(frozen=True)
class Problem:
    """One compiler diagnostic with a source location."""

    file: Path
    line: int
    column: int
    severity: str  # "error" | "warning" | "info"
    category: str  # 词法 / 语法 / 语义 / 汇编 / 链接 / 编译器
    code: str  # rule id such as SS-FUNC-02, or an empty string
    message: str
    raw: str

    @property
    def level_label(self) -> str:
        return {"error": "错误", "warning": "警告", "info": "提示"}.get(self.severity, "错误")

    @property
    def description(self) -> str:
        prefix = f"[{self.code}] " if self.code else ""
        return f"{self.category}  {prefix}{self.message}"

    @property
    def location_label(self) -> str:
        return f"{self.file.name}:{self.line}:{self.column}"


def _classify(severity_text: str) -> str:
    lowered = severity_text.lower()
    if lowered.startswith("warning"):
        return "warning"
    if lowered in {"note", "info"}:
        return "info"
    return "error"


def parse_problems(text: str, base_dir: Path | str | None = None) -> list[Problem]:
    """Extract all ``file:line:column: message`` diagnostics from tool text.

    Parsing is intentionally forgiving.  Lines without a usable location are
    ignored here and remain visible verbatim in the Build Output tab.  Both
    stderr and stdout may be passed; they share the same recognised formats.
    """
    base = Path(base_dir) if base_dir is not None else None
    problems: list[Problem] = []
    for raw_line in text.replace("\r\n", "\n").replace("\r", "\n").split("\n"):
        line_text = _ANSI_RE.sub("", raw_line).strip()
        if not line_text:
            continue
        match = _LOCATION_RE.match(line_text)
        if match is None:
            continue
        line_number = int(match.group("line"))
        column_number = int(match.group("column"))
        if line_number < 1 or column_number < 1:
            continue

        body = match.group("body").strip()
        severity = "error"
        category = "编译器"
        code = ""
        message = body

        rule_match = _RULE_RE.match(body)
        if rule_match is not None:
            severity = _classify(rule_match.group("severity"))
            code = rule_match.group("code").strip()
            message = rule_match.group("message").strip()
            category = "语义"
        else:
            for pattern, prefix_category, prefix_severity in _PREFIX_RULES:
                prefix_match = pattern.match(body)
                if prefix_match is not None:
                    category = prefix_category
                    severity = prefix_severity
                    message = prefix_match.group("message").strip()
                    break

        file_text = match.group("file").strip().strip('"')
        file_path = Path(file_text)
        if not file_path.is_absolute() and base is not None:
            file_path = (base / file_path).resolve()
        problems.append(
            Problem(
                file=file_path,
                line=line_number,
                column=column_number,
                severity=severity,
                category=category,
                code=code,
                message=message,
                raw=line_text,
            )
        )
    return problems
