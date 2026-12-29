"""Lightweight, conservative MiniC structure analysis for the editor.

This is deliberately *not* a second compiler.  It recognises only shapes the
MiniC grammar makes unambiguous enough for visual aids:

* top-level function prototypes / definitions and top-level objects;
* references to those function names and non-shadowed global objects;
* foldable top-level functions and multi-line block comments.

Anything it cannot recognise is simply left unstyled; the real ``minic.exe``
remains the authority for validity and diagnostics.
"""

from __future__ import annotations

from dataclasses import dataclass


KEYWORDS = frozenset("void int short char if else while break continue return".split())
_FUNCTION_TYPES = frozenset({"void", "int", "short", "char"})
_LOCAL_TYPES = frozenset({"int", "short", "char"})
_OPERATORS = (
    ">>>", "<<", ">>", "++", "--", "==", "!=", "<=", ">=", "&&", "||",
    "+", "-", "*", "/", "%", "=", "!", "~", "&", "^", "|", "<", ">",
)
_PUNCTUATION = frozenset("(){}[];,")
_HEX_DIGITS = frozenset("0123456789abcdefABCDEF")


@dataclass(frozen=True)
class CodeToken:
    kind: str  # ident | keyword | number | operator | punct | port
    text: str
    start: int
    end: int


@dataclass(frozen=True)
class SemanticSpan:
    start: int
    end: int
    kind: str  # function | global_var


@dataclass(frozen=True)
class SymbolInfo:
    name: str
    kind: str  # function | global
    signature: str
    line: int  # 1-based location of the name
    column: int  # 1-based column of the name
    end_line: int | None = None  # closing brace line for function definitions
    is_definition: bool = True


@dataclass(frozen=True)
class FoldRegion:
    start_line: int
    end_line: int
    kind: str  # function | comment
    name: str

    def key(self) -> tuple[str, int, int, str]:
        return (self.kind, self.start_line, self.end_line, self.name)


@dataclass(frozen=True)
class AnalysisResult:
    functions: tuple[SymbolInfo, ...] = ()
    globals: tuple[SymbolInfo, ...] = ()
    folds: tuple[FoldRegion, ...] = ()
    semantic_spans: tuple[SemanticSpan, ...] = ()

    @property
    def symbols(self) -> tuple[SymbolInfo, ...]:
        return self.functions + self.globals


def _is_digit(ch: str) -> bool:
    return "0" <= ch <= "9"


def _is_ident_start(ch: str) -> bool:
    return ch == "_" or ("A" <= ch <= "Z") or ("a" <= ch <= "z")


def _is_ident_char(ch: str) -> bool:
    return _is_ident_start(ch) or _is_digit(ch)


def _number_end(text: str, start: int) -> int:
    length = len(text)
    if (
        start + 1 < length
        and text[start] == "0"
        and text[start + 1] in "xX"
        and start + 2 < length
        and text[start + 2] in _HEX_DIGITS
    ):
        end = start + 2
        while end < length and text[end] in _HEX_DIGITS:
            end += 1
        return end
    end = start
    while end < length and _is_digit(text[end]):
        end += 1
    return end


def lex_code(text: str) -> list[CodeToken]:
    """Tokenise code (whitespace and comments dropped) for structural hints."""
    tokens: list[CodeToken] = []
    i = 0
    length = len(text)
    while i < length:
        ch = text[i]
        if ch.isspace():
            i += 1
            continue
        if text.startswith("//", i):
            end = text.find("\n", i + 2)
            i = length if end < 0 else end
            continue
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            i = length if end < 0 else end + 2
            continue
        if ch == "$":
            if i + 1 < length and _is_ident_start(text[i + 1]):
                end = i + 2
                while end < length and _is_ident_char(text[end]):
                    end += 1
                tokens.append(CodeToken("port", text[i:end], i, end))
                i = end
                continue
            if i + 1 < length and _is_digit(text[i + 1]):
                end = _number_end(text, i + 1)
                tokens.append(CodeToken("port", text[i:end], i, end))
                i = end
                continue
            tokens.append(CodeToken("operator", ch, i, i + 1))
            i += 1
            continue
        if _is_digit(ch):
            end = _number_end(text, i)
            tokens.append(CodeToken("number", text[i:end], i, end))
            i = end
            continue
        if _is_ident_start(ch):
            end = i + 1
            while end < length and _is_ident_char(text[end]):
                end += 1
            word = text[i:end]
            tokens.append(CodeToken("keyword" if word in KEYWORDS else "ident", word, i, end))
            i = end
            continue
        matched = None
        for operator in _OPERATORS:
            if text.startswith(operator, i):
                matched = operator
                break
        if matched is not None:
            tokens.append(CodeToken("operator", matched, i, i + len(matched)))
            i += len(matched)
            continue
        if ch in _PUNCTUATION:
            tokens.append(CodeToken("punct", ch, i, i + 1))
        i += 1
    return tokens


