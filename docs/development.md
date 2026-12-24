# Developer guide

Build WeaveC, test a change, and find out what the guards did. [The architecture](architecture.md) explains how the parts fit together, and [CONTRIBUTING.md](../CONTRIBUTING.md) covers pull requests, code style and commit messages.

## What you need

| Tool | Version | Notes |
| --- | --- | --- |
| LLVM and Clang libraries | 23, or 20 at least | With their CMake packages (`LLVMConfig`, `ClangConfig`) |
| C++ compiler | Clang 17, GCC 12 or Apple Clang 15 | For C++20 |
| Clang, for the C runtime | | The runtime uses a calling convention that only Clang has |
| CMake | 3.25 | 3.24 works without the presets |
| Ninja | Any | |
| lit | The version of your LLVM | `lit` and LLVM's `FileCheck`, `not` and `count` run the integration tests |

On macOS:

```sh
brew install llvm ninja lit ccache
export WEAVEC_LLVM_PREFIX="$(brew --prefix llvm)"
```

Xcode's Clang can compile WeaveC, but Xcode does not ship the libraries, so they come from Homebrew.

On Ubuntu or Debian:

```sh
wget -qO- https://apt.llvm.org/llvm.sh | sudo bash -s -- 23 all
sudo apt-get install -y cmake ninja-build ccache pipx
pipx install lit==23.1.0
export WEAVEC_LLVM_PREFIX=/usr/lib/llvm-23
export CC=clang-23 CXX=clang++-23
```

If CMake says that the runtime must be built with Clang, it found another compiler first. Set `CC` and `CXX`, delete `build/dev`, and configure again.

For any other LLVM, point `CMAKE_PREFIX_PATH` at it. If you build LLVM yourself, use `-DLLVM_ENABLE_PROJECTS=clang -DLLVM_INSTALL_UTILS=ON`.

## Build and test

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

The compiler is then `build/dev/bin/weavec-cc`, ready to use from there.

| Preset | For |
| --- | --- |
| `dev` | Day-to-day work: a debug build with assertions |
| `dev-asan` | The same with AddressSanitizer and UBSan |
| `dev-tidy` | The same with clang-tidy while it compiles |
| `relwithdebinfo` | Optimized, with debug information |
| `release` | A toolchain to give to others, which needs no LLVM on the machine |
| `ci-*` | What CI runs. Warnings are errors |

Set these with `-D`, or in `CMakeUserPresets.json`:

| Variable | Default | Effect |
| --- | --- | --- |
| `WEAVEC_BUILD_TESTS` | `ON` | Builds the tests |
| `WEAVEC_WARNINGS_AS_ERRORS` | `OFF` | As CI does |
| `WEAVEC_SANITIZERS` | | `address;undefined`, `thread`, `memory` or `leak` |
| `WEAVEC_ENABLE_LTO` | `OFF` | Link-time optimization in optimized builds |
| `WEAVEC_ENABLE_CCACHE` | `ON` | Uses ccache or sccache if there is one |
| `WEAVEC_ENABLE_CLANG_TIDY` | `OFF` | Runs clang-tidy during the build |
| `WEAVEC_LLVM_MIN_VERSION` | `20.0` | The oldest LLVM to accept |
| `WEAVEC_CASES_ARGS` | | Options for `scripts/run-cases.py` in the `cases-*` tests |

## Which test to write

| You changed | Add | Run |
| --- | --- | --- |
| A row of the library table | Its expectation in `unittests/Core/LibrarySpecTest.cpp` | `build/dev/unittests/WeaveCCoreTests` |
| What a pass does to IR | A unit test in `GuardPassTest.cpp`, or `test/Guards/ir-<feature>.c` | `build/dev/unittests/WeaveCFrontendTests` |
| A run-time report | `test/Guards/<feature>.c`, which pins the exact text | `lit -v build/dev/test/Guards` |
| A Safe C or Safe C++ rule | `test/Safe/<feature>.c` or `cxx-<feature>.cpp` | `lit -v build/dev/test/Safe` |
| The driver or a flag | `test/Driver/<feature>.c` | `lit -v build/dev/test/Driver` |
| The runtime | A test in `runtime/test/rt_test.c` | `ctest --preset dev -R '^runtime$'` |
| Which programs stop | A case with its correct twin in `test/cases/<area>/` | `scripts/run-cases.py --filter '<area>/**'` |

Name tests after the feature, not after an RFC. A correct program that WeaveC stopped gets a `CLEAN` case.

### A row of the library table

The comment at the top of `lib/Core/LibrarySpec.txt` is the grammar. `scripts/check-table.py --extensions` lists functions of your platform's headers that have no row, and `--propose` drafts rows for them. Check a draft against the function's manual page.

