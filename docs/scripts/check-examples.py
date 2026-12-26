#!/usr/bin/env python3
"""Compile and run the documentation's examples with a built weavec-cc.

The pages under docs/pages and the rules (resources/safe/rules.md) are the
source; a fenced block says how it is checked in the words after its language:

  ```c title="vec.c"            a file of the page, for its sessions
  ```diff lang="c" title="vec.c"  one edit to that file, made there
  ```console run                each `$ command` runs in the page's directory,
                                and prints what the page says
  ```c accepted                 compiles under -fweavec-safe
  ```c rejected <rule>          fails with an error of that rule; in rules.md
                                the rule is the section's
  ... declared                  under -fweavec-safe-bounds=declared

`c` blocks are the compiler's default C and `cpp` blocks C++20; both get the
headers below. In a session, addresses are not compared, nor the C library's
start-up frames, nor columns in stack frames (Darwin's symbolizer prints none),
and a line of `...` stands for any lines.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

DOCS = Path(__file__).resolve().parent.parent
RULES = DOCS.parent / "resources" / "safe" / "rules.md"
C_HEADERS = ("weavec.h", "pthread.h", "signal.h", "stdbool.h", "stddef.h", "stdint.h", "stdio.h",
             "stdlib.h", "string.h")
CXX_HEADERS = ("weavec.h", "algorithm", "array", "atomic", "bit", "condition_variable", "csignal",
               "signal.h", "cstdarg", "cstdint", "deque", "cstdio", "cstdlib", "cstring",
               "functional", "future", "initializer_list", "map", "memory", "mutex", "optional",
               "shared_mutex", "span", "string", "string_view", "thread", "unordered_map",
               "utility", "variant", "vector")
FENCE = re.compile(r"^```(\w+)([^\n]*)\n(.*?)^```$", re.S | re.M)
# The frames that call `main`, which the examples leave out. A C library without
# its symbols has one with no name.
STARTUP = re.compile(r"^\s+#\d+ 0x[0-9a-f]+ in (?:__libc_start\w*\b|_start\b|start\b|\? \(\S*/libc\.so)")
SHELL = re.compile(r"(?:Illegal instruction|Trace/breakpoint trap|Trace/BPT trap)")


def run(command, **options):
    return subprocess.run([str(part) for part in command], capture_output=True, text=True,
                          timeout=120, check=False, **options)


def normalized(output):
    """The lines of a session's output that do not depend on the machine."""
    lines = []
    for line in output.splitlines():
        if STARTUP.match(line) or SHELL.search(line):
            continue
        line = re.sub(r"0x[0-9a-f]+", "0x", line.rstrip())
        if re.match(r"\s+#\d+ ", line):
            line = re.sub(r"(:\d+):\d+$", r"\1", line)
        lines.append(line)
    return lines


def matches(expected, actual):
    """Whether `actual` is `expected`, where a line `...` stands for any lines."""
    if not expected:
        return not actual
    if expected[0].strip() == "...":
        return any(matches(expected[1:], actual[skip:]) for skip in range(len(actual) + 1))
    return bool(actual) and expected[0] == actual[0] and matches(expected[1:], actual[1:])


