# RFC 0059: Check the project

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-24
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Moves the commands of
  [RFC 0040](0040-actionable-reports.md) §4.2 (`--weavec-symbolize`),
  [RFC 0042](0042-typed-memory.md) (`--weavec-audit`),
  [RFC 0043](0043-ownership.md) §12 (`--weavec-explain`),
  [RFC 0049](0049-errors-that-carry-their-fix.md) §6 (`--weavec-fix`) and
  [RFC 0056](0056-bounds-without-declarations.md) §8
  (`--weavec-fix-bounds`) from `weavec-cc` to a command of their own,
  `weavec`, and extends the ledger's `errors` (RFC 0049 §7). The rules, the
  guards, the runtime and what is guaranteed are unchanged.

## Summary

An agent that writes Rust runs one command, `cargo check`, and reads one
answer: every error of the project, once each, as text or as data, in the
seconds it takes to parse what changed. An agent that writes safe C or C++
has a compiler. It finds the files and their flags itself, compiles them one
by one or through a build that stops at the first failure, reads a header's
error once for each file that includes it, and learns nothing about the
program as a whole until a link.

This RFC adds the command. `weavec check` checks a whole project against the
rules, in parallel, without building it, and prints each cause once.
`weavec fix`, `weavec explain` and `weavec audit` replace
`weavec-cc --weavec-*` and work on a project too. `weavec new` starts one,
with instructions for the agent that will write it. And a project can say
that nothing in it may be exempt from the rules, which is what
`#![forbid(unsafe_code)]` says in Rust.

## Motivation

### What a port is made of

The unit of work of a rewrite is a round: edit, check, read, edit. RFC 0049
made one error say what to write, and RFC 0056 removed the declarations that
cost a round each. What a round costs around the error was never looked at:

- **Finding out how to check.** `weavec-cc -fsyntax-only -fweavec-safe
  <flags> <file>` needs `<flags>`, which are in a build system or in
  `compile_commands.json`. Agents write a script for it, or run the build.
- **A build stops early and says things twice.** `ninja` stops at the first
  failing file. With `-k 0`, a rule error in a header is printed by every
  file that includes it.
- **One cause, many errors.** RFC 0049 counted 785 `index-single` errors
  that name 138 pointers. An agent pays for each line it reads, and the
  third error about a declaration says nothing the first did not.
- **The text is the interface.** RFC 0049 found that a conversion's agent
  had written a regular expression over the messages. The ledger has the
  data, but as a file per unit, in a format made for the audit. SARIF, the
  other choice, is Clang's, which calls it unstable, and it does not have
  the fixes' levels.
- **The rules can be left.** `WEAVEC_GUARDED` is one word, and an agent that
  has failed twice will write it. The audit lists such functions, for
  whoever runs it and reads it. Nothing fails.
- **The link finds the rest.** `definition-mismatch` and `foreign-call`
  (RFC 0051 §5, RFC 0057 §7) are found by the link, after every file has
  compiled, when an agent believes it is done.

### What this is worth

None of these changes what is safe. They change how often an agent finds
out, and how much it reads to do so. That is the comparison with Rust that
people make when they choose what to rewrite a codebase into.

## Soundness

Nothing here removes a guard, relaxes a rule or changes generated code.

- **Bugs caught.** The same errors as a build with `-fweavec-safe`, earlier.
- **Bugs deliberately not caught.** `weavec check` runs no code generation,
  so an error that only the back end reports is still the build's. It checks
  what the compile commands name: a file no command compiles is not checked,
  and the summary says how many files were.
- **Accepted false traps.** None.
- **Assumptions.** A cached result (§5) is used only if the compiler, the
  command and the contents of every file of the project that the unit read
  are the same. System headers are assumed to be unchanged while the
  compiler is, except that their size and time of change are compared.

## Detailed design

### 1. `weavec`

`weavec` is `weavec-cc` under another name, a link to the same program, as
`weavec-c++` is. Its first argument is a command:

```text
weavec check     check a project, or some of its files, against the rules
weavec fix       write the fixes that errors carry
weavec explain   print a rule's page
weavec audit     list what safe code trusts
weavec new       start a project
weavec agents    print instructions for a coding agent
weavec symbolize name the frames of a saved report
```