def _line_col(text: str, offset: int) -> tuple[int, int]:
    safe = max(0, min(offset, len(text)))
    line = text.count("\n", 0, safe) + 1
    last_newline = text.rfind("\n", 0, safe)
    return line, safe - last_newline


def _line_of_offset(text: str, offset: int) -> int:
    return _line_col(text, offset)[0]


def _delimiter_pairs(tokens: list[CodeToken]) -> dict[int, int]:
    pairs: dict[int, int] = {}
    stacks: dict[str, list[int]] = {"(": [], "[": [], "{": []}
    closers = {")": "(", "]": "[", "}": "{"}
    for index, token in enumerate(tokens):
        if token.kind != "punct":
            continue
        if token.text in stacks:
            stacks[token.text].append(index)
        elif token.text in closers:
            stack = stacks[closers[token.text]]
            if stack:
                opener = stack.pop()
                pairs[opener] = index
                pairs[index] = opener
    return pairs


def _params_text(text: str, tokens: list[CodeToken], open_index: int, close_index: int) -> str:
    raw_start = tokens[open_index].end
    raw_end = tokens[close_index].start
    return " ".join(text[raw_start:raw_end].split())


def _collect_local_names(tokens: list[CodeToken], first: int, close_brace: int) -> set[str]:
    """Read the declaration prefix of a function body exactly like MiniC."""
    names: set[str] = set()
    i = first
    while i < close_brace:
        token = tokens[i]
        if token.kind != "keyword" or token.text not in _LOCAL_TYPES:
            break
        j = i + 1
        if j >= close_brace or tokens[j].kind != "ident":
            break
        name = tokens[j].text
        j += 1
        if j < close_brace and tokens[j].text == "[":
            if (
                j + 2 < close_brace
                and tokens[j + 1].kind == "number"
                and tokens[j + 2].text == "]"
            ):
                j += 3
            else:
                break
        if j >= close_brace or tokens[j].text != ";":
            break
        names.add(name)
        i = j + 1
    return names


def _comment_folds(text: str) -> list[FoldRegion]:
    regions: list[FoldRegion] = []
    i = 0
    n = len(text)
    while i < n:
        if text.startswith("//", i):
            end = text.find("\n", i + 2)
            i = n if end < 0 else end
            continue
        if text.startswith("/*", i):
            closing = text.find("*/", i + 2)
            end = n if closing < 0 else closing + 2
            start_line = _line_of_offset(text, i)
            end_line = _line_of_offset(text, max(i, end - 1))
            if end_line > start_line:
                regions.append(FoldRegion(start_line, end_line, "comment", "/* ... */"))
            i = end
            continue
        i += 1
    return regions


