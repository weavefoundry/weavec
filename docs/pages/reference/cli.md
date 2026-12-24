---
title: Command line
description: Every option of weavec-cc and weavec-c++, with its default, from what a failed check does to the commands that audit a program and fix it for you.
lead: Every option WeaveC adds to Clang. Clang's own options for compiling and linking work too.
moved:
  reports: /reference/reports/
  bad-releases: /reference/reports/#bad-releases
  json-reports: /reference/reports/#json
  symbolization: /guides/reports/#when-there-is-no-line-number
  the-runtime: /reference/runtime/
  ledger-and-summary-line: /reference/ledger/
  report-and-verify-modes: /reference/cli/#-fweavec-checks
  check-modes: /reference/cli/#-fweavec-checks
  addresssanitizer-compatibility: /reference/compatibility/#addresssanitizer
  fortification-and-the-c-libraries-checks: /reference/compatibility/#fortification-and-hardening
keywords: [flags, options, command line, weavec-cc, weavec-c++]
---

```sh
weavec-cc [options] source.c -o program
weavec-c++ [options] source.cpp -o program
```

`weavec-cc` compiles C as `clang` does, and `weavec-c++` compiles and links C++ as `clang++` does. An option that starts with `-fweavec` or `--weavec` and is not listed here is an error. `weavec-cc --help-weavec` lists the ones your version has.

Most builds need none of these.

## Checks

### `-fweavec-checks`

`-fweavec-checks=trap|report|verify|none`. Default: `trap`. What a failed check does.

| Mode     | On a failed check                                                                               | Use it                                         |
| -------- | ----------------------------------------------------------------------------------------------- | ---------------------------------------------- |
| `trap`   | Prints a report and stops the program                                                           | Always, unless there is a reason not to        |
| `report` | Prints a report once for each place, and carries on                                             | To survey a program with many failures         |
| `verify` | As `trap`, and also keeps the guards it could have removed, to test that removing them is right | To test what the compiler and the rules assume |
| `none`   | Nothing is guarded, and the runtime is not linked                                               | For a component that cannot pay for its checks |

`report` gives no protection: the bad access goes ahead. A bad `free` stops the program in every mode. So do a failed library assertion, a division that has no result, and code that must not be reached.

### `-fweavec`

`-fweavec`, `-fno-weavec`. Default: on. `-fno-weavec` turns WeaveC off entirely. Like `-fweavec-checks=none`, it compiles as plain Clang, and `weavec.h` and `__WEAVEC__` are missing too. To leave one component of a project unguarded, prefer `-fweavec-checks=none`.

### `-fweavec-colors`

`-fweavec-colors`, `-fno-weavec-colors`. Default: on. Check that an access lands in the object its pointer came from. Off, an index that jumps over the gap into another object is not caught.

### `-fweavec-zero-init`

`-fweavec-zero-init`, `-fno-weavec-zero-init`. Default: on. Start locals of up to 4 KiB at zero, and with `-fweavec-safe` locals of any size. To change the limit, pass `-ftrivial-auto-var-init=zero -ftrivial-auto-var-init-max-size=<bytes>`.

### `-fweavec-asan-compat`

