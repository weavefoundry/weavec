#!/usr/bin/env python3
"""Check repository hygiene: gate H1 of RFC 0037 (docs/rfcs/0037-complete-sweep-and-colors.md).

Six checks, the rules of AGENTS.md that a script can hold the tree to:

  library-name-test  0 `== "NAME"` or `"NAME" ==` comparisons (any whitespace
                     around ==) in the C and C++ sources (.h .hpp .cpp .cc .c
                     .def .inc) of lib/, include/ and tools/ outside
                     lib/Core/LibrarySpec*, where NAME is a name that
                     lib/Core/LibrarySpec.txt answers to: an entry, a chk()
                     alias (a fortified form), or the __builtin_ spelling of
                     either. Comparisons inside comments do not count.
                     Library behavior goes in the table, which the guard
                     passes read through GuardLibrary.cpp.
  corpus-word        0 occurrences of the words cJSON, jansson, linenoise,
                     jsmn, zlib, lua, Lua, sds and minigzip, and of the
                     corpus's later projects (zstd, libuv, oniguruma, redis,
                     expat, ...; CORPUS_WORDS below), in any file under lib/,
                     comments included (the word rule is below).
  core-include       lib/Core and include/weavec/Core include no Clang or LLVM
                     header: no include whose path starts with clang/,
                     clang-c/, llvm/ or llvm-c/ in their C and C++ sources.
  runtime-include    the runtime (runtime/, its tests included) includes no
                     WeaveC header but its own weavec_rt.h: every quoted
                     include names weavec_rt.h (by its last path component),
                     and no angled include's path starts with weavec.
  runtime-entry      every runtime entry point the passes name is declared in
                     runtime/weavec_rt.h: each `runtime("NAME"` call (the
                     pass's declaration of __weavec_rt_NAME) and each
                     "__weavec_rt_NAME" string literal in the C and C++
                     sources of lib/Frontend, and each wrapper(NAME) clause of
                     lib/Core/LibrarySpec.txt (the passes redirect the call to
                     __weavec_rt_NAME). A name the header does not contain as
                     an identifier (comments ignored) is a violation, and so
                     is a missing header. A name the passes compute (passed
                     through a variable) is not seen.
  runtime-export     the runtime's export list, runtime/weavec_rt.exports (RFC
                     0038 section 1: what its shared library exports, one
                     symbol per line, '#' comments), names exactly the
                     identifiers the runtime's sources (runtime/, its tests
                     excluded) declare or define with WEAVEC_RT_API,
                     WEAVEC_RT_REPLACEABLE, WEAVEC_RT_WEAK or WEAVEC_ASAN_API: a name on one side
                     only is a violation, and so is a missing list when such
                     declarations exist.
  runtime-slow       each function the runtime defines with WEAVEC_RT_SLOW (the
                     `preserve_all` entry points, which Apple's Clang does not
                     compile right when they need many registers) only calls
                     one other: a single statement that makes no choice.
  table-row          the table has a row for every function, and a global row
                     for every global, through which a pointer crosses that
                     ISO C's and POSIX's headers declare on this platform (RFC
                     0057 section 4.3): what scripts/check-table.py lists.
                     Skipped where no compiler can read the headers.

It also counts the lines of the library (lib/, include/ and tools/, without
lib/Core/LibrarySpec.txt, a declarative table) and of the C runtime
(runtime/, without its tests under runtime/test/ and its export list), and
their code lines: lines that are not blank, not only a comment (C and C++)
and not a '#' comment (other files). The summary prints them. They have no
limit (RFC 0050 amendment 12): an RFC reports the code lines it adds and
removes in its gates.

The word rule of corpus-word: an occurrence counts when it is not immediately
preceded or followed by an ASCII letter or digit, and case matters.
Underscores and other punctuation are boundaries, so cJSON_IsString, lua_State
and <zlib.h> are violations, while evaluation, sdsnew, LUA and Zlib are not.

The include checks ignore commented-out includes.

Files come from `git ls-files --cached --others --exclude-standard`, so ignored
build output is never read while new untracked files are; files deleted in
the working tree are skipped. When the root is not the top of a git work tree
(a source archive), the directories are walked instead, skipping
node_modules, dist, .generated, .astro, test-results, playwright-report,
__pycache__, .git and build*. Symbolic links are skipped, and so are binary
files (a NUL byte in the first 8 KiB), by every check, the line counts
included. Text is read as UTF-8 with invalid bytes replaced. Lines are
counted as `wc -l` counts them, plus one for a last line that has no trailing
newline.

Exit status: 0 when every check passes, 1 when any fails, 2 on a usage error.

Examples:

  scripts/check-hygiene.py
  scripts/check-hygiene.py --root ~/src/weavec-0.17.0 --json hygiene.json
"""

