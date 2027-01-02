---
title: The weavec command
description: 'weavec check, fix, explain, audit, new and agents: check a whole project against the rules of Safe C and Safe C++ in seconds, as text or JSON, and let the compiler write the fixes it can.'
lead: One command for a project. weavec-cc and weavec-c++ compile a file, and weavec works on all of them.
keywords:
  [
    weavec check,
    weavec fix,
    weavec explain,
    weavec audit,
    weavec new,
    weavec agents,
    weavec symbolize,
    cargo check,
    compile_commands.json,
  ]
---

<!-- since 0.26.0 -->

Version %VERSION% does not have this command. Its options `weavec-cc --weavec-fix`, `--weavec-audit` and `--weavec-explain` do part of the same.
<!-- /since -->

```sh
weavec <command> [options]
```

`weavec <command> --help` describes each. It comes with the compilers, in the same directory.

## weavec check

```sh
weavec check [options] [<path>...] [-- <flags>...]
```

Check a project against [the rules](/reference/rules/), without building it:

```console
$ weavec check
src/cache.cpp:41:11: error: 'entry' points into 'entries_', which 'push_back' may have changed [weavec-safe:stale-borrow]
   41 |     touch(entry);
      |           ^
src/cache.cpp:40:14: note: changed here; take 'entry' again after this, or keep an index instead of a reference
   40 |     entries_.push_back(e);
      |              ^
note: also at src/cache.cpp:58:9

weavec: 2 errors from 1 cause in 1 file (14 compiles checked, 11 unchanged; 0.8 s)
weavec: 'weavec explain stale-borrow c++' has the rule and examples
```

An error in a header appears once, however many files include it. Errors with the same cause appear as one, with a list of the places. Errors of the language, such as a name that is not declared, come first.

**Which files.** All of those in `compile_commands.json`, each with its own flags. It is looked for in the current directory, in its parents up to the root of the repository, and in their `build*` and `out*` directories. If there are several, it takes one that says `-fweavec-safe`, and of those the newest, and says which. It also says when a `CMakeLists.txt` is newer than the build's configuration. A build where every compile says `-fno-weavec` has nothing to check, and that is a failure. CMake writes it with `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`, Meson always, and [Bear](https://github.com/rizsotto/Bear) for any other build. The build may use another compiler. A path limits the check to one file or directory. For a header, that is the files that include it.

Without such a file, name the sources, and give the flags after `--`:

```sh
weavec check src -- -std=c++20 -Iinclude
```

**How it checks.** As `-fweavec-safe` does, whether the build has that flag or not. A file whose contents, headers and flags are the same as last time is not compiled again. When every file is checked, so is what a link would find: [definitions that disagree](/reference/rules/definition-mismatch/) and [calls without a contract](/reference/rules/foreign-call/).