def analyze_mini_c(text: str) -> AnalysisResult:
    """Return conservative symbols, fold regions and semantic spans."""
    tokens = lex_code(text)
    n = len(tokens)
    pairs = _delimiter_pairs(tokens)

    depth_before: list[int] = []
    depth = 0
    for token in tokens:
        depth_before.append(depth)
        if token.text == "{":
            depth += 1
        elif token.text == "}":
            depth = max(0, depth - 1)

    functions: list[SymbolInfo] = []
    globals_: list[SymbolInfo] = []
    folds: list[FoldRegion] = []
    excluded_param_tokens: set[int] = set()
    # (first token index in body, closing brace index, shadowed object names)
    bodies: list[tuple[int, int, set[str]]] = []
    function_body_opens: set[int] = set()
    function_names: set[str] = set()
    global_names: set[str] = set()

    def at_top_level_start(index: int) -> bool:
        if depth_before[index] != 0:
            return False
        if index == 0:
            return True
        return tokens[index - 1].text in {";", "}"}

    i = 0
    while i < n:
        token = tokens[i]
        if not (
            token.kind == "keyword"
            and token.text in _FUNCTION_TYPES
            and at_top_level_start(i)
        ):
            i += 1
            continue
        if i + 1 >= n or tokens[i + 1].kind != "ident":
            i += 1
            continue
        name_token = tokens[i + 1]
        after_name = i + 2
        if after_name >= n:
            break

        # Function prototype or definition: type name ( parameter-clause ) ...
        if tokens[after_name].text == "(":
            close_paren = pairs.get(after_name)
            if close_paren is None:
                i += 1
                continue
            after_paren = close_paren + 1
            params_text = _params_text(text, tokens, after_name, close_paren)
            signature = f"{token.text} {name_token.text}({params_text})"
            name_line, name_column = _line_col(text, name_token.start)
            if after_paren < n and tokens[after_paren].text == ";":
                functions.append(
                    SymbolInfo(
                        name_token.text, "function", signature, name_line, name_column,
                        None, False,
                    )
                )
                function_names.add(name_token.text)
                excluded_param_tokens.update(range(after_name + 1, close_paren))
                i = after_paren + 1
                continue
            if (
                after_paren < n
                and tokens[after_paren].text == "{"
                and after_paren in pairs
            ):
                close_brace = pairs[after_paren]
                functions.append(
                    SymbolInfo(
                        name_token.text, "function", signature, name_line, name_column,
                        _line_col(text, tokens[close_brace].start)[0], True,
                    )
                )
                function_names.add(name_token.text)
                excluded_param_tokens.update(range(after_name + 1, close_paren))
                param_names: set[str] = set()
                function_body_opens.add(after_paren)
                for k in range(after_name + 1, close_paren):
                    if (
                        tokens[k].kind == "keyword"
                        and tokens[k].text in _LOCAL_TYPES
                        and k + 1 < close_paren
                        and tokens[k + 1].kind == "ident"
                    ):
                        param_names.add(tokens[k + 1].text)
                locals_ = _collect_local_names(tokens, after_paren + 1, close_brace)
                bodies.append((after_paren, close_brace, param_names | locals_))
                start_line = _line_col(text, token.start)[0]
                end_line = _line_col(text, tokens[close_brace].start)[0]
                if end_line > start_line:
                    folds.append(FoldRegion(start_line, end_line, "function", name_token.text))
                i = close_brace + 1
                continue
            i += 1
            continue

        # Global scalar or array object.
        if tokens[after_name].text == ";":
            name_line, name_column = _line_col(text, name_token.start)
            globals_.append(
                SymbolInfo(name_token.text, "global", f"{token.text} {name_token.text}", name_line, name_column)
            )
            global_names.add(name_token.text)
            i = after_name + 1
            continue
        if tokens[after_name].text == "[":
            if (
                after_name + 3 < n
                and tokens[after_name + 1].kind == "number"
                and tokens[after_name + 2].text == "]"
                and tokens[after_name + 3].text == ";"
            ):
                name_line, name_column = _line_col(text, name_token.start)
                globals_.append(
                    SymbolInfo(
                        name_token.text,
                        "global",
                        f"{token.text} {name_token.text}[{tokens[after_name + 1].text}]",
                        name_line,
                        name_column,
                    )
                )
                global_names.add(name_token.text)
                i = after_name + 4
                continue
        i += 1

    def shadowed_at(index: int) -> set[str] | None:
        for open_body, close_body, shadowed in bodies:
            if open_body < index < close_body:
                return shadowed
        return None

    semantic_spans: list[SemanticSpan] = []
    for index, token in enumerate(tokens):
        if token.kind != "ident" or index in excluded_param_tokens:
            continue
        next_text = tokens[index + 1].text if index + 1 < n else ""
        if token.text in function_names and next_text == "(":
            semantic_spans.append(SemanticSpan(token.start, token.end, "function"))
            continue
        if token.text in global_names:
            shadowed = shadowed_at(index)
            if shadowed is not None and token.text in shadowed:
                continue
            semantic_spans.append(SemanticSpan(token.start, token.end, "global_var"))

    # Nested multi-line brace blocks (if / while / ...) can be folded too.
    # The outermost function body is already represented by its header fold.
    block_folds: list[FoldRegion] = []
    for opener, closer in pairs.items():
        if opener > closer or tokens[opener].text != "{" or opener in function_body_opens:
            continue
        start_line = _line_of_offset(text, tokens[opener].start)
        end_line = _line_of_offset(text, tokens[closer].start)
        if end_line > start_line:
            block_folds.append(FoldRegion(start_line, end_line, "block", "{ ... }"))
    all_folds = list(folds) + block_folds + _comment_folds(text)
    all_folds.sort(key=lambda region: (region.start_line, region.end_line, region.kind))
    return AnalysisResult(
        functions=tuple(functions),
        globals=tuple(globals_),
        folds=tuple(all_folds),
        semantic_spans=tuple(semantic_spans),
    )
