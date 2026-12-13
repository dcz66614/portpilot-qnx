"""Load scan rules and produce deterministic, source-positioned findings."""

from bisect import bisect_right
from dataclasses import dataclass, field
import json
import os
from pathlib import Path
import re

from .lexer import lex, splice

SEVERITIES = ("blocker", "warning", "info")
C_SUFFIXES = {".c", ".h", ".cpp", ".cc", ".cxx", ".hpp", ".hh"}
SKIP_DIRS = {".git", ".agents", ".codex", ".aws", "build", "_build", "builds",
             "out", "dist", "CMakeFiles", "__pycache__", "node_modules"}
SCOPES = {"code", "include", "literal", "build"}


@dataclass(frozen=True)
class Rule:
    id: str
    severity: str
    category: str
    patterns: list[str]
    title: str
    why: str
    fix: str
    confidence: str
    reference: str
    scopes: list[str] = field(default_factory=lambda: ["code"])
    compiled: tuple[re.Pattern, ...] = field(init=False, repr=False)

    def __post_init__(self):
        if self.severity not in SEVERITIES or self.confidence not in {"high", "medium"}:
            raise ValueError(f"Invalid severity or confidence for {self.id}")
        if not self.scopes or not set(self.scopes) <= SCOPES or not self.patterns:
            raise ValueError(f"Invalid patterns or scopes for {self.id}")
        object.__setattr__(self, "compiled", tuple(re.compile(p, re.M) for p in self.patterns))


def load_rules() -> list[Rule]:
    data = json.loads(Path(__file__).with_name("rules.json").read_text(encoding="utf-8"))
    rules = [Rule(**record) for record in data]
    if len({rule.id for rule in rules}) != len(rules):
        raise ValueError("Duplicate rule ID")
    return rules


@dataclass(frozen=True)
class Finding:
    file: str
    line: int
    rule_id: str
    matched_text: str
    severity: str


def _is_member_access(code: str, pos: int) -> bool:
    """True when the identifier at pos is reached through . or -> (incl. .* / ->*).

    Comments and strings are already masked to spaces, so walking back over
    whitespace finds the preceding significant token: `obj. /*x*/ clone()`
    is a member call, `::epoll_wait()` is a qualified call, and `x > f()`
    is a comparison — only the first is excluded.
    """
    i = pos - 1
    while i >= 0 and code[i] in " \t\r\n\f\v":
        i -= 1
    if i < 0:
        return False
    if code[i] == "*":
        i -= 1
        while i >= 0 and code[i] in " \t\r\n\f\v":
            i -= 1
        if i < 0:
            return False
    if code[i] == ".":
        return True
    if code[i] == ">":
        j = i - 1
        while j >= 0 and code[j] in " \t\r\n\f\v":
            j -= 1
        return j >= 0 and code[j] == "-"
    return False


def _mask_cmake(text: str) -> str:
    """Mask CMake comments: line comments, bracket comments, quoted #."""
    out = list(text)
    i, n = 0, len(text)
    while i < n:
        if text.startswith("#[", i):
            j = i + 2
            while j < n and text[j] == "=":
                j += 1
            if j < n and text[j] == "[":
                closing = "]" + "=" * (j - i - 2) + "]"
                end = text.find(closing, j + 1)
                end = n if end < 0 else end + len(closing)
                for k in range(i, end):
                    if out[k] != "\n":
                        out[k] = " "
                i = end
                continue
        if text[i] == '"':
            i += 1
            while i < n and text[i] != '"':
                i += 2 if text[i] == "\\" else 1
            i += 1
            continue
        if text[i] == "#":
            while i < n and text[i] != "\n":
                out[i] = " "
                i += 1
            continue
        i += 1
    return "".join(out)


def scan_text(source: str, filename: str, rules: list[Rule]) -> list[Finding]:
    line_breaks = [match.start() for match in re.finditer("\n", source)]
    logical, offsets = splice(source)
    offsets_at = [offset for offset, _ in offsets]

    def original_offset(offset):
        index = bisect_right(offsets_at, offset) - 1
        return offset + (offsets[index][1] if index >= 0 else 0)

    if Path(filename).suffix.lower() in C_SUFFIXES:
        tokens = lex(logical)
        regions = {"code": [(0, tokens.code)], "include": tokens.includes,
                   "literal": tokens.strings}
    elif Path(filename).name == "CMakeLists.txt" or Path(filename).suffix.lower() == ".cmake":
        regions = {"build": [(0, _mask_cmake(logical))]}
    else:
        # GNU make: an unescaped # starts a comment.
        build = re.sub(r'(?<!\\)#[^\n]*', lambda match: " " * len(match.group()), logical)
        regions = {"build": [(0, build)]}

    hits = {}
    for rule in rules:
        for scope in rule.scopes:
            for start, region in regions.get(scope, ()):
                for pattern in rule.compiled:
                    for match in pattern.finditer(region):
                        if not match.group():
                            continue
                        if scope == "code" and (match.group()[0].isalpha()
                                                or match.group()[0] == "_"):
                            if _is_member_access(region, match.start()):
                                continue
                        begin = original_offset(start + match.start())
                        end = original_offset(start + match.end() - 1) + 1
                        key = (begin, end, rule.id)
                        hits[key] = Finding(filename, bisect_right(line_breaks, begin) + 1,
                                            rule.id, source[begin:end], rule.severity)
    return [hits[key] for key in sorted(hits)]


def _supported(path: Path) -> bool:
    return (path.suffix.lower() in C_SUFFIXES | {".mk", ".cmake"}
            or path.name in {"Makefile", "makefile", "GNUmakefile", "CMakeLists.txt"})


def scanned_files(root: Path) -> set[Path]:
    """Resolved paths scan_path would read; used to guard output overwrites."""
    if root.is_file():
        return {root.resolve()} if _supported(root) else set()
    found = set()
    if root.is_dir():
        for parent, directories, files in os.walk(root):
            directories[:] = [
                name for name in directories
                if name not in SKIP_DIRS and not name.startswith(("cmake-build-", "build-"))
            ]
            for name in files:
                path = Path(parent) / name
                if _supported(path) and not path.is_symlink() and path.is_file():
                    found.add(path.resolve())
    return found


def scan_path(root: Path, rules: list[Rule]) -> tuple[list[Finding], int]:
    def fail(error):
        raise error

    if root.is_file():
        if not _supported(root):
            raise ValueError(f"Unsupported input file: {root}")
        paths = [(root.name, root)]
    elif root.is_dir():
        paths = []
        for parent, directories, files in os.walk(root, onerror=fail):
            directories[:] = [
                name for name in directories
                if name not in SKIP_DIRS and not name.startswith(("cmake-build-", "build-"))
            ]
            for name in files:
                path = Path(parent) / name
                if _supported(path) and not path.is_symlink() and path.is_file():
                    paths.append((path.relative_to(root).as_posix(), path))
    else:
        raise ValueError(f"Input path does not exist or is not a regular file or directory: {root}")

    findings = []
    for name, path in sorted(paths):
        with path.open(encoding="utf-8", errors="replace", newline="") as stream:
            findings.extend(scan_text(stream.read(), name, rules))
    return findings, len(paths)