from __future__ import annotations

import argparse
import dataclasses
import json
import os
import posixpath
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Iterator, Optional

ROOT = Path(__file__).resolve().parent.parent

# ---------------------------------------------------------------------------
# Gate H1 (RFC 0036, Acceptance gates, Hygiene)
# ---------------------------------------------------------------------------

# library-name-test
LIBRARY_SPEC = "lib/Core/LibrarySpec.txt"
LIBRARY_SPEC_PREFIX = "lib/Core/LibrarySpec"
LIBRARY_DIRECTIVES = ("header", "builtins")
BUILTIN_PREFIX = "__builtin_"
SOURCE_DIRS = ("lib", "include", "tools")
SOURCE_SUFFIXES = (".h", ".hpp", ".cpp", ".cc", ".c", ".def", ".inc")
# corpus-word (test/corpus/manifest.json's projects, by the RFC that chose them)
CORPUS_WORDS = ("cJSON", "jansson", "linenoise", "jsmn", "zlib", "lua", "Lua", "sds", "minigzip",
                # RFC 0033, section 11.
                "zstd", "libuv", "oniguruma", "redis", "expat", "pcre2", "libevent", "libsodium",
                "libxml2", "libpng", "mbedtls", "msgpack", "yyjson",
                # RFC 0034, section 9.
                "quickjs", "QuickJS", "lmdb", "LMDB", "janet", "Janet", "brotli", "xz",
                "libdeflate", "zlib-ng", "curl", "cmark", "libgit2", "libjpeg", "opus",
                "flac", "giflib", "wren")
CORPUS_WORD_DIRS = ("lib",)
# core-include (AGENTS.md, rule 1)
CORE_DIRS = ("lib/Core", "include/weavec/Core")
FOREIGN_INCLUDE_PREFIXES = ("clang/", "clang-c/", "llvm/", "llvm-c/")
# runtime-include and runtime-entry (AGENTS.md, rule 9)
RUNTIME_HEADER = "runtime/weavec_rt.h"
RUNTIME_SOURCE_SUFFIXES = (".c", ".h")
RUNTIME_PREFIX = "__weavec_rt_"
# runtime-export (RFC 0038, section 1)
RUNTIME_EXPORTS = "runtime/weavec_rt.exports"
TABLE_CHECK = "scripts/check-table.py"
EXPORT_MACROS = ("WEAVEC_RT_API", "WEAVEC_RT_WEAK", "WEAVEC_ASAN_API", "WEAVEC_RT_REPLACEABLE")
# Macros whose first argument names an exported definition (RFC 0039 §4:
# the C++ allocation functions of weavec_cxx.c).
EXPORTING_MACROS = ("WEAVEC_NEW", "WEAVEC_DELETE")
_EXPORTING = re.compile(r"(?m)^(?:" + "|".join(EXPORTING_MACROS) + r")\(\s*([A-Za-z_][A-Za-z0-9_]*)")
PASS_DIRS = ("lib/Frontend",)
# The line counts
LIBRARY_DIRS = ("lib", "include", "tools")
RUNTIME_DIRS = ("runtime",)
RUNTIME_TESTS = "runtime/test/"

CHECKS = (
    ("library-name-test", '== "<name>" against a LibrarySpec name outside lib/Core/LibrarySpec*'),
    ("corpus-word", "a corpus project's name (cJSON, jansson, ..., zstd, redis, ...) in lib/"),
    ("core-include", "a Clang or LLVM header included by lib/Core or include/weavec/Core"),
    ("runtime-include", "a WeaveC header other than weavec_rt.h included by runtime/"),
    ("runtime-entry", "a runtime entry point the passes name that runtime/weavec_rt.h does not declare"),
    ("runtime-export", "runtime/weavec_rt.exports and the runtime's WEAVEC_RT_API declarations differ"),
    ("runtime-slow", "a WEAVEC_RT_SLOW function of the runtime that does more than call another"),
    ("table-row", "a function or global of the platform's C headers through which a pointer crosses, with no row"),
)

# ---------------------------------------------------------------------------
# File selection
# ---------------------------------------------------------------------------

SCANNED_DIRS = ("lib", "include", "tools", "runtime")
WALK_SKIPPED_DIRS = frozenset(("node_modules", "dist", ".generated", ".astro", "test-results",
                               "playwright-report", "__pycache__", ".git"))
WALK_SKIPPED_PREFIX = "build"
BINARY_PROBE = 8192


@dataclasses.dataclass(frozen=True)
class Violation:
    check: str
    path: str
    line: Optional[int]
    message: str

    def render(self) -> str:
        where = self.path if self.line is None else f"{self.path}:{self.line}"
        return f"{where}: {self.check}: {self.message}"


