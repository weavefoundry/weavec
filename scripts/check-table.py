#!/usr/bin/env python3
# Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
# See LICENSE for license information.
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Compares the library table with the platform's headers (RFC 0057 §4.3).

Safe code calls a function no code WeaveC compiled defines only where a
contract says what crosses: for the C library that contract is a row of
`lib/Core/LibrarySpec.txt`. This script reads the declarations of ISO C's
headers, and of the POSIX headers the table covers, as the platform's
compiler sees them, and lists every function through which a pointer
crosses (a parameter or a result that is, or holds, a pointer) that the
table has no row for, and every such global it has no `global` row for.

    scripts/check-table.py [--cc CLANG] [--table FILE] [--list] [--propose]

`--list` prints what is covered too, by header; `--propose` prints a row
for each function with none, for a person to review (a pointer to an
incomplete type or to `void` is a handle, a `const char *` a string, any
other pointer is read or written at its first byte). The exit status is 1
when a function or a global has no row.

Names the table leaves out on purpose are in `ABSENT` below, each with its
reason.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# ISO C (C23 §7), then the POSIX headers the table has rows for.
HEADERS = [
    "assert.h",
    "complex.h",
    "ctype.h",
    "errno.h",
    "fenv.h",
    "inttypes.h",
    "locale.h",
    "math.h",
    "setjmp.h",
    "signal.h",
    "stdarg.h",
    "stdio.h",
    "stdlib.h",
    "string.h",
    "time.h",
    "uchar.h",
    "wchar.h",
    "wctype.h",
    "threads.h",
    "strings.h",
    "unistd.h",
    "fcntl.h",
    "sys/stat.h",
    "sys/xattr.h",
    "dirent.h",
    "sys/mman.h",
    "dlfcn.h",
    "libgen.h",
    "pthread.h",
    "sys/socket.h",
    "netdb.h",
    "arpa/inet.h",
    "netinet/in.h",
    "sys/time.h",
    "sys/select.h",
    "sys/uio.h",
    "sys/wait.h",
    "sys/resource.h",
    "sys/utsname.h",
    "poll.h",
    "pwd.h",
    "grp.h",
    "termios.h",
    "sys/ioctl.h",
    "getopt.h",
    "langinfo.h",
    "iconv.h",
    "regex.h",
    "glob.h",
    "fnmatch.h",
    "semaphore.h",
    "sched.h",
    "spawn.h",
    "syslog.h",
    "utime.h",
    "wordexp.h",
    "search.h",
    "ftw.h",
    "sys/file.h",
    "sys/statvfs.h",
    "sys/times.h",
    "sys/un.h",
    "net/if.h",
    "ifaddrs.h",
    "execinfo.h",
    "malloc.h",
    "malloc/malloc.h",
    "alloca.h",
    "err.h",
    "sys/random.h",
    "sys/epoll.h",
    "sys/eventfd.h",
    "sys/inotify.h",
    "sys/sendfile.h",
    "sys/event.h",
    "sys/timerfd.h",
    "sys/signalfd.h",
]

# The view of the headers the check holds the table to: what ISO C and
# POSIX.1-2008 with XSI declare. `--extensions` reads the platform's own
# additions too (BSD's, GNU's), which have a row where a program was found
# to call them and a `foreign-call` proposal at the link otherwise.
STANDARD = ["-std=c23", "-D_POSIX_C_SOURCE=200809L", "-D_XOPEN_SOURCE=700"]
EXTENDED = ["-std=gnu23", "-D_GNU_SOURCE", "-D_DARWIN_C_SOURCE"]

# Headers the listed ones include that are not theirs: the kernel's and the
# linker's interfaces, which no row covers.
OUTSIDE = ("/uuid/", "/mach/", "/mach-o/", "/libkern/", "/os/", "/bsm/")

# Deliberately absent (RFC 0057 §3.6): no row can say what the pointer a
# call passes through `...` is, or what the memory an integer names is.
ABSENT = {
    "ioctl": "its third argument is whatever the request says",
    "syscall": "its arguments are whatever the call number says",
    "__syscall": "its arguments are whatever the call number says",
    "prctl": "its arguments are whatever the option says",
    "sysctl": "its buffers are whatever the name says",
    "sysctlbyname": "its buffers are whatever the name says",
    "va_start": "the compiler's",
    "va_end": "the compiler's",
    "va_copy": "the compiler's",
    "va_arg": "the compiler's",
    "alloca": "the compiler's",
}


