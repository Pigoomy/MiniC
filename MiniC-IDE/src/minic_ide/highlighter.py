"""MiniC syntax colouring: a small visual tokenizer, not a compiler.

MiniC differs from standard C in ways that matter for highlighting: it has
``>>>``, ``$port`` volatile accesses, no strings/char literals and only a
small keyword set.  The pure ``tokenize_mini_c`` function is deliberately free
of Tk so it can be unit-tested directly; ``MiniCHighlighter`` only paints the
returned character spans on a Text widget.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Iterable

from .analysis import AnalysisResult, analyze_mini_c
from .theme import COLORS


KEYWORDS = frozenset(
    "void int short char if else while break continue return".split()
)
MULTI_AND_SINGLE_OPERATORS = (
    ">>>", "<<", ">>", "++", "--", "==", "!=", "<=", ">=", "&&", "||",
    "+", "-", "*", "/", "%", "=", "!", "~", "&", "^", "|", "<", ">",
)
HEX_DIGITS = frozenset("0123456789abcdefABCDEF")
SYNTAX_TAGS = ("comment", "keyword", "number", "operator", "port")
SEMANTIC_TAGS = ("function", "global_var")


@dataclass(frozen=True)
class TokenSpan:
    """Half-open character offsets into the whole document (0-based)."""

    start: int
    end: int
    kind: str


@dataclass(frozen=True)
class PortInfo:
    """One row from the compiler's standard port catalogue."""

    name: str
    address: int
    width: int
    access: str

    @property
    def access_label(self) -> str:
        return {"r": "只读", "w": "只写", "rw": "读写"}.get(self.access.lower(), self.access)


def _is_digit(character: str) -> bool:
    return "0" <= character <= "9"


def _is_ident_start(character: str) -> bool:
    return character == "_" or ("A" <= character <= "Z") or ("a" <= character <= "z")


def _is_ident_char(character: str) -> bool:
    return _is_ident_start(character) or _is_digit(character)


def load_port_catalog(path: Path | str) -> tuple[PortInfo, ...]:
    """Read full NAME ADDRESS WIDTH ACCESS rows from the standard catalogue."""
    ports: list[PortInfo] = []
    text = Path(path).read_text(encoding="utf-8-sig")
    for raw_line in text.splitlines():
        line = raw_line.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) >= 4 and _is_ident_start(parts[0][0]) and all(
            _is_ident_char(ch) for ch in parts[0]
        ):
            try:
                address = int(parts[1], 0)
                width = int(parts[2], 0)
            except ValueError:
                continue
            ports.append(PortInfo(parts[0], address, width, parts[3].lower()))
    return tuple(ports)


def load_port_names(path: Path | str) -> frozenset[str]:
    """Read just the port names (kept as the small public helper from V0.3)."""
    return frozenset(port.name for port in load_port_catalog(path))


def _number_end(text: str, start: int) -> int:
    length = len(text)
    if (
        start + 1 < length
        and text[start] == "0"
        and text[start + 1] in "xX"
        and start + 2 < length
        and text[start + 2] in HEX_DIGITS
    ):
        end = start + 2
        while end < length and text[end] in HEX_DIGITS:
            end += 1
        return end
    end = start
    while end < length and _is_digit(text[end]):
        end += 1
    return end


def tokenize_mini_c(text: str, port_names: Iterable[str] = ()) -> list[TokenSpan]:
    """Return non-overlapping coloured spans for a MiniC document.

    Only complete comments, valid keyword tokens, number-looking runs,
    operators and catalogue port accesses receive a span.  Everything else
    stays in the editor's default foreground; this function never reports
    errors and never rejects a document.
    """
    ports = frozenset(port_names)
    spans: list[TokenSpan] = []
    i = 0
    length = len(text)
    while i < length:
        character = text[i]

        if text.startswith("//", i):
            end = text.find("\n", i + 2)
            if end < 0:
                end = length
            spans.append(TokenSpan(i, end, "comment"))
            i = end
            continue

        if text.startswith("/*", i):
            closing = text.find("*/", i + 2)
            end = closing + 2 if closing >= 0 else length
            spans.append(TokenSpan(i, end, "comment"))
            i = end
            continue

        if character == "$":
            # Known symbol port, e.g. $LED_LOW, gets one purple span.
            if i + 1 < length and _is_ident_start(text[i + 1]):
                end = i + 2
                while end < length and _is_ident_char(text[end]):
                    end += 1
                if text[i + 1:end] in ports:
                    spans.append(TokenSpan(i, end, "port"))
                    i = end
                    continue
            # Numeric volatile access such as $0xfffffc60 (or $123).
            if i + 1 < length and _is_digit(text[i + 1]):
                end = _number_end(text, i + 1)
                spans.append(TokenSpan(i, end, "port"))
                i = end
                continue
            spans.append(TokenSpan(i, i + 1, "operator"))
            i += 1
            continue

        if _is_digit(character):
            end = _number_end(text, i)
            spans.append(TokenSpan(i, end, "number"))
            i = end
            continue

        if _is_ident_start(character):
            end = i + 1
            while end < length and _is_ident_char(text[end]):
                end += 1
            if text[i:end] in KEYWORDS:
                spans.append(TokenSpan(i, end, "keyword"))
            i = end
            continue

        matched_operator = None
        for operator in MULTI_AND_SINGLE_OPERATORS:
            if text.startswith(operator, i):
                matched_operator = operator
                break
        if matched_operator is not None:
            spans.append(TokenSpan(i, i + len(matched_operator), "operator"))
            i += len(matched_operator)
            continue

        # Whitespace, punctuation, and malformed characters stay unstyled.
        i += 1
    return spans