class Checker:
    def __init__(self, weavec_cc, temp):
        self.cc = weavec_cc
        self.cxx = weavec_cc.with_name("weavec-c++")
        self.temp = temp
        self.environment = {**os.environ, "PATH": f"{weavec_cc.parent}{os.pathsep}{os.environ['PATH']}"}
        self.counts = {"accepted": 0, "rejected": 0, "session": 0}
        self.errors = []
        # RFC 0046: a libc++ older than LLVM 20 (the Xcode 16 SDK's) declares
        # std::jthread only under _LIBCPP_ENABLE_EXPERIMENTAL.
        probe = temp / "jthread.cpp"
        probe.write_text("#include <thread>\nstd::jthread t;\n")
        self.threads = next((flags for flags in ([], ["-D_LIBCPP_ENABLE_EXPERIMENTAL"])
                             if run([self.cxx, "-std=c++20", "-fsyntax-only", probe, *flags]).returncode == 0), [])

    def compile(self, where, number, language, words, body, rule):
        """An `accepted` or `rejected` block."""
        cxx = language == "cpp"
        verdict = "accepted" if "accepted" in words else "rejected"
        source = self.temp / f"{re.sub(r'[^A-Za-z0-9]+', '-', where)}-{number}.{'cpp' if cxx else 'c'}"
        headers = CXX_HEADERS if cxx else C_HEADERS
        source.write_text("".join(f"#include <{h}>\n" for h in headers) + "#line 1 \"example\"\n" + body)
        command = [self.cxx, "-std=c++20", *self.threads] if cxx else [self.cc]
        if "declared" in words:
            command.append("-fweavec-safe-bounds=declared")
        compiled = run([*command, "-w", "-fsyntax-only", "-fweavec-safe", source])
        self.counts[verdict] += 1
        if verdict == "accepted":
            good = compiled.returncode == 0
        else:
            named = [word for word in words if word not in ("rejected", "declared")]
            wanted = named[0] if named else rule
            good = compiled.returncode != 0 and f"[weavec-safe:{wanted}]" in compiled.stderr
        if not good:
            self.errors.append(f"{where}, line-numbered from the block's first line: a {verdict} example "
                               f"({language}) is not:\n{body}\n{compiled.stderr or '(it compiles)'}")

    def session(self, where, directory, body):
        """A `console run` block: each command, and what it prints."""
        steps = []
        for line in body.splitlines():
            if line.startswith("$ "):
                steps.append((line[2:], []))
            else:
                steps[-1][1].append(line)
        for command, expected in steps:
            result = run(["bash", "-c", command], cwd=directory, env=self.environment)
            self.counts["session"] += 1
            actual = normalized(result.stdout + result.stderr)
            if not matches(normalized("\n".join(expected)), actual):
                self.errors.append(f"{where}: `{command}` printed\n{result.stdout}{result.stderr}\nand not\n"
                                   + "\n".join(expected))

    def edit(self, where, file, body):
        """A `diff` block: the lines it keeps and removes are in the file, once."""
        lines = body.splitlines()
        before = "".join(line[1:] + "\n" for line in lines if not line.startswith("+"))
        after = "".join(line[1:] + "\n" for line in lines if not line.startswith("-"))
        text = file.read_text() if file.exists() else ""
        if text.count(before) != 1:
            self.errors.append(f"{where}: this edit is not of one place in {file.name}:\n{body}")
        file.write_text(text.replace(before, after, 1))

    def page(self, path):
        where = str(path.relative_to(DOCS.parent))
        directory = self.temp / re.sub(r"[^A-Za-z0-9]+", "-", where)
        directory.mkdir()
        for number, match in enumerate(FENCE.finditer(path.read_text())):
            language, meta, body = match.groups()
            title = re.search(r'title="([^"]+)"', meta)
            words = re.sub(r'\w+="[^"]*"', "", meta).split()
            if "accepted" in words or "rejected" in words:
                self.compile(where, number, language, words, body, None)
            elif language == "console" and "run" in words:
                self.session(where, directory, body)
            elif language == "diff":
                if title:
                    self.edit(where, directory / title[1], body)
            elif title and "\n" in body:
                file = directory / title[1]
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_text(body)

    def rules(self):
        """The rules' examples, each under its section's rule (RFC 0043 section 12)."""
        jobs = []
        for section in RULES.read_text().split("\n## ")[1:]:
            rule = section.split("\n", 1)[0]
            for number, match in enumerate(FENCE.finditer(section)):
                language, meta, body = match.groups()
                if {"accepted", "rejected"} & set(meta.split()):
                    jobs.append((f"rules.md, {rule}", number, language, meta.split(), body, rule))
        return jobs


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--weavec-cc", required=True, type=Path, help="the weavec-cc compiler")
    parser.add_argument("pages", nargs="*", type=Path, help="only these pages (by default, every page and the rules)")
    args = parser.parse_args()
    pages = [page.resolve() for page in args.pages] or sorted((DOCS / "pages").rglob("*.md*"))
    with tempfile.TemporaryDirectory() as temp, ThreadPoolExecutor(os.cpu_count()) as pool:
        checker = Checker(args.weavec_cc.absolute(), Path(temp))
        work = [pool.submit(checker.page, page) for page in pages]
        if not args.pages:
            work += [pool.submit(checker.compile, *job) for job in checker.rules()]
        for job in work:
            job.result()
    counts = checker.counts
    if not args.pages and min(counts.values()) < 8:
        checker.errors.append(f"too few examples were found: {counts}")
    if checker.errors:
        print("\n\n".join(checker.errors))
        sys.exit(f"{len(checker.errors)} documentation examples failed")
    print(f"Documentation examples passed: {counts['accepted']} accepted, {counts['rejected']} rejected, "
          f"{counts['session']} commands run.")


if __name__ == "__main__":
    main()
