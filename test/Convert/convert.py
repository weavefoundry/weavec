#!/usr/bin/env python3
"""Converts a plain C program with `weavec fix` and compares what it does.

The program is built and run as it is written, then `weavec fix` rewrites a
copy, `weavec check` must find no error in it, and the copy, built as safe
code with and without optimization, must print what the original printed.

Usage: convert.py --weavec-cc <path> --weavec <path> --out <dir>
                  [--fortified] [--guarded <function>] <source>
where <source> is a C file or a directory of C files and headers.
--fortified gives the program the macros that macOS's <string.h> and <stdio.h>
define: `memmove(d, s, n)` is `__builtin___memmove_chk(d, s, n, size)` there.
--guarded declares the function WEAVEC_GUARDED first: the choice that
`weavec check` offers for one that divides a block among objects.
"""

import argparse
import os
import pathlib
import re
import shutil
import subprocess
import sys

STANDARD = "-std=gnu17"


def run(command: list[str], directory: pathlib.Path) -> subprocess.CompletedProcess:
    return subprocess.run(
        command,
        cwd=directory,
        env={**os.environ, "WEAVEC_CACHE_DIR": str(directory / "cache")},
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
        check=False,
    )


def fail(what: str, output: str) -> None:
    sys.exit(f"convert.py: {what}\n{output}")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--weavec-cc", required=True)
    parser.add_argument("--weavec", required=True)
    parser.add_argument("--out", required=True, type=pathlib.Path)
    parser.add_argument("--fortified", action="store_true")
    parser.add_argument("--guarded")
    parser.add_argument("source", type=pathlib.Path)
    options = parser.parse_args()
    dialect = [STANDARD]
    if options.fortified:
        header = pathlib.Path(__file__).resolve().parent / "Inputs" / "fortified.h"
        dialect += ["-include", str(header)]

    shutil.rmtree(options.out, ignore_errors=True)
    plain, safe = options.out / "plain", options.out / "safe"
    for copy in (plain, safe):
        if options.source.is_dir():
            shutil.copytree(options.source, copy)
        else:
            copy.mkdir(parents=True)
            shutil.copy(options.source, copy)
    sources = sorted(path.name for path in plain.glob("*.c"))

    def execute(directory: pathlib.Path, *flags: str) -> str:
        built = run(
            [options.weavec_cc, *dialect, *flags, *sources, "-o", "program", "-lm"], directory
        )
        if built.returncode != 0:
            fail(f"{' '.join(flags)} does not build", built.stdout)
        ran = run([str(directory / "program")], directory)
        return f"{ran.stdout}exit {ran.returncode}\n"

    if options.guarded:
        for path in safe.glob("*.[ch]"):
            text = path.read_text(encoding="utf-8")
            marked = re.sub(
                rf"^(?=\w.*\b{options.guarded}\(.*\{{$)",
                "WEAVEC_GUARDED ",
                text,
                flags=re.MULTILINE,
            )
            if marked != text:
                path.write_text("#include <weavec.h>\n" + marked, encoding="utf-8")

    expected = execute(plain, "-O1", "-w", "-fno-weavec")
    fixed = run([options.weavec, "fix", *sources, "--", *dialect], safe)
    checked = run([options.weavec, "check", *sources, "--", *dialect], safe)
    if checked.returncode != 0:
        fail("errors are left after 'weavec fix'", fixed.stdout + checked.stdout)
    for level in ("-O0", "-O2"):
        printed = execute(safe, level, "-fweavec-safe")
        if printed != expected:
            fail(f"the safe program at {level} prints", f"{printed}instead of\n{expected}")


if __name__ == "__main__":
    main()