def compiler(given: str | None) -> str | None:
    """The compiler whose view of the headers is read: a plain Clang, so
    that the answer does not depend on what a build of WeaveC adds."""
    if given:
        return given
    prefix = os.environ.get("WEAVEC_LLVM_PREFIX")
    if prefix and (Path(prefix) / "bin" / "clang").exists():
        return str(Path(prefix) / "bin" / "clang")
    found = shutil.which("clang")
    if found:
        return found
    built = ROOT / "build" / "dev" / "bin" / "weavec-cc"
    return str(built) if built.exists() else None


def table_names(path: Path) -> tuple[set[str], set[str]]:
    """The names with a row (their `chk` aliases too) and the globals."""
    text = path.read_text()
    functions: set[str] = set()
    globals_: set[str] = set()
    logical = re.sub(r"\\\n", " ", text)
    for line in logical.splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        match = re.match(r"global\s+([A-Za-z_][A-Za-z0-9_]*)\s*:", line)
        if match:
            globals_.add(match.group(1))
            continue
        if line.startswith(("class ", "function ", "type ")):
            continue
        match = re.match(r"([A-Za-z_][A-Za-z0-9_]*)\s*\(", line)
        if match:
            functions.add(match.group(1))
        for alias in re.findall(r"chk\(([A-Za-z_][A-Za-z0-9_]*)\s*:", line):
            functions.add(alias)
    return functions, globals_


class Declarations:
    """The functions and globals a set of headers declares."""

    def __init__(self) -> None:
        self.file = ""
        self.typedefs: dict[str, str] = {}
        self.records: dict[str, list[str]] = {}
        # name -> (header, result, [(type, name)], variadic, has a body)
        self.functions: dict[str, tuple[str, str, list[tuple[str, str]], bool, bool]] = {}
        self.globals: dict[str, tuple[str, str]] = {}
        self._memo: dict[str, bool] = {}

    def read(self, node: object, top: bool = True) -> None:
        if isinstance(node, list):
            for each in node:
                self.read(each, top)
            return
        if not isinstance(node, dict):
            return
        kind = node.get("kind")
        # Clang prints a location's file only where it changes.
        for key in ("loc", "range"):
            self._place(node.get(key))
        if kind == "TypedefDecl":
            kind_type = node.get("type", {})
            self.typedefs[node.get("name", "")] = kind_type.get(
                "desugaredQualType", kind_type.get("qualType", "")
            )
        elif kind == "RecordDecl" and node.get("name") and "inner" in node:
            self.records[node["tagUsed"] + " " + node["name"]] = self._fields(node)
        elif kind == "FunctionDecl" and top and node.get("name"):
            self._function(node)
        elif kind == "VarDecl" and top and node.get("storageClass") == "extern":
            self.globals.setdefault(node["name"], (self.file, self._type(node)))
        for key, value in node.items():
            if key in ("loc", "range"):
                continue
            if key == "inner":
                self.read(value, kind == "TranslationUnitDecl")
            elif isinstance(value, (dict, list)):
                self._places(value)

    def _places(self, node: object) -> None:
        if isinstance(node, list):
            for each in node:
                self._places(each)
        elif isinstance(node, dict):
            self._place(node)
            for value in node.values():
                if isinstance(value, (dict, list)):
                    self._places(value)

    def _place(self, at: object) -> None:
        if not isinstance(at, dict):
            return
        if "file" in at:
            self.file = at["file"]
        for key in ("spellingLoc", "expansionLoc", "begin", "end"):
            self._place(at.get(key))

    def _fields(self, node: dict) -> list[str]:
        """The types of a record's fields, an unnamed member's with them."""
        fields: list[str] = []
        for each in node.get("inner", []):
            if each.get("kind") == "RecordDecl" and not each.get("name"):
                fields += self._fields(each)
            elif each.get("kind") == "FieldDecl":
                text = self._type(each)
                if "(unnamed" not in text and "(anonymous" not in text:
                    fields.append(text)
        return fields

    @staticmethod
    def _type(node: dict) -> str:
        kind_type = node.get("type", {})
        return kind_type.get("qualType", "")

    def _function(self, node: dict) -> None:
        text = self._type(node)
        result = text.split("(", 1)[0].strip()
        params = [
            (self._type(each), each.get("name", ""))
            for each in node.get("inner", [])
            if each.get("kind") == "ParmVarDecl"
        ]
        body = any(
            each.get("kind") == "CompoundStmt" for each in node.get("inner", [])
        )
        earlier = self.functions.get(node["name"])
        self.functions[node["name"]] = (
            earlier[0] if earlier else self.file,
            result,
            params,
            bool(node.get("variadic")) or text.rstrip().endswith("...)"),
            body or (earlier[4] if earlier else False),
        )

    def pointer(self, text: str, depth: int = 0) -> bool:
        """Whether a value of the type is, or holds, a pointer."""
        # An array of what holds no pointer holds none (a parameter Clang
        # prints is already a pointer).
        text = re.sub(r"\[[^\]]*\]", "", text)
        if "*" in text or "(" in text or "va_list" in text:
            return True
        if depth > 8:
            return False
        if text in self._memo:
            return self._memo[text]
        self._memo[text] = False
        found = False
        for tag in re.findall(r"\b(?:struct|union) [A-Za-z_][A-Za-z0-9_]*", text):
            found = found or any(
                self.pointer(field, depth + 1) for field in self.records.get(tag, [])
            )
        for word in re.findall(r"[A-Za-z_][A-Za-z0-9_]*", text):
            if word in self.typedefs and self.typedefs[word] != text:
                found = found or self.pointer(self.typedefs[word], depth + 1)
        self._memo[text] = found
        return found

    def handle(self, text: str) -> bool:
        """A pointer to `void`, to a function or to a type with no fields."""
        pointee = text.rsplit("*", 1)[0].replace("const", "").strip()
        if "*" in pointee:
            return False
        if pointee in ("void", "FILE", "DIR") or "(" in text:
            return True
        resolved = self.typedefs.get(pointee, pointee)
        tag = re.search(r"\b(?:struct|union) [A-Za-z_][A-Za-z0-9_]*", resolved)
        return bool(tag) and tag.group(0) not in self.records


