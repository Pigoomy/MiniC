"""Current-file plain-text search and replace helpers (no regex UI needed)."""

from __future__ import annotations

import re


def find_matches(
    text: str,
    query: str,
    *,
    case_sensitive: bool = False,
    whole_word: bool = False,
) -> list[tuple[int, int]]:
    """Return non-overlapping ``(start, end)`` character offsets for query."""
    if not query:
        return []
    pattern = re.escape(query)
    if whole_word:
        pattern = r"(?<![A-Za-z0-9_])" + pattern + r"(?![A-Za-z0-9_])"
    flags = 0 if case_sensitive else re.IGNORECASE
    return [(match.start(), match.end()) for match in re.finditer(pattern, text, flags)]


def replace_all_text(
    text: str,
    query: str,
    replacement: str,
    *,
    case_sensitive: bool = False,
    whole_word: bool = False,
) -> tuple[str, int]:
    """Replace every match and return ``(new_text, replacement_count)``."""
    matches = find_matches(
        text, query, case_sensitive=case_sensitive, whole_word=whole_word
    )
    if not matches:
        return text, 0
    pieces: list[str] = []
    cursor = 0
    for start, end in matches:
        pieces.append(text[cursor:start])
        pieces.append(replacement)
        cursor = end
    pieces.append(text[cursor:])
    return "".join(pieces), len(matches)