@dataclasses.dataclass
class Result:
    root: Path
    file_source: str = "walk"
    files: int = 0
    binary: list[str] = dataclasses.field(default_factory=list)
    unreadable: list[str] = dataclasses.field(default_factory=list)
    library_entries: Optional[int] = None
    library_aliases: Optional[int] = None
    entry_points: dict[str, bool] = dataclasses.field(default_factory=dict)
    library_lines: dict[str, int] = dataclasses.field(default_factory=dict)
    runtime_lines: dict[str, int] = dataclasses.field(default_factory=dict)
    library_code: int = 0
    runtime_code: int = 0
    violations: list[Violation] = dataclasses.field(default_factory=list)

    def add(self, check: str, path: str, line: Optional[int], message: str) -> None:
        self.violations.append(Violation(check, path, line, message))

    def count(self, check: str) -> int:
        return sum(1 for violation in self.violations if violation.check == check)


def count_lines(data: bytes) -> int:
    """`wc -l`: the number of newline characters. Unlike `wc -l`, a last line
    without a trailing newline is counted as a line too."""
    lines = data.count(b"\n")
    if data and not data.endswith(b"\n"):
        lines += 1
    return lines


def git_files(root: Path, dirs: tuple[str, ...]) -> Optional[list[str]]:
    """The files under `dirs` that git tracks or would track (untracked but not
    ignored), or None when git is missing or `root` is not the top of a work
    tree."""
    git = shutil.which("git")
    if git is None:
        return None
    try:
        top = subprocess.run([git, "rev-parse", "--show-toplevel"], cwd=root,
                             capture_output=True, text=True, check=False)
        if top.returncode != 0 or not top.stdout.strip() or Path(top.stdout.strip()).resolve() != root:
            return None
        listed = subprocess.run([git, "ls-files", "-z", "--cached", "--others", "--exclude-standard",
                                 "--", *dirs], cwd=root, capture_output=True, check=False)
    except OSError:
        return None
    if listed.returncode != 0:
        return None
    return sorted({os.fsdecode(path) for path in listed.stdout.split(b"\0") if path})


def walk_files(root: Path, dirs: tuple[str, ...]) -> list[str]:
    """The files under `dirs`, without the usual build and tool output."""
    found = []
    for top in dirs:
        for current, subdirs, names in os.walk(root / top):
            subdirs[:] = [d for d in subdirs
                          if d not in WALK_SKIPPED_DIRS and not d.startswith(WALK_SKIPPED_PREFIX)]
            found.extend(Path(current, name).relative_to(root).as_posix() for name in names)
    return sorted(found)


def list_files(root: Path, dirs: tuple[str, ...]) -> tuple[str, list[str]]:
    """("git" or "walk", the regular files under `dirs` relative to `root`)."""
    listed = git_files(root, dirs)
    source = "walk" if listed is None else "git"
    if listed is None:
        listed = walk_files(root, dirs)
    # A path git lists may be deleted in the working tree, a symlink or a
    # submodule.
    return source, [path for path in listed
                    if not (root / path).is_symlink() and (root / path).is_file()]


def under(path: str, dirs: tuple[str, ...]) -> bool:
    return any(path.startswith(directory.rstrip("/") + "/") for directory in dirs)


class SourceFile:
    """One text file of the tree, with its C lexing computed on demand."""

    def __init__(self, path: str, data: bytes) -> None:
        self.path = path
        self.data = data
        self._text: Optional[str] = None
        self._lexed: Optional[CText] = None

    @property
    def text(self) -> str:
        if self._text is None:
            self._text = self.data.decode("utf-8", errors="replace")
        return self._text

    @property
    def lexed(self) -> CText:
        if self._lexed is None:
            self._lexed = lex_c(self.text)
        return self._lexed

    @property
    def lines(self) -> int:
        return count_lines(self.data)

    @property
    def code_lines(self) -> int:
        """Lines that are not blank, not only a comment (C and C++), and not a
        '#' comment (other files)."""
        if self.path.endswith(SOURCE_SUFFIXES):
            return sum(1 for line in self.lexed.code.splitlines() if line.strip())
        return sum(1 for line in self.text.splitlines()
                   if line.strip() and not line.lstrip().startswith("#"))