The test has a short notation of its own, such as `RW bytes=a1 nullable-if=a1`, and one table for each header or family. Copy the entry of a similar function, then build and run it:

```sh
cmake --build --preset dev --target WeaveCCoreTests
build/dev/unittests/WeaveCCoreTests
```

### Unit tests

GoogleTest, with one binary for each library. Select tests with `--gtest_filter='GuardExpand*'`. The library table is checked against an expectation that is written by hand for every row.

### The runtime

The runtime is C, always built with `-O2`, whatever the preset. Its test is one program. Give it names to run only those tests:

```sh
build/dev/runtime/weavec_rt_test guards sweep-recycles
```

Much of the runtime differs between macOS and Linux, such as how it stops threads and replaces `malloc`. Test a change on both, or let CI do it.

Tests of the sweep are delicate. It scans memory conservatively, so an old copy of an address in an unused stack slot keeps a block alive. Use a size class that no other test touches, and scrub the stack as the existing tests do.

### Integration tests

They use lit and FileCheck. [test/README.md](../test/README.md) explains the conventions. Run one by its path in the build tree, with `-a` to see the command and all its output:

```sh
lit -a build/dev/test/Guards/heap-overflow.c
```

### Cases

A case is a C or C++ program with comments that say where it must stop, and what must stay guarded. `scripts/run-cases.py` builds it, runs it and compares. [test/cases/README.md](../test/cases/README.md) has the grammar.

- `--build-dir build/dev` tests that build. Without it, a build in `build/release` comes first.
- `--checks verify` keeps every guard that was removed and reports a wrong removal.
- `--asan` compares with AddressSanitizer.

### Real projects

`scripts/corpus-gate.py --quick` builds a few pinned open source projects and runs their own tests. CI runs it on every pull request, and the full set every week. [test/corpus/README.md](../test/corpus/README.md) has the options. Run benchmarks on an idle machine.

### Documentation

Every example on the site is compiled, and every session is run:

```sh
python3 docs/scripts/check-examples.py --weavec-cc build/dev/bin/weavec-cc
```

## Before you push

| Command | Checks |
| --- | --- |
| `scripts/check-format.sh` | C++ formatting. `scripts/format.sh` applies it. It needs clang-format 23, since other versions format differently: set `CLANG_FORMAT=clang-format-23` |
| `scripts/check-cmake-format.sh` | CMake formatting, with `cmake-format` from the `cmakelang` package |
| `scripts/check-spelling.py` | American English. `--fix` corrects it |
| `scripts/check-hygiene.py` | Layering, the table and the runtime's exports |
| `scripts/run-clang-tidy.sh` | clang-tidy, over the compile database |
| `cmake --workflow --preset ci-debug` | Everything, under AddressSanitizer and UBSan. Run it for changes to the passes |

`pre-commit install` runs the formatters when you commit. Run the spelling and hygiene checks yourself.

For clangd, link the compile database to where `.clangd` expects it:

```sh
ln -s dev/compile_commands.json build/compile_commands.json
```

## Debug a guard

**See what the passes made.** This prints the IR after them. A guard is an inline test whose slow side calls a `__weavec_rt_…` function. Compare with `-fweavec-checks=none`.

```sh
weavec-cc -O2 -S -emit-llvm file.c -o -
```

**Follow a guard through the optimizer.** The guards start as markers such as `__weavec.guard`, which `GuardInsertPass` adds and `GuardExpandPass` turns into tests:

```sh
weavec-cc -O2 -c file.c -mllvm -print-after-all -mllvm -filter-print-funcs=<function> 2> passes.txt
```

**Ask why an access has no guard.** [The ledger](/reference/ledger/) lists every access of a file with the reason:

```sh
weavec-cc -O2 -g -fweavec-ledger=out/ -c file.c
```

**Check that a removal was right.** `-fweavec-checks=verify` keeps removed guards as monitors, and a failure starts with `weavec.proven`.

**Run the compiler in a debugger.** It compiles in its own process, so a breakpoint in a pass is reached directly:

```sh
lldb -- build/dev/bin/weavec-cc -c file.c
```

**Look at the link.** `weavec-cc -###` prints every command that would run.

**Look inside the runtime.** `WEAVEC_RT_STATS=1` prints its counters when the program exits. [Runtime settings](/reference/runtime/) lists the rest.

If runs with AddressSanitizer hang on macOS, set `ASAN_SYMBOLIZER_PATH` to an `llvm-symbolizer`. The system's `atos` can wait for a permission that nobody is there to give.