`weavec-cc --weavec-check`, `--weavec-fix`, `--weavec-fix-bounds`,
`--weavec-explain` and `--weavec-audit` are gone; each is an error that
names the new command. `--weavec-symbolize` stays, undocumented, because
the runtime starts it.

The last note of a rule error becomes `'weavec explain <rule>' explains this
rule`.

### 2. Which files

`weavec check [options] [<path>...] [-- <flags>...]`:

- **With a compile database.** `compile_commands.json` is taken from
  `-p <dir>`, or else from the current directory or a parent, or a `build*`
  or `out*` directory in one. Every C and C++ command in it is a unit.
  A `<path>` restricts the check to the units whose source it is or
  contains; a header selects the units that read it when they were last
  checked, and all of them when that is not known.
- **With `--`.** Each `<path>` is a source, or a directory whose sources are
  taken, and is compiled with the flags given.
- **With neither** a database nor `--`, sources are compiled with no flags,
  and the summary says so.

A unit is compiled with its own command, by this compiler, with
`-fsyntax-only -fweavec-safe` and without its outputs. `--as-built` leaves
out `-fweavec-safe`, for a project that is converted file by file: only what
the build would reject is an error. Commands for other languages are
skipped.

### 3. What it prints

Errors are merged before they are printed:

- the same error, reached from several units, is one;
- errors of one rule about the same subject (RFC 0049 §1) are one _cause_:
  the first place is printed in full, and the others as a list of places.

Causes are ordered so that the first is worth reading first: errors of the
language itself, then those of a file in the order they appear in it. A
file that others include comes before them.

```text
src/cache.cpp:41:16: error: 'entry' points into 'entries_', which 'push_back' may have changed [stale-borrow]
   41 |     touch(entry);
      |           ^
src/cache.cpp:40:14: note: changed here; take 'entry' again after this, or keep an index
   40 |     entries_.push_back(e);
      |              ^
  = also at src/cache.cpp:58:9, 63:9

weavec: 7 errors from 3 causes in 2 of 14 files (0.8 s)
weavec: 'weavec fix' can write 1 of them; 'weavec explain stale-borrow' has examples
```

`--limit=<n>` stops after `n` causes (default 30, 0 for all) and says how
many are left. Warnings are not printed unless `--warnings` is given.

The exit status is 0 if there is no error, 1 if there is one, and 2 if the
check could not be made.

### 4. As data

`--format=json` prints one JSON object for each cause, one to a line, and a
last one for the summary:

```json
{"kind":"error","rule":"stale-borrow","message":"…","file":"src/cache.cpp","line":41,"column":16,"function":"Cache::touch_all","notes":[{"message":"…","file":"src/cache.cpp","line":40,"column":14}],"fixes":[{"level":"likely","text":"…","edits":[{"file":"…","line":12,"column":3,"offset":301,"remove":"","insert":"…"}]}],"also":[{"file":"src/cache.cpp","line":58,"column":9}]}
{"kind":"summary","schema":1,"errors":7,"causes":3,"files":14,"failed":2,"checked":3,"cached":11,"exempt":0,"seconds":0.8}
```

`rule` is null for an error of the language. Paths are relative to the
current directory when they are below it. A field may be added in any
version; removing or changing one raises `schema`.

To carry this, an entry of the ledger's `errors` gains `notes`, and a ledger
gains `diagnostics`: the compile's errors and warnings that are not a
rule's. The ledger's version rises.

### 5. Only what changed

A unit's result is kept in the user's cache directory, under a key made of
the compiler's build, the command and its directory. It is used again when
every file it read is unchanged. `--no-cache` checks everything again.

### 6. What the link would find

`weavec check` compares the records of the units it checked as a link does
(RFC 0051 §5.2, RFC 0057 §7): `definition-mismatch` between two of them,
and, when it checked every unit of the database, a call from safe code to a
function that no unit defines and nothing describes (`foreign-call`).

### 7. Nothing exempt

