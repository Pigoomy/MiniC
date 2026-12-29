"""Pure editing rules used by the code editor and its unit tests."""

from __future__ import annotations

from .analysis import lex_code


INDENT_WIDTH = 4
BRACKET_PAIRS = {"(": ")", "[": "]", "{": "}"}
BRACKET_CHARS = frozenset("()[]{}")
OPENERS = frozenset(BRACKET_PAIRS)
CLOSERS = frozenset(BRACKET_PAIRS.values())


def find_bracket_match(text: str, cursor_offset: int) -> tuple[int, int] | None:
    """Return the (opener, closer) absolute offsets of the bracket at cursor.

    A cursor directly before a bracket or directly after it is considered
    adjacent.  Brackets inside line or block comments are ignored because we
    only inspect punctuation tokens from the MiniC code scanner.
    """
    n = len(text)
    if 0 <= cursor_offset < n and text[cursor_offset] in BRACKET_CHARS:
        position = cursor_offset
    elif 0 < cursor_offset <= n and text[cursor_offset - 1] in BRACKET_CHARS:
        position = cursor_offset - 1
    else:
        return None

    bracket = text[position]
    tokens = lex_code(text)
    token_index = None
    for index, token in enumerate(tokens):
        if token.start == position and token.kind == "punct" and token.text == bracket:
            token_index = index
            break
    if token_index is None:
        return None

    # Use a full mixed-bracket stack so that crossed pairs such as "([)]"
    # are reported as unmatched rather than highlighted misleadingly.
    if bracket in OPENERS:
        stack = [bracket]
        for token in tokens[token_index + 1:]:
            if token.kind != "punct" or token.text not in BRACKET_CHARS:
                continue
            if token.text in OPENERS:
                stack.append(token.text)
            else:
                if not stack or BRACKET_PAIRS[stack[-1]] != token.text:
                    return None
                stack.pop()
                if not stack:
                    return position, token.start
        return None

    stack = [bracket]
    for token in reversed(tokens[:token_index]):
        if token.kind != "punct" or token.text not in BRACKET_CHARS:
            continue
        if token.text in CLOSERS:
            stack.append(token.text)
        else:
            if not stack or BRACKET_PAIRS[token.text] != stack[-1]:
                return None
            stack.pop()
            if not stack:
                return token.start, position
    return None


def leading_whitespace(prefix: str) -> str:
    """Return the leading spaces/tabs of a text line prefix."""
    end = 0
    while end < len(prefix) and prefix[end] in " \t":
        end += 1
    return prefix[:end]


def dedent_whitespace(whitespace: str, width: int = INDENT_WIDTH) -> str:
    """Remove one indentation level from a whitespace-only string."""
    if whitespace.endswith("\t"):
        return whitespace[:-1]
    removable = min(width, len(whitespace) - len(whitespace.rstrip(" ")))
    return whitespace[: len(whitespace) - removable] if removable else whitespace


def indent_for_enter(line_prefix: str, line_suffix: str, width: int = INDENT_WIDTH) -> str:
    """Choose the whitespace for a new line after pressing Enter.

    * after an opening brace, add one level;
    * when Enter is pressed in front of an existing closing brace, the new
      closing-brace line is dedented by one level (this makes an auto-inserted
      pair behave like PyCharm);
    * otherwise keep the current line's leading whitespace.
    """
    base = leading_whitespace(line_prefix)
    before = line_prefix.rstrip(" \t")
    if before.endswith("{"):
        return base + " " * width
    if line_suffix.lstrip(" \t").startswith("}"):
        return dedent_whitespace(base, width)
    return base


def dedent_only_whitespace_prefix(prefix: str, width: int = INDENT_WIDTH) -> str:
    """Prefix to use before typing ``}`` on a whitespace-only line."""
    if prefix.strip(" \t") != "":
        return prefix
    return dedent_whitespace(prefix, width)