class Tree:
    """The files of the scanned directories, read once and on demand."""

    def __init__(self, root: Path) -> None:
        self.root = root
        self.source, self.paths = list_files(root, SCANNED_DIRS)
        self._listed = frozenset(self.paths)
        self._files: dict[str, Optional[SourceFile]] = {}
        self.binary: list[str] = []
        self.unreadable: list[str] = []

    def get(self, path: str) -> Optional[SourceFile]:
        """The text file at `path`, or None when it is not listed, binary or
        unreadable."""
        if path not in self._files:
            self._files[path] = self._read(path) if path in self._listed else None
        return self._files[path]

    def _read(self, path: str) -> Optional[SourceFile]:
        try:
            data = (self.root / path).read_bytes()
        except OSError:  # removed since it was listed, for instance
            self.unreadable.append(path)
            return None
        if b"\0" in data[:BINARY_PROBE]:
            self.binary.append(path)
            return None
        return SourceFile(path, data)

    def files(self, dirs: tuple[str, ...], exclude: tuple[str, ...] = ()) -> Iterator[SourceFile]:
        """The text files under `dirs` whose paths start with none of `exclude`."""
        for path in self.paths:
            if under(path, dirs) and not path.startswith(exclude):
                file = self.get(path)
                if file is not None:
                    yield file


# ---------------------------------------------------------------------------
# C and C++ text
# ---------------------------------------------------------------------------

# Comments, raw strings, pp-numbers, string and character literals. Numbers
# are matched only so that a digit separator (1'000) does not open a
# character literal. A literal ends at an unescaped newline when unclosed.
_C_TOKEN = re.compile(
    r"""
    (?P<comment> //(?:[^\\\n]|\\.)* | /\*.*?(?:\*/|\Z) )
  | (?<![\w$]) (?P<raw> (?:u8|[uUL])?R" (?P<delim>[^()\\\s"]{0,16}) \(
                        .*? (?:(?P<rclose>\)(?P=delim)")|\Z) )
  | (?<![\w$]) (?P<number> \.?\d(?:[eEpP][+-]|[\w.]|'(?=\w))* )
  | (?P<string> "(?:[^"\\\n]|\\.)*(?P<sclose>")? )
  | (?P<char> '(?:[^'\\\n]|\\.)*(?P<cclose>')? )
    """,
    re.S | re.X,
)
_NOT_NEWLINE = re.compile(r"[^\n]")
_INCLUDE = re.compile(r'^[ \t]*#[ \t]*(?:include|include_next|import)[ \t]*(?:<([^>\n]*)>|"([^"\n]*)")',
                      re.M)
_IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
_WHITESPACE = " \t\r\n\f\v"


@dataclasses.dataclass
class CText:
    """C or C++ source with the same offsets and lines as the original."""

    code: str  # comments blanked out
    bare: str  # comments and the insides of string and character literals blanked out
    strings: list[tuple[int, int, str]]  # (start, end, body) of each closed "..." literal


def _blank(text: str) -> str:
    return _NOT_NEWLINE.sub(" ", text)


def lex_c(text: str) -> CText:
    code: list[str] = []
    bare: list[str] = []
    strings: list[tuple[int, int, str]] = []
    last = 0
    for match in _C_TOKEN.finditer(text):
        if match.group("number") is not None:
            continue
        start, end = match.span()
        code.append(text[last:start])
        bare.append(text[last:start])
        token = match.group()
        if match.group("comment") is not None:
            code.append(_blank(token))
            bare.append(_blank(token))
        else:
            closed = any(match.group(name) is not None for name in ("rclose", "sclose", "cclose"))
            opening = token.index('"') if match.group("raw") is not None else 0
            closing = len(token) - 1 if closed else len(token)
            code.append(token)
            bare.append(token[:opening + 1] + _blank(token[opening + 1:closing]) + token[closing:])
            if match.group("string") is not None and closed:
                strings.append((start, end, token[1:-1]))
        last = end
    code.append(text[last:])
    bare.append(text[last:])
    return CText("".join(code), "".join(bare), strings)