`--deny-exempt` makes every exemption an error, with the tag
`[weavec-safe:exempt]`: a `WEAVEC_GUARDED` function, a `WEAVEC_UNSAFE`
region, and a declared `WEAVEC_FOREIGN` contract. `--allow-exempt=<path>`
names a file or directory where they may be, and implies it. The summary
counts exemptions in any case, so that a check that passes still says what
it did not check.

This is a property of the project, so it belongs in its instructions and in
CI, not in the compiler's flags: a build is not stopped by it.

### 8. `weavec fix`, `weavec audit`

`weavec fix [options] [<path>...] [-- <flags>...]` finds its units as
`check` does, surveys them, and then does what RFC 0049 §6 says. It still
accepts ledgers. `--bounds[=certain|likely]` is what `--weavec-fix-bounds`
was. `weavec audit` accepts ledgers, or finds units and surveys them.

### 9. `weavec new`, `weavec agents`

`weavec new [--lang=c|c++] <dir>` writes a project that builds, passes
`weavec check --deny-exempt` and has a test: `CMakeLists.txt`, presets for
the checked and the fast build, a source, a test, `.gitignore` and
`AGENTS.md`. It refuses a directory that has any of them.

`weavec agents` prints the part of `AGENTS.md` that is about memory safety,
for a project that exists. The text is a file of the resources, one for both
uses and for the site's page, and is tested as the examples are.

### 10. Stages and gates

- **S1** `weavec`, the moved commands, `check` with its merging and JSON.
- **S2** the cache; the link's checks; `--deny-exempt`.
- **S3** `new`, `agents`, the documentation.
- **G1** The corpus's C and C++ projects: `check` reports the errors that
  compiling each unit reports, and no others.
- **G2** A second `check` of a project with nothing changed takes at most a
  tenth of the first.
- **G3** Fresh agents write the same programs in Safe C++ and in Rust, with
  only `weavec agents` and the commands. Each rejection of a correct program
  is recorded and is a bug.

## Annotation surface

None.

## Diagnostics

`[weavec-safe:exempt]`, by `weavec check --deny-exempt` only:

```text
src/fast.cpp:12:6: error: 'hash' is exempt from the rules (WEAVEC_GUARDED) [weavec-safe:exempt]
note: write it as safe code; or, if it cannot be, allow it with --allow-exempt=src/fast.cpp
```

## Drawbacks

- A second name for the program, and commands that move. WeaveC is 0.x, and
  the old spellings say where they went.
- Merging errors by subject hides that a cause has many places behind a
  list. The JSON has all of them.
- The project's files are parsed again by the build that follows a check.

## Alternatives

- **Leave it to the build system**, with `-fweavec-safe` and `-k 0`. It is
  what people do today; the _Motivation_ says what it costs.
- **SARIF.** Large, not stable in Clang, and without levels for fixes. It
  remains available through Clang's own option.
- **A language server or an MCP server.** Agents have a shell. A command
  that prints lines works in all of them, in CI and for a person.
- **A build system of our own.** CMake and `compile_commands.json` are what
  C and C++ projects have, and what models know.

## Prior art

`cargo check` (one command, merged and rendered diagnostics, JSON lines,
`--explain`), `rustfix` (levels of applicability), `ruff check` (causes,
speed, a cache keyed by contents), `clang-tidy -p` (the database).

## Unresolved questions

- Whether `--limit`'s default helps an agent or makes it ask twice.

## Future work

- `weavec check --watch`.

## Implementation amendments

1. **The tag (§3).** An error ends in `[weavec-safe:<rule>]`, as the
   compiler prints it, and not in `[<rule>]`: the two outputs are searched
   for the same text.
2. **The other places (§3)** are a note, `note: also at
   src/cache.cpp:58:9, 63:9`. A path is not repeated for places in one
   file.