COUNT = re.compile(r"^(n|len|length|size|count|nbytes|buflen|bufsize|siz|nitems|nel|nelem|nmemb|maxlen|max|namelen|nbyte|bufsiz|.*_len|.*len|.*size)$")


def propose(name: str, entry: tuple, declarations: Declarations) -> str:
    """A row for a person to review."""
    _, result, params, variadic, _ = entry
    parts = []
    for index, (text, _) in enumerate(params):
        resolved = text
        for _ in range(4):
            word = resolved.replace("const", "").strip()
            if word in declarations.typedefs:
                resolved = declarations.typedefs[word]
        if "(*" in resolved or "(^" in resolved:
            parts.append("fn")
        elif "*" in resolved or "[" in resolved:
            const = "const" in resolved.rsplit("*", 1)[0]
            neighbor = None
            for near in (index + 1, index - 1):
                if 0 <= near < len(params) and COUNT.match(params[near][1] or ""):
                    if not declarations.pointer(params[near][0]):
                        neighbor = near
                        break
            if declarations.handle(resolved):
                if neighbor is not None and "void" in resolved:
                    parts.append(
                        f"{'r' if const else 'w'}:bytes(a{neighbor})"
                        f":null-if-zero(a{neighbor})"
                    )
                else:
                    parts.append("handle")
            elif const and re.search(r"\bchar\b", resolved) and resolved.count("*") == 1:
                parts.append("r:str")
            elif neighbor is not None and resolved.count("*") == 1 and re.search(r"\bchar\b", resolved):
                parts.append(
                    f"{'r' if const else 'w'}:bytes(a{neighbor})"
                    f":null-if-zero(a{neighbor})"
                )
            else:
                parts.append("r" if const else "rw")
        elif declarations.pointer(resolved):
            parts.append("other")
        elif re.search(r"\b(float|double)\b", resolved) or re.search(
            r"\b(struct|union)\b", resolved
        ):
            parts.append("other")
        else:
            parts.append("int")
    if variadic:
        parts.append("...")
    if result == "void":
        out = "void"
    elif declarations.pointer(result):
        out = "ptr"
    else:
        out = "int"
    return f"{name} ({', '.join(parts)}) -> {out};"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--cc", help="the compiler whose headers are read")
    parser.add_argument(
        "--table", default=str(ROOT / "lib" / "Core" / "LibrarySpec.txt")
    )
    parser.add_argument("--list", action="store_true")
    parser.add_argument("--propose", action="store_true")
    parser.add_argument(
        "--extensions",
        action="store_true",
        help="read the platform's own additions to the headers too",
    )
    parser.add_argument("--if-available", action="store_true",
                        help="succeed when no compiler can read the headers")
    args = parser.parse_args()

    cc = compiler(args.cc)
    if cc is None:
        if args.if_available:
            print("check-table: no compiler; skipped")
            return 0
        sys.exit("check-table: no compiler: pass --cc")
    view = EXTENDED if args.extensions else STANDARD
    rows, global_rows = table_names(Path(args.table))
    declarations = Declarations()
    read = []
    with tempfile.TemporaryDirectory() as scratch:
        probe = Path(scratch) / "probe.c"
        # The headers the platform has.
        for header in HEADERS:
            probe.write_text(f"#include <{header}>\n")
            if (
                subprocess.run(
                    [cc, "-fsyntax-only", "-w", *view, str(probe)],
                    capture_output=True,
                    check=False,
                ).returncode
                == 0
            ):
                read.append(header)
        probe.write_text(
            "".join(f"#include <{header}>\n" for header in read)
        )
        dump = subprocess.run(
            [
                cc,
                "-fsyntax-only",
                "-w",
                *view,
                "-Xclang",
                "-ast-dump=json",
                str(probe),
            ],
            capture_output=True,
            check=False,
        )
        if dump.returncode != 0:
            sys.stderr.write(dump.stderr.decode(errors="replace"))
            sys.exit("check-table: the headers do not compile")
        declarations.read(json.loads(dump.stdout))

    missing = []
    covered = 0
    uncrossed = 0
    for name, entry in sorted(declarations.functions.items()):
        header, result, params, variadic, body = entry
        # A vector variant of a <math.h> function takes and returns values.
        if name in ABSENT or name.startswith(("__builtin_", "_ZGV")):
            continue
        if any(part in header for part in OUTSIDE):
            continue
        crosses = declarations.pointer(result) and result != "void"
        crosses = crosses or any(declarations.pointer(text) for text, _ in params)
        if not crosses:
            uncrossed += 1
            continue
        # An inline function of a header is compiled with the unit.
        if body:
            continue
        if name in rows:
            covered += 1
            if args.list:
                print(f"row      {name}  ({header})")
            continue
        missing.append((name, entry))
    missing_globals = []
    for name, (header, text) in sorted(declarations.globals.items()):
        if not declarations.pointer(text) or name in ABSENT:
            continue
        if any(part in header for part in OUTSIDE):
            continue
        if name in global_rows:
            if args.list:
                print(f"global   {name}  ({header})")
            continue
        missing_globals.append((name, header, text))

    for name, entry in missing:
        if args.propose:
            print(f"{propose(name, entry, declarations)}  # {entry[0]}")
        else:
            params = ", ".join(text for text, _ in entry[2])
            print(
                f"check-table: no row: {entry[1]} {name}({params}"
                f"{', ...' if entry[3] else ''})  ({entry[0]})"
            )
    for name, header, text in missing_globals:
        if args.propose:
            print(f"global {name} : handle;  # {text}, {header}")
        else:
            print(f"check-table: no global row: {text} {name}  ({header})")
    print(
        f"check-table: {len(read)} headers, {covered} functions with a row, "
        f"{uncrossed} through which nothing crosses, {len(missing)} with no "
        f"row, {len(missing_globals)} globals with no row"
    )
    return 1 if missing or missing_globals else 0


if __name__ == "__main__":
    sys.exit(main())
