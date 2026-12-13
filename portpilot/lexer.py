"""Mask C/C++ comments and literals while retaining offsets for reporting."""

import re
from typing import NamedTuple

_INCLUDE = re.compile(r'^[^\S\n]*#[^\S\n]*(?:include|include_next)[^\S\n]*$', re.M)
_LITERAL = re.compile(
    r'''(?<!\w)(?:u8|[uUL])?R"([^\s()\\]{0,16})\(|(?<!\w)(?:u8|[uUL])?["']|["']'''
)
_SPLICE = re.compile(r"\\\r?\n")
_NUMBER = re.compile(r"(?:\d|\.\d)(?:[\w.]|'(?=\w)|(?<=[eEpP])[+-])*")


class Lexed(NamedTuple):
    code: str
    includes: list[tuple[int, str]]
    strings: list[tuple[int, str]]


def splice(source: str) -> tuple[str, list[tuple[int, int]]]:
    """Return logical source and the original offsets of removed regions."""
    return _SPLICE.sub("", source), [
        (match.start() - removed, removed + len(match.group()))
        for match, removed in _splice_lengths(source)
    ]


def _splice_lengths(source):
    removed = 0
    for match in _SPLICE.finditer(source):
        yield match, removed
        removed += len(match.group())


def lex(source: str) -> Lexed:
    """Consume logical source after backslash-newline splicing."""
    masked = list(source)
    if source.startswith("\ufeff"):
        masked[0] = " "  # UTF-8 BOM: invisible to directives and patterns
    includes = []
    strings = []
    pos = 0
    line_start = 0
    while pos < len(source):
        start = pos
        char = source[pos]
        block_comment = False
        if char == "\n":
            line_start = pos + 1
        if source.startswith("//", pos):
            newline = source.find("\n", pos)
            pos = newline if newline >= 0 else len(source)
        elif source.startswith("/*", pos):
            block_comment = True
            end = source.find("*/", pos + 2)
            pos = end + 2 if end >= 0 else len(source)
        elif char in '<"' and _INCLUDE.fullmatch("".join(masked[line_start:pos])):
            end = source.find(">" if char == "<" else '"', pos + 1)
            if end < 0 or "\n" in source[pos:end]:
                pos += 1
                continue
            includes.append((pos + 1, source[pos + 1:end]))
            pos = end + 1
        else:
            number = _NUMBER.match(source, pos)
            if number and (pos == 0 or not (source[pos - 1].isalnum() or source[pos - 1] == "_")):
                pos = number.end()
                continue
            literal = _LITERAL.match(source, pos)
            if not literal:
                pos += 1
                continue
            content = literal.end()
            if literal.group(1) is not None:
                closing = ")" + literal.group(1) + '"'
                end = source.find(closing, content)
                pos = end + len(closing) if end >= 0 else len(source)
                if end >= 0:
                    strings.append((content, source[content:end]))
            else:
                quote = source[content - 1]
                end = content
                while end < len(source) and source[end] not in (quote, "\n"):
                    end += 2 if source[end] == "\\" else 1
                pos = min(end + (source[end:end + 1] == quote), len(source))
                if quote == '"' and source[end:end + 1] == quote:
                    strings.append((content, source[content:end]))
        for index in range(start, pos):
            if source[index] == "\n" and not block_comment:
                line_start = index + 1
            else:
                # Newlines inside a block comment do not end a preprocessing
                # directive (the comment becomes one space in translation
                # phase 3), so mask them like any other comment byte and
                # keep the directive context alive across the comment.
                masked[index] = " "
    code = "".join(masked)
    return Lexed(code, includes, _merge_adjacent_strings(code, strings))


def _merge_adjacent_strings(code: str, strings: list[tuple[int, str]]) -> list[tuple[int, str]]:
    """Merge C string literals separated only by whitespace/comments.

    Adjacent literals concatenate in C, so "/proc/" "self/status" is one
    path. The merged region keeps the first literal's start offset; a match
    crossing the join reports the first literal's line.
    """
    merged: list[tuple[int, str]] = []
    for start, content in strings:
        if merged:
            prev_start, prev_content = merged[-1]
            gap = code[prev_start + len(prev_content):start]
            if gap.strip() == "":
                merged[-1] = (prev_start, prev_content + content)
                continue
        merged.append((start, content))
    return merged