3. **One error for a rule at a place.** Two messages of one rule at one line
   and column say one thing twice (a call and the call inside it, a
   template's instances); the first is kept. The compiler prints both.
4. **The summary (§3)** counts what was reused:
   `weavec: 7 errors from 3 causes in 2 files (14 compiles checked, 11
   unchanged; 0.8 s)`. It also names the sources beside the project's that
   no compile command has, which are not checked, and says when the build
   does not compile files as safe.
5. **The JSON summary (§4)** has `milliseconds` instead of `seconds`, and
   `unlisted` and `missing`, the sources with no command and the paths that
   match nothing. `file` is the number of files, `checked` that of compiles.
6. **The cache (§5)** keeps the time and size of each file a unit read, and
   its hash, so that a file written again with the same text is unchanged. A
   unit whose command changed is another unit.
7. **`foreign-call` (§6)** is reported at the call, with what the contract
   would be. It is not looked for when a unit did not compile (an error that
   is a warning of Clang made one, as `-Wformat`, does not count), when a unit is
   built with `-fno-weavec`, or when paths restrict the check.
   `definition-mismatch` compares the units of one target, as far as the
   database says which those are: two programs of a project may each have a
   `struct options`.
8. **What does not say it is safe (§7)** and is not checked under
   `--as-built` is not called exempt; the summary counts those functions
   apart.
9. **`weavec fix` (§8)** marks a file `WEAVEC_SAFE_FILE` only when its
   functions are not compiled as safe already. Its compiles have no limit on
   the number of errors.
10. **`weavec symbolize`** stays a command, for a saved report; the runtime
    starts it by the option's old name.
11. **A file that says `WEAVEC_SAFE_FILE`** is compiled as safe, whatever
    its flags, and the summary's count of files that are not leaves it out.
    The unit's ledger says so (`config.safeFile`).
12. **`exempt` is a page of `weavec explain`**, as every tag that `check`
    prints is.
13. **`weavec fix` leaves nothing in the project** but its edits. Its log,
    the ledger the audit reads and what it took out are in the cache
    (`fix-<version>/<hash of the database's path>`); over ledgers they stay
    beside them, as RFC 0049 has it. When it ends with more errors than it
    began with, it says why.
14. **Functions that end the program.** Without `_Noreturn`, the rules follow
    the path after a call of `die()`, where nothing was allocated, and the
    error is there. When an error is about owners, `check` names the
    functions Clang finds never to return and that do not say so
    (`-Wmissing-noreturn`; in JSON the summary's `neverReturn`).
15. **An annotation at the wrong side of its name.** Most annotations are a
    part of the pointer's type and go before the name;
    `WEAVEC_LIFETIMEBOUND` is the parameter's and goes after it. Clang's
    errors for the wrong one name the attribute behind the macro
    ("'clang::annotate_type' attribute cannot be applied to a declaration").
    `weavec check` says where the annotation goes and how the declaration is
    written then, with the edit in JSON. An error on a line that uses an
    annotation in a file that reads no `weavec.h` says to include it. Test
    `test/Driver/check-misplaced.c`.
15. **A program and its libraries (§6).** The units were compared within each
    target of the build, so a header and a source that disagree across a library
    and the program that links it (the layout `weavec new` makes) passed the
    check and failed the link. A database does not say what is linked with what. A
    target is now compared together with the targets that define the functions
    its units declare, and those with theirs. A function that two libraries
    define ties the target to neither, and a target with a `main` is no library.
    A bound's parameters are compared by their positions, there and at a link
    (`weavec-defs 4`): `WEAVEC_COUNTED_BY(size)` and `WEAVEC_COUNTED_BY(count)`
    on the same parameter are one bound. Test `test/Driver/check-targets.c`.
16. **Which build is checked** (§2). Of several compile databases, `weavec
    check` took the one written last, and a build with `-fno-weavec`, made to
    compare speeds, then said that there were no errors, with 0. It takes one
    that says `-fweavec-safe` first, then one that WeaveC compiles, and the last
    written of those that are equal. If every compile that it was given says
    `-fno-weavec`, it says that nothing was checked, and fails. Test
    `test/Driver/check-builds.c`.
17. **What a run left out, and which build it read.** `weavec fix <file>...`
    wrote nothing if any unit that reads a named header did not compile, and
    named that unit alone. A unit that does not compile is now left out, each
    with its first error, and the others are fixed; if every one fails, the
    error is what it was. A fix that rests on what *no* file does (RFC 0061,
    amendments 25 and 27; RFC 0063 §5) stays a choice then, as the file left out
    may do it. And `weavec check` says which compile database it used if it
    found several (a plain build beside a checked one), and names a
    `CMakeLists.txt` that changed after the build was configured, whose new
    sources and flags it can't know. Tests: `test/Driver/safe-fix-left-out.c`,
    `check-builds.c`.
18. **Several programs in one target.** The files of a command line, or of a
    build that says no targets, may have more than one `main` (a tool and its
    tests). What their link would compare was then not compared at all, so that
    `weavec check` said "no errors" of a program whose link failed. Each `main`
    now makes a program of its file and the files that define what those use, if
    only one file does, and each is compared. The names are the ledger's: in C++
    the comparison between targets (amendment 15) looked for a function's symbol
    among names without parameters and found none. Test
    `test/Driver/check-two-programs.cpp`.
19. **`explain` explains reports too.** A program that stopped names a kind,
    `bad-cast`, that is no rule, and `weavec explain bad-cast` said that there
    is no such rule. It now prints the section of the reports reference
    (`docs/pages/reference/reports.md`, embedded as the rules' pages are): what
    the report means and what usually causes it. A name that is a rule's is the
    rule's page. Test `test/Driver/explain.c`.

## Measured gates

On the development container (Linux x86-64, 4 cores).

**G1. No difference**: met. For six projects of Ubuntu's archive, the
errors that `check` counts were compared with those that each unit's own
compile prints, as sets of file, line, column and rule: tinyxml2 (243
errors, 180 causes), jsoncpp (250, 243), leveldb (636, 429), yaml-cpp (140,
70), re2 (1,208, 728) and fmtlib (91, 87). None is missing and none is
added. Merging leaves 68% of the errors to read.

**G2. A second check**: met. re2 takes 7.7 s and then 0.22 s; leveldb 3.4 s
and then 0.11 s; the others less than a twentieth of their first check.

**G3. Fresh agents**: not met yet; each trial names what to change next. An
agent that knew only `weavec agents` and the commands did each of these, and
wrote down every error as a real mistake, a matter of how the program says it,
or a correct program rejected.

| Trial                                                      | Checks | Real | Style | Rejected though correct |
| ---------------------------------------------------------- | ------ | ---- | ----- | ----------------------- |
| An interpreter, written in Rust (the baseline)             | 4      | 1    | 7     | 0                       |
| The same, written in Safe C++                              | 14     | 1    | 5     | 12                      |
| tree 2.3.2, 4,713 lines of C, converted to Safe C, no part exempt | 22     | 10   | 125   | 25 (and 6 errors made by `weavec fix`) |
| cJSON 1.7.17, 5,266 lines of C, converted to Safe C, no part exempt | 18     | 5    | 15    | 9                       |
| jansson, the whole library, converted to Safe C            | 22     | 3    | 11    | 17                      |
| A key-value store, 3,270 lines, written in Safe C          | 17     | 0    | 13    | 14                      |
| A spreadsheet, 3,783 lines with its tests, written in Safe C++ | 19     | 0    | 9     | 11                      |

The converted tree prints what the original does on 2,285 command lines, once
the original is given values for two variables that it reads uninitialized
and a total that it overwrites (97 of the lines differ without that). The conversion found 16 bugs in it, and
the original compiled as it is by `weavec-cc`, with no annotation, stops at
each of the seven that read or write out of bounds. The trials' rejections of
correct code are fixed with a test each as they are found; the next trial says
whether that was enough.

In the later four, `weavec fix` wrote 16 lines, removed 12 and changed 150 of
cJSON's, and the agent then wrote 472, removed 200 and changed 321. The
converted cJSON behaves as the original does in 1,599 runs of its tests and of
generated texts; the conversion found 12 bugs in it. In a fast build it parses,
prints and copies in about three times the time of `cc -O2`, and deletes in the
same. The two programs that were written from nothing made no real mistake that
the compiler found, and one that a report found when the program ran. The
trials also found three errors of memory that the rules had let through, one
compiler crash and one hang. Each of these, and each correct program that was
rejected, was fixed with a test, or is listed as a limit in the guides.