class MiniCHighlighter:
    """Apply the pure tokenizer's spans as text tags with idle-time batching."""

    def __init__(self, editor, port_names: Iterable[str] = ()) -> None:
        self.editor = editor
        self.text = editor.text
        self.port_names = frozenset(port_names)
        self.on_analysis_updated: Callable[[AnalysisResult], None] | None = None
        self.analysis = AnalysisResult()
        self._syntax_spans: list[TokenSpan] = []
        self._job: str | None = None
        self._destroyed = False
        self._configure_tags()
        self.text.bind("<<Modified>>", self._schedule, add="+")
        self.text.bind("<Destroy>", self._on_destroy, add="+")
        self.apply_highlight()

    def _configure_tags(self) -> None:
        self.text.tag_configure("comment", foreground=COLORS["comment"])
        self.text.tag_configure("keyword", foreground=COLORS["keyword"])
        self.text.tag_configure("number", foreground=COLORS["number"])
        self.text.tag_configure("operator", foreground=COLORS["operator"])
        self.text.tag_configure("port", foreground=COLORS["port"])
        self.text.tag_configure("function", foreground=COLORS["function"])
        self.text.tag_configure("global_var", foreground=COLORS["global_var"])
        # Keep the full-line background behind syntax foregrounds.
        self.text.tag_lower("current_line")

    def _schedule(self, _event=None) -> None:
        if self._destroyed:
            return
        if self._job is not None:
            try:
                self.text.after_cancel(self._job)
            except Exception:
                pass
        self._job = self.text.after(20, self.apply_highlight)

    def _on_destroy(self, event) -> None:
        if event.widget is not self.text:
            return
        self._destroyed = True
        if self._job is not None:
            try:
                self.text.after_cancel(self._job)
            except Exception:
                pass
            self._job = None

    def set_port_names(self, port_names: Iterable[str]) -> None:
        """Use a new port catalogue (after the toolchain settings change)."""
        self.port_names = frozenset(port_names)
        self.apply_highlight()

    def token_at_offset(self, offset: int) -> TokenSpan | None:
        """Return the syntax span under a character offset (for hover hints)."""
        for span in self._syntax_spans:
            if span.start <= offset < span.end:
                return span
            if span.start > offset:
                break
        return None

    def apply_highlight(self) -> None:
        """Recompute all coloured spans; safe to call directly in tests."""
        if self._destroyed:
            return
        if self._job is not None:
            try:
                self.text.after_cancel(self._job)
            except Exception:
                pass
            self._job = None
        for tag in (*SYNTAX_TAGS, *SEMANTIC_TAGS):
            self.text.tag_remove(tag, "1.0", "end")
        content = self.text.get("1.0", "end-1c")
        spans = tokenize_mini_c(content, self.port_names)
        self._syntax_spans = spans
        for span in spans:
            start = f"1.0 + {span.start} chars"
            end = f"1.0 + {span.end} chars"
            self.text.tag_add(span.kind, start, end)
        analysis = analyze_mini_c(content)
        self.analysis = analysis
        for semantic in analysis.semantic_spans:
            start = f"1.0 + {semantic.start} chars"
            end = f"1.0 + {semantic.end} chars"
            self.text.tag_add(semantic.kind, start, end)
        if self.on_analysis_updated is not None:
            self.on_analysis_updated(analysis)