| Option                  |                                                                                                                   |
| ----------------------- | ----------------------------------------------------------------------------------------------------------------- |
| `-p <path>`             | The compile database, or its directory                                                                            |
| `--format=json`         | Print [JSON](#json), one object to a line                                                                         |
| `--limit=<n>`           | Print this many causes. Default: 30. `0` prints all                                                               |
| `--warnings`            | Print the compiler's warnings too                                                                                 |
| `--as-built`            | Check only what the build compiles as safe, for a project that is converted file by file                          |
| `--deny-exempt`         | Reject what the rules do not cover: each `WEAVEC_GUARDED` and `WEAVEC_UNSAFE`, and each `WEAVEC_FOREIGN` contract |
| `--allow-exempt=<path>` | The same, except in this file or directory. May be given more than once                                           |
| `--no-cache`            | Check every file again                                                                                            |
| `-j<n>`                 | Compile this many files at once. Default: one for each processor                                                  |

The exit status is 0 without errors, 1 with errors, and 2 if the check could not be made.

`--deny-exempt` is to a project what `#![forbid(unsafe_code)]` is to a Rust crate. Put it in CI, with an `--allow-exempt` for the directory where exceptions belong.

Results are kept in `weavec` in your cache directory (`$XDG_CACHE_HOME`, or `~/.cache`), or in `$WEAVEC_CACHE_DIR`.

### JSON

`--format=json` prints an object for each cause, and a last one for the summary. This is one of them, on several lines:

```json
{
  "kind": "error",
  "rule": "escape",
  "message": "'sink' is stored where it outlives the call; its parameter must say so",
  "file": "src/log.h",
  "line": 14,
  "column": 45,
  "function": "Logger::attach",
  "notes": [{ "message": "…", "file": "src/log.h", "line": 14, "column": 15 }],
  "fixes": [
    {
      "level": "certain",
      "text": "…",
      "edits": [
        {
          "file": "src/log.h",
          "line": 14,
          "column": 21,
          "offset": 310,
          "remove": "",
          "insert": "WEAVEC_ESCAPES "
        }
      ]
    }
  ],
  "also": [{ "file": "src/log.h", "line": 22, "column": 9 }]
}
```

`rule` is `null` for an error of the language. `level` is [`certain`, `likely` or `choice`](/reference/rules/fix/). Paths under the current directory are relative to it.

```json
{
  "kind": "summary",
  "schema": 1,
  "errors": 7,
  "causes": 3,
  "shown": 3,
  "fixable": 1,
  "files": 14,
  "failed": 2,
  "checked": 3,
  "cached": 11,
  "exempt": 0,
  "neverReturn": [],
  "unlisted": [],
  "missing": [],
  "milliseconds": 812
}
```

`unlisted` has the sources next to the checked ones that no compile command names, and `missing` those that a command names and that are gone. `neverReturn` has the functions that always end the program and do not say so with `_Noreturn`. New fields may be added in any version. `schema` goes up when one is removed or changes its meaning.

## weavec fix

```sh
weavec fix [options] [<path>...] [-- <flags>...]
```

Write the changes that rule errors propose into your source, check again, and repeat until nothing changes. It edits files, so commit first. It finds the project as `check` does. In place of a path, it also takes the ledgers of a build with [`-fweavec-safe-survey`](/reference/cli/#-fweavec-safe-survey). [Convert existing C](/guides/convert-c/) shows it at work.

| Option              |                                                                |
| ------------------- | -------------------------------------------------------------- |
| `-p <path>`         | The compile database, or its directory                         |
| `--dry-run`         | Print the first round as a diff, and write nothing             |
| `--level=certain`   | Leave out the fixes that are only likely                       |
| `--no-mark`         | Do not add `WEAVEC_SAFE_FILE` to files that end with no errors |
| `--only=<path>,...` | Edit only files under these paths                              |
| `--rounds=<n>`      | Stop after this many rounds. Default: 16                       |
| `--bounds`          | Write bounds instead, see below                                |
| `-j<n>`             | Run this many compiles at once                                 |

A file that does not compile is left out, with a line that says why, and the others are fixed.

`weavec fix --bounds` writes declarations for the bounds that safe code [finds when it runs](/guides/safe-c/bounds/): those the compiler is certain of, or with `--bounds=likely` its best guesses too.

## weavec explain

```sh
weavec explain owner-moved
```

Print the page of a rule, or of every rule with `all`. Alone, it lists them. A long page prints its beginning and numbers its other parts: `weavec explain escape 3` prints the third, and `weavec explain escape all` every one. `weavec explain escape c++` prints what the rule says of C++. The same pages are [on this site](/reference/rules/). `weavec explain bad-cast` explains a [report](/reference/reports/) of a program that stopped, by its kind.

## weavec audit

```sh
weavec audit [options] [<path>...] [-- <flags>...]
```

Print [what safe code trusts](/guides/audit/). It finds the project as `check` does and compiles each file once, or it reads the ledgers that you name. `--format=json` prints [the lists as data](/reference/ledger/#the-audit).

## weavec new

```sh
weavec new [--lang=c|c++] [--name=<name>] <directory>
```

Start a project in Safe C++, or Safe C with `--lang=c`: a small program, a test, `CMakeLists.txt` with presets for [a checked and a fast build](/guides/builds/), and an `AGENTS.md` for the coding agent that goes on with it. It never writes over a file.

## weavec agents

```sh
weavec agents [--lang=c|c++] >> AGENTS.md
```

Print the instructions that `new` gives an agent, for [a project that exists](/guides/agents/).

## weavec symbolize

```sh
weavec symbolize [<log>...]
```

Print saved reports with functions and lines in place of module offsets. Run it where the same binaries are. It names the frames of JSON reports too, and leaves the rest of each line as it is.