`-fweavec-asan-compat`, `-fno-weavec-asan-compat`. Default: on. Let the source see what [AddressSanitizer](/reference/compatibility/#addresssanitizer) defines.

## Safe code

### `-fweavec-safe`

`-fweavec-safe`, `-fno-weavec-safe`. Default: off. Make every function in the file [safe](/guides/safe-c/), apart from those in system headers. It is checked against [the rules](/reference/rules/) when it compiles.

Without it, `WEAVEC_SAFE` marks one function. With it, `WEAVEC_GUARDED` leaves one out.

The file also gets [defined results](/reference/undefined/) for arithmetic that C leaves undefined. Options that let the optimizer assume otherwise are refused, among them `-ffast-math`, `-Ofast`, `-fstrict-overflow` and `-fno-weavec-zero-init`. These Clang warnings become errors: `-Wreturn-type`, `-Winvalid-noreturn`, `-Wformat`, `-Wformat-security`, `-Wunsequenced`, and in C `-Wdeprecated-non-prototype`.

### `-fweavec-safe-checks`

`-fweavec-safe-checks=bounds|full`. Default: `bounds` with `-O1` and above, `full` without optimization. How much safe code is also checked when it runs. `bounds` makes [the fast build](/guides/builds/), which relies on the rules, and `full` the checked one, which keeps every guard as well.

### `-fweavec-safe-bounds`

<!-- since 0.26.0 -->

Version %VERSION% does not have this option.
<!-- /since -->

`-fweavec-safe-bounds=found|declared`. Default: `found`. What happens when safe code indexes a pointer that declares no bound. `found` looks the bound up when the function runs. `declared` makes it a compile error.

### `-fweavec-contracts`

<!-- since 0.26.0 -->

Version %VERSION% does not have this option.
<!-- /since -->

`-fweavec-contracts=<header>`. Include a header of [contracts](/guides/foreign-code/) in every file, so that you do not have to edit the sources. It can be given more than once.

### `-fweavec-safe-survey`

`-fweavec-safe-survey`, `-fno-weavec-safe-survey`. Default: off. Also check code that is not safe against the rules, and record what it would have to change in the ledger. Nothing is printed, and nothing fails to compile. [`--weavec-audit`](#--weavec-audit) and [`--weavec-fix`](#--weavec-fix) use the result.

## Records

### `-fweavec-summary`

`-fweavec-summary`, `-fno-weavec-summary`. Default: off, and on when a ledger is written. Print [one line for each file](/reference/ledger/#the-summary-line) that counts its accesses.

### `-fweavec-ledger`

`-fweavec-ledger=<path>`. Write [the ledger](/reference/ledger/): what was guarded, proved or left alone, access by access. End the path with `/` to write one file for each object into a directory. It turns on the summary line, too, unless you pass `-fno-weavec-summary`.

## Linking

### `-fweavec-rpath`

`-fweavec-rpath=<dir>`, `-fno-weavec-rpath`. Default: the toolchain's `lib/weavec`. Where the program looks for the runtime when it starts. Use `$ORIGIN` on Linux or `@loader_path` on macOS for the program's own directory. See [Ship a guarded program](/guides/deploy/).

### `-fweavec-definitions`

`-fweavec-definitions`, `-fno-weavec-definitions`. Default: on. Before a link, compare what safe files believe about the types, functions and globals they share, and stop if two disagree.

The link also stops when safe code calls a function that WeaveC did not compile and that has no contract. No option turns that off.

## Commands

These run instead of a compile.

### `--weavec-explain`

```sh
weavec-cc --weavec-explain owner-moved
```

Print the page of a rule, or of every rule with `all`. Alone, it lists them. The same pages are [on this site](/reference/rules/).

### `--weavec-audit`

```sh
weavec-cc --weavec-audit [--format=json] <ledger>...
```

Print [what safe code trusts](/guides/audit/), from ledgers or directories of them.

### `--weavec-fix`

```sh
weavec-cc --weavec-fix [options] <ledger>...
weavec-cc --weavec-fix [options] -- <compile command>
```

Write the changes that rule errors propose into your source, check again, and repeat until nothing changes. It works from the ledgers of a [survey](#-fweavec-safe-survey), or from one compile command. [Convert existing C](/guides/convert-c/) shows it at work.

| Option              |                                                                |
| ------------------- | -------------------------------------------------------------- |
| `--dry-run`         | Print the first round as a diff, and write nothing             |
| `--level=certain`   | Leave out the fixes that are only likely                       |
| `--no-mark`         | Do not add `WEAVEC_SAFE_FILE` to files that end with no errors |
| `--only=<path>,...` | Edit only files under these paths                              |
| `--rounds=<n>`      | Stop after this many rounds. Default: 16                       |
| `-j<n>`             | Run this many compiles at once                                 |

### `--weavec-fix-bounds`

<!-- since 0.26.0 -->

Version %VERSION% does not have this option.
<!-- /since -->

```sh
weavec-cc --weavec-fix-bounds[=certain|likely] [options] <ledger>...
```

Write declarations for the bounds that safe code [finds when it runs](/guides/safe-c/bounds/): those the compiler is certain of, or with `=likely` its best guesses too. It takes the options of `--weavec-fix`, except `--level` and `--no-mark`.

### `--weavec-symbolize`

```sh
weavec-cc --weavec-symbolize [<log>...]
```

Print saved reports with functions and lines in place of module offsets. Run it where the same binaries are. It passes JSON reports through [as they are](/guides/deploy/#read-a-report-from-the-field).

### `--help-weavec`

List WeaveC's options.

## What it sets for Clang

An ordinary compile also gets these, unless your command line says otherwise:

- line tables, as with `-gline-tables-only`. `-g0` at the end turns them off;
- on x86-64 Linux, frame pointers, which the runtime uses to walk the stack. `-fomit-frame-pointer` at the end turns them off;
- on glibc with optimization, `-D_FORTIFY_SOURCE=3`;
- in C++, `-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST` `-D_GLIBCXX_ASSERTIONS` and `-D_GLIBCXX_SANITIZE_VECTOR=1`;
- `-D__WEAVEC__=1`, and the directory of `weavec.h` on the include path.

`weavec-cc --version` prints Clang's version first, so configure scripts recognize it. WeaveC's own version, LLVM's, and the runtime's interface version follow.

## Debug information

On macOS, line tables stay in the object files. A command that compiles and links at once writes a `.dSYM` beside the program. When you link objects separately, keep them where they are, or run `dsymutil` on the program.

## Removed options

| Option                                                                                                                                                                                      | Instead                                                                                                             |
| ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------- |
| `-fweavec-typed`, `-fno-weavec-typed`                                                                                                                                                       | `-fweavec-safe`                                                                                                     |
| `-fweavec-runtime`, `-fno-weavec-runtime`                                                                                                                                                   | `-fweavec-checks=none`                                                                                              |
| `-fweavec-diagnose`, `-fweavec-budget=`, `-fweavec-unit-budget=`, `-fweavec-dump-analysis`, `-fweavec-analysis-stats=`, `-Wweavec*`                                                         | The analysis before 0.17 is gone, and so is the `weavec` tool. [Safe C](/guides/safe-c/) finds bugs at compile time |
| `-fweavec-require=`, `-fweavec-link=`, `-fweavec-link-budget=`, `-fweavec-ledger-format=`, `-fweavec-print-prelude`, `-fweavec-strict`, `-fweavec-stack-objects`, `-fweavec-global-objects` | Nothing                                                                                                             |