def line_at(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def include_directives(code: str) -> list[tuple[int, str, str]]:
    """(line, spelling with its delimiters, path) of each include in `code`,
    whose comments are blanked out."""
    found = []
    for match in _INCLUDE.finditer(code):
        angled = match.group(1) is not None
        path = (match.group(1) if angled else match.group(2)).strip()
        spelling = f"<{path}>" if angled else f'"{path}"'
        found.append((line_at(code, match.start()), spelling, path))
    return found


# ---------------------------------------------------------------------------
# LibrarySpec names (the grammar is in lib/Core/LibrarySpec.txt's header)
# ---------------------------------------------------------------------------

_SPEC_WORD = re.compile(r"[A-Za-z0-9_-]*")
_SPEC_NAME = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
_SPEC_ALIAS = re.compile(r"(?<![A-Za-z0-9_-])chk\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*:")


@dataclasses.dataclass
class LibraryNames:
    names: dict[str, str]  # name -> what it is, for the messages
    entries: int
    aliases: int


def library_spec_lines(text: str) -> list[tuple[int, str]]:
    """(first physical line, text) of each logical line of LibrarySpec.txt:
    '#' starts a comment, and a line whose last character before any comment
    is a backslash continues on the next line."""
    logical = []
    parts: list[str] = []
    first = 0
    for number, physical in enumerate(text.split("\n"), 1):
        physical = physical.split("#", 1)[0].rstrip(" \t\r")
        if not parts:
            first = number
        continues = physical.endswith("\\")
        parts.append(physical[:-1] if continues else physical)
        if not continues:
            logical.append((first, " ".join(parts)))
            parts = []
    if parts:
        logical.append((first, " ".join(parts)))
    return logical


def library_names(text: str) -> LibraryNames:
    """The names LibrarySpec.txt answers to: each entry, `NAME '(' params ')'
    '->' result {clause} ';'` (the directives `header NAME;` and `builtins;`
    are not entries); each alias that an entry's chk(ALIAS: ...) clauses give
    it (its fortified forms); and, since every entry also answers to
    __builtin_NAME, the __builtin_ spelling of each of those."""
    entries: dict[str, None] = {}
    aliases: dict[str, str] = {}
    for _, line in library_spec_lines(text):
        line = line.strip()
        word = _SPEC_WORD.match(line).group()
        rest = line[len(word):].lstrip()
        if word in LIBRARY_DIRECTIVES or not _SPEC_NAME.fullmatch(word) or not rest.startswith("("):
            continue
        entries.setdefault(word)
        for alias in _SPEC_ALIAS.findall(rest):
            aliases.setdefault(alias, word)
    names = {entry: "entry" for entry in entries}
    for alias, entry in aliases.items():
        names.setdefault(alias, f"chk alias (of {entry})")
    for name, what in list(names.items()):
        of = name if what == "entry" else f"{name}, a chk alias of {aliases[name]}"
        names.setdefault(BUILTIN_PREFIX + name, f"{BUILTIN_PREFIX} spelling (of {of})")
    return LibraryNames(names, len(entries), len(aliases))


# ---------------------------------------------------------------------------
# Checks 1 and 2: text
# ---------------------------------------------------------------------------


def find_all(pattern: re.Pattern, text: str) -> Iterator[tuple[int, int, str]]:
    """(line, column, text) of each match of `pattern` within a line of `text`."""
    if not pattern.search(text):
        return
    for number, line in enumerate(text.split("\n"), 1):
        for match in pattern.finditer(line):
            yield number, match.start() + 1, match.group()


def _is_word(character: str) -> bool:
    return character.isalnum() or character == "_"


def _equality_before(code: str, start: int) -> bool:
    """Whether `==` comes before the string literal at `start`, skipping an
    encoding prefix (u8, u, U, L) and whitespace."""
    index = start
    for prefix in ("u8", "u", "U", "L"):
        begin = index - len(prefix)
        if begin >= 0 and code.startswith(prefix, begin) and (begin == 0 or not _is_word(code[begin - 1])):
            index = begin
            break
    while index > 0 and code[index - 1] in _WHITESPACE:
        index -= 1
    return index >= 2 and code[index - 2:index] == "=="


def _equality_after(code: str, end: int) -> bool:
    """Whether `==` comes after the string literal that ends at `end`, skipping
    a literal suffix (sv, s) and whitespace."""
    suffix = _IDENTIFIER.match(code, end)
    index = suffix.end() if suffix else end
    while index < len(code) and code[index] in _WHITESPACE:
        index += 1
    return code.startswith("==", index)


def check_library_name_tests(tree: Tree, result: Result) -> None:
    spec = tree.get(LIBRARY_SPEC)
    if spec is None:
        result.add("library-name-test", LIBRARY_SPEC, None,
                   "missing or unreadable, so the LibrarySpec names are unknown")
        return
    library = library_names(spec.text)
    result.library_entries, result.library_aliases = library.entries, library.aliases
    if not library.names:
        result.add("library-name-test", LIBRARY_SPEC, None,
                   "no entry found, so the LibrarySpec names are unknown")
        return
    for file in tree.files(SOURCE_DIRS):
        if file.path.startswith(LIBRARY_SPEC_PREFIX) or not file.path.endswith(SOURCE_SUFFIXES):
            continue
        code = file.lexed.code
        for start, end, body in file.lexed.strings:
            what = library.names.get(body)
            if what is None:
                continue
            before, after = _equality_before(code, start), _equality_after(code, end)
            if before or after:
                shown = ("== " if before else "") + f'"{body}"' + (" ==" if after else "")
                result.add("library-name-test", file.path, line_at(code, start),
                           f"{shown} compares against a LibrarySpec {what}")


def corpus_word_pattern() -> re.Pattern:
    """A corpus word not preceded or followed by an ASCII letter or digit."""
    words = "|".join(re.escape(word) for word in CORPUS_WORDS)
    return re.compile(rf"(?<![A-Za-z0-9])(?:{words})(?![A-Za-z0-9])")


def check_corpus_words(tree: Tree, result: Result) -> None:
    pattern = corpus_word_pattern()
    for file in tree.files(CORPUS_WORD_DIRS):
        for number, column, word in find_all(pattern, file.text):
            result.add("corpus-word", file.path, number, f"word '{word}' at column {column}")


# ---------------------------------------------------------------------------
# Checks 3 to 5: layering (AGENTS.md, rules 1 and 9)
# ---------------------------------------------------------------------------


def check_core_includes(tree: Tree, result: Result) -> None:
    for file in tree.files(CORE_DIRS):
        if not file.path.endswith(SOURCE_SUFFIXES):
            continue
        for line, spelling, path in include_directives(file.lexed.code):
            if path.startswith(FOREIGN_INCLUDE_PREFIXES):
                result.add("core-include", file.path, line, f"includes {spelling}")


def check_runtime_includes(tree: Tree, result: Result) -> None:
    for file in tree.files(RUNTIME_DIRS):
        if not file.path.endswith(RUNTIME_SOURCE_SUFFIXES):
            continue
        for line, spelling, path in include_directives(file.lexed.code):
            quoted = spelling.startswith('"')
            if quoted and posixpath.basename(path) != posixpath.basename(RUNTIME_HEADER):
                result.add("runtime-include", file.path, line, f"includes {spelling}, not weavec_rt.h")
            elif not quoted and path.startswith("weavec"):
                result.add("runtime-include", file.path, line, f"includes the WeaveC header {spelling}")


_RUNTIME_CALL = re.compile(r'(?<![A-Za-z0-9_])runtime\s*\(\s*"([^"\\\n]*)"')
_RUNTIME_NAME = re.compile(re.escape(RUNTIME_PREFIX) + r"[A-Za-z0-9_]+")
_WRAPPER = re.compile(r"(?<![A-Za-z0-9_-])wrapper\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)")


def entry_points(tree: Tree) -> dict[str, tuple[str, int]]:
    """Each runtime entry point the passes name, with where it is first named."""
    named: dict[str, tuple[str, int]] = {}
    for file in tree.files(PASS_DIRS):
        if not file.path.endswith(SOURCE_SUFFIXES):
            continue
        code = file.lexed.code
        for match in _RUNTIME_CALL.finditer(code):
            named.setdefault(RUNTIME_PREFIX + match.group(1), (file.path, line_at(code, match.start())))
        for start, _, body in file.lexed.strings:
            if _RUNTIME_NAME.fullmatch(body):
                named.setdefault(body, (file.path, line_at(code, start)))
    spec = tree.get(LIBRARY_SPEC)
    if spec is not None:
        for line, text in library_spec_lines(spec.text):
            for match in _WRAPPER.finditer(text):
                named.setdefault(RUNTIME_PREFIX + match.group(1), (LIBRARY_SPEC, line))
    return dict(sorted(named.items()))


def check_runtime_entries(tree: Tree, result: Result) -> None:
    header = tree.get(RUNTIME_HEADER)
    if header is None:
        result.add("runtime-entry", RUNTIME_HEADER, None,
                   "missing or unreadable, so the runtime's entry points are unknown")
        return
    declared = set(_RUNTIME_NAME.findall(header.lexed.bare))
    result.entry_points = {name: name in declared for name in entry_points(tree)}
    for name, (path, line) in entry_points(tree).items():
        if name not in declared:
            result.add("runtime-entry", path, line, f"{name} is not declared in {RUNTIME_HEADER}")


_EXPORTED = re.compile(r"(?<![A-Za-z0-9_])(?:" + "|".join(EXPORT_MACROS) + r")(?![A-Za-z0-9_])")
_ATTRIBUTE = re.compile(r"__attribute__\s*\(\(")
_IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")


def _declared_name(code: str, start: int) -> Optional[str]:
    """The identifier a declaration starting at `start` declares: the last one
    before its first '(', ';', '[' or '=' outside attributes."""
    i = start
    last = None
    while i < len(code):
        attribute = _ATTRIBUTE.match(code, i)
        if attribute:
            depth = 2
            i = attribute.end()
            while i < len(code) and depth:
                depth += {"(": 1, ")": -1}.get(code[i], 0)
                i += 1
            continue
        if code[i] in "(;[=":
            return last
        word = _IDENTIFIER.match(code, i)
        if word:
            if word.group() not in EXPORT_MACROS:
                last = word.group()
            i = word.end()
        else:
            i += 1
    return last


def exported_names(tree: Tree) -> dict[str, tuple[str, int]]:
    """Each identifier the runtime's sources mark as exported, with where."""
    names: dict[str, tuple[str, int]] = {}
    for file in tree.files(RUNTIME_DIRS, exclude=(RUNTIME_TESTS,)):
        if not file.path.endswith(RUNTIME_SOURCE_SUFFIXES):
            continue
        code = file.lexed.code
        for match in _EXPORTING.finditer(code):
            names.setdefault(match.group(1), (file.path, line_at(code, match.start())))
        for match in _EXPORTED.finditer(code):
            line_start = code.rfind("\n", 0, match.start()) + 1
            if code[line_start:match.start()].lstrip().startswith("#"):
                continue  # the macro's own definition
            if code[:line_start].rstrip("\n").endswith("\\"):
                continue  # a line of a macro's definition
            name = _declared_name(code, match.end())
            if name is not None:
                names.setdefault(name, (file.path, line_at(code, match.start())))
    return names


def check_runtime_exports(tree: Tree, result: Result) -> None:
    exported = exported_names(tree)
    listing = tree.get(RUNTIME_EXPORTS)
    if listing is None:
        if exported:
            result.add("runtime-export", RUNTIME_EXPORTS, None,
                       f"missing, while the runtime marks {len(exported):,} names exported")
        return
    listed: dict[str, int] = {}
    for number, text in enumerate(listing.text.splitlines(), 1):
        text = text.split("#", 1)[0].strip()
        if text:
            listed.setdefault(text.split()[0], number)
    for name, number in sorted(listed.items()):
        if name not in exported:
            result.add("runtime-export", RUNTIME_EXPORTS, number,
                       f"{name} is not marked exported in the runtime's sources")
    for name, (path, line) in sorted(exported.items()):
        if name not in listed:
            result.add("runtime-export", path, line, f"{name} is exported but not listed in {RUNTIME_EXPORTS}")


_SLOW = re.compile(r"(?<![A-Za-z0-9_])WEAVEC_RT_SLOW\b[^;{}]*\{(.*?)\n\}", re.DOTALL)
_CHOICE = re.compile(r"\b(?:if|for|while|do|switch|goto)\b|\?|&&|\|\|")


def check_runtime_slow(tree: Tree, result: Result) -> None:
    for file in tree.files(RUNTIME_DIRS, (RUNTIME_TESTS,)):
        if not file.path.endswith(".c"):
            continue
        code = file.lexed.bare
        for match in _SLOW.finditer(code):
            body = match.group(1)
            if body.count(";") > 1 or _CHOICE.search(body):
                name = _RUNTIME_NAME.search(match.group(0))
                result.add("runtime-slow", file.path, line_at(code, match.start()),
                           f"{name.group(0) if name else 'a WEAVEC_RT_SLOW function'} does more than call another: "
                           "move what it does to a noinline function")


# ---------------------------------------------------------------------------
# The line counts (no limit: RFC 0050 amendment 12)
# ---------------------------------------------------------------------------


def count_library_lines(tree: Tree, result: Result) -> None:
    for file in tree.files(LIBRARY_DIRS):
        if file.path == LIBRARY_SPEC:
            continue
        result.library_lines[file.path] = file.lines
        result.library_code += file.code_lines


def count_runtime_lines(tree: Tree, result: Result) -> None:
    for file in tree.files(RUNTIME_DIRS, exclude=(RUNTIME_TESTS,)):
        if file.path == RUNTIME_EXPORTS:
            continue
        result.runtime_lines[file.path] = file.lines
        result.runtime_code += file.code_lines


def check_table_rows(tree: Tree, result: Result) -> None:
    """RFC 0057 section 4.3: scripts/check-table.py over the platform's
    headers. A tree without the script or the table, or a machine without a
    compiler to read the headers, has nothing to compare."""
    script = tree.root / TABLE_CHECK
    if not script.is_file() or not (tree.root / LIBRARY_SPEC).is_file():
        return
    try:
        ran = subprocess.run([sys.executable, str(script), "--if-available", "--table",
                              str(tree.root / LIBRARY_SPEC)],
                             capture_output=True, text=True, check=False, timeout=600)
    except (OSError, subprocess.TimeoutExpired) as error:
        result.add("table-row", TABLE_CHECK, None, f"could not run: {error}")
        return
    for line in ran.stdout.splitlines():
        if line.startswith(("check-table: no row: ", "check-table: no global row: ")):
            result.add("table-row", LIBRARY_SPEC, None, line.removeprefix("check-table: "))
    if ran.returncode != 0 and result.count("table-row") == 0:
        result.add("table-row", TABLE_CHECK, None,
                   (ran.stderr.strip() or ran.stdout.strip() or "failed").splitlines()[-1])


CHECK_FUNCTIONS = (check_library_name_tests, check_corpus_words, check_core_includes, check_runtime_includes,
                   check_runtime_entries, check_runtime_exports, check_runtime_slow,
                   check_table_rows, count_library_lines,
                   count_runtime_lines)


# ---------------------------------------------------------------------------
# Running and reporting
# ---------------------------------------------------------------------------


def run_checks(root: Path) -> Result:
    root = root.resolve()
    tree = Tree(root)
    result = Result(root=root, file_source=tree.source, files=len(tree.paths))
    for check in CHECK_FUNCTIONS:
        check(tree, result)
    result.binary = sorted(tree.binary)
    result.unreadable = sorted(tree.unreadable)
    return result


def summary_lines(result: Result) -> list[str]:
    source = "git ls-files" if result.file_source == "git" else "a directory walk (not a git work tree)"
    library = sum(result.library_lines.values())
    runtime = sum(result.runtime_lines.values())
    lines = [
        "Summary (RFC 0037, gate H1)",
        f"  files:          {result.files:,} from {source}; skipped {len(result.binary)} binary, "
        f"{len(result.unreadable)} unreadable",
    ]
    if result.library_entries is not None:
        lines.append(f"  LibrarySpec:    {result.library_entries:,} entries, {result.library_aliases:,} chk "
                     f"aliases, and their {BUILTIN_PREFIX} spellings")
    declared = sum(result.entry_points.values())
    lines.append(f"  entry points:   {declared:,} of {len(result.entry_points):,} declared in {RUNTIME_HEADER}")
    lines.append(f"  library lines:  {library:,}, {result.library_code:,} of code "
                 f"({len(result.library_lines):,} files under lib/, include/ and tools/, "
                 f"{LIBRARY_SPEC} excluded)")
    lines.append(f"  runtime lines:  {runtime:,}, {result.runtime_code:,} of code "
                 f"({len(result.runtime_lines):,} files under runtime/, {RUNTIME_TESTS} and "
                 f"{RUNTIME_EXPORTS} excluded)")
    width = max(len(check) for check, _ in CHECKS)
    for check, description in CHECKS:
        lines.append(f"  {check:<{width}} {result.count(check):>6}  {description}")
    total = len(result.violations)
    verdict = "PASS" if total == 0 else "FAIL"
    lines.append(f"H1: {verdict} ({total:,} violation{'' if total == 1 else 's'})")
    return lines


def document(result: Result) -> dict:
    """The results as JSON."""
    return {
        "schema": "weavec-hygiene",
        "version": 4,
        "root": str(result.root),
        "passed": not result.violations,
        "files": {"source": result.file_source, "count": result.files,
                  "binarySkipped": result.binary, "unreadable": result.unreadable},
        "librarySpec": {"entries": result.library_entries, "aliases": result.library_aliases},
        "entryPoints": result.entry_points,
        "lines": {
            "library": {"total": sum(result.library_lines.values()), "code": result.library_code,
                        "files": len(result.library_lines)},
            "runtime": {"total": sum(result.runtime_lines.values()), "code": result.runtime_code,
                        "files": result.runtime_lines},
        },
        "checks": {check: {"description": description, "violations": result.count(check)}
                   for check, description in CHECKS},
        "violations": [dataclasses.asdict(violation) for violation in result.violations],
    }


def main(argv: Optional[list[str]] = None) -> int:
    summary, details = __doc__.split("\n\n", 1)
    parser = argparse.ArgumentParser(description=summary,
                                     formatter_class=argparse.RawDescriptionHelpFormatter,
                                     epilog=details)
    parser.add_argument("--root", type=Path, default=ROOT,
                        help="the WeaveC source tree to check (default: the one holding this script)")
    parser.add_argument("--json", type=Path, metavar="OUT", help="also write the results as JSON")
    args = parser.parse_args(argv)

    if not args.root.is_dir():
        print(f"error: {args.root} is not a directory", file=sys.stderr)
        return 2
    if not (args.root / "lib").is_dir():
        print(f"error: {args.root} has no lib/ directory; pass the root of a WeaveC source tree",
              file=sys.stderr)
        return 2
    result = run_checks(args.root)
    for violation in result.violations:
        print(violation.render())
    if result.violations:
        print()
    print("\n".join(summary_lines(result)))
    if args.json:
        try:
            args.json.parent.mkdir(parents=True, exist_ok=True)
            args.json.write_text(json.dumps(document(result), indent=2) + "\n")
        except OSError as error:
            print(f"error: cannot write {args.json}: {error}", file=sys.stderr)
            return 2
    return 1 if result.violations else 0


if __name__ == "__main__":
    sys.exit(main())
