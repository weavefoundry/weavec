<div align="center">

# WeaveC

**Memory safety for the C and C++ you already have.**

[![CI](https://github.com/weavefoundry/weavec/actions/workflows/ci.yml/badge.svg)](https://github.com/weavefoundry/weavec/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/weavefoundry/weavec?include_prereleases&sort=semver)](https://github.com/weavefoundry/weavec/releases)
[![License](https://img.shields.io/badge/license-Apache--2.0%20WITH%20LLVM--exception-blue.svg)](LICENSE)

[Documentation](https://weavec.com) · [Install](https://weavec.com/getting-started/installation/) · [Your first check](https://weavec.com/getting-started/first-check/) · [Safety guarantees](https://weavec.com/reference/guarantees/)

</div>

WeaveC is a drop-in C and C++ compiler. `weavec-cc` and `weavec-c++` take the place of `clang` and `clang++`, and the program they build checks every memory access before it happens. At the first bad one, it stops and tells you what went wrong.

```c
struct session *s = malloc(sizeof *s);
s->on_close = bye;
free(s);
for (int i = 0; i < 4000000; i++)
  free(malloc(sizeof *s));   // four million more blocks of the same size
s->on_close();               // and s is still caught
```

```console
$ weavec-cc stale.c -o stale
$ ./stale
weavec: heap-use-after-free at stale.c:19:3: read of 8 bytes at 0x7c1f80000000
    #0 0x55dd70b4d31c in main stale.c:19:3
weavec: 0x7c1f80000000 is 0 bytes inside the 64-byte heap block of type 'struct session' at 0x7c1f80000000, released by thread T0:
    #0 0x55dd70b4d24f in main stale.c:16:3
weavec: the block was allocated by thread T0:
    #0 0x55dd70b4d18d in main stale.c:12:23
weavec: summary: heap-use-after-free at stale.c:19:3 in main (thread T0)
```

It catches overflows of heap blocks, locals and globals, uses after free, after scope and after return, bad releases, and bad pointers passed to the C library. [Reports](https://weavec.com/reference/reports/) lists every kind.

- **Nothing to rewrite.** Your flags, build system and ABI stay the same, and code from other compilers links in.
- **Made to ship.** Guarded C and C++ run at a bit under twice the time of a plain Clang build, below AddressSanitizer on the same programs. [Performance](https://weavec.com/guides/performance/) has the measurements.
- **Freed memory stays freed.** A block is reused only after a sweep of the program's memory finds no pointer to it.

## When you want more

**Safe C** and **Safe C++** move most of these errors to compile time. Turn them on for a function, a file or a project:

```c
struct node { struct node *WEAVEC_OWNED next; int value; };

void drop(struct node *WEAVEC_OWNED head) {
  while (head != NULL) {
    free(head);
    head = head->next;
  }
}
```

```console
$ weavec-cc -fweavec-safe -c list.c
list.c:8:10: error: 'head->next' may still own its block when 'head' is released [weavec-safe:owner-leak]
list.c:8:10: note: release 'head->next' first: 'free(head->next);'
list.c:9:12: error: 'head' is used after it was released by 'free' [weavec-safe:owner-moved]
```

Every error names its rule and says what to write instead. Safe code also runs faster than guarded code, because less is left to check. See [Safe C](https://weavec.com/guides/safe-c/) and [Safe C++](https://weavec.com/guides/safe-cxx/).

## For new code, and for coding agents

`weavec check` does for a C or C++ project what `cargo check` does for Rust. It checks every file against the rules in seconds, without a build, and prints each error once, with what to write instead:

```console
$ weavec new app && cd app && cmake --preset checked
$ weavec check
src/cache.cpp:41:11: error: 'entry' points into 'entries_', which 'push_back' may have changed [weavec-safe:stale-borrow]
...
weavec: 1 error from 1 cause in 1 file (14 compiles checked, 13 unchanged; 0.6 s)
```

`weavec fix` writes the fixes that errors carry, `weavec agents` prints instructions for your agent, and `weavec check --deny-exempt` makes sure that nothing was taken out of the rules. An existing codebase converts file by file, with the same headers, build and tests. [Work with coding agents](https://weavec.com/guides/agents/) has the whole loop.

## Install

For macOS on Apple silicon and Linux on x86-64 and AArch64:

```sh
brew install weavefoundry/tap/weavec
```

You can also [download a toolchain](https://github.com/weavefoundry/weavec/releases), which needs no LLVM on the machine, or use the container image `ghcr.io/weavefoundry/weavec`. [Install](https://weavec.com/getting-started/installation/) has the steps. Then point your build at it:

```sh
make CC=weavec-cc CXX=weavec-c++
cmake -S . -B build -DCMAKE_C_COMPILER=weavec-cc -DCMAKE_CXX_COMPILER=weavec-c++
```

## Know the limits

WeaveC is 0.x software. Flags and formats can change between minor versions.

It checks the code it compiles, and not the libraries that another compiler built. An index that jumps far enough to land in another live object can go unseen: about 1 time in 111 when it starts at the beginning of a heap block, and every time when it starts in the middle of one. [Safety guarantees](https://weavec.com/reference/guarantees/) says exactly what holds, and what it depends on.

## Building

You need CMake 3.25, Ninja, Clang, and the LLVM and Clang libraries (23 is best, 20 the oldest). The tests also need `lit`.

```sh
# macOS
brew install cmake llvm ninja lit
export WEAVEC_LLVM_PREFIX="$(brew --prefix llvm)"

# Ubuntu / Debian
wget -qO- https://apt.llvm.org/llvm.sh | sudo bash -s -- 23 all
sudo apt-get install -y cmake ninja-build pipx && pipx install lit
export WEAVEC_LLVM_PREFIX=/usr/lib/llvm-23 CC=clang-23 CXX=clang++-23

# Both
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

The [developer guide](docs/development.md) covers testing, debugging and the other presets.

## Repository layout

| Path                                        | What it holds                                                                                        |
| ------------------------------------------- | ---------------------------------------------------------------------------------------------------- |
| `lib/Core/`, `include/weavec/Core/`         | The library table: what each C library function reads, writes, allocates and frees. No Clang or LLVM |
| `lib/Frontend/`, `include/weavec/Frontend/` | The guard passes, the Safe C and Safe C++ rules, the ledger and the driver                           |
| `runtime/`                                  | The C runtime: shadow memory, the allocator and its sweep, checked library calls and reports         |
| `tools/weavec-cc/`                          | The compiler's entry point                                                                           |
| `resources/`                                | `weavec.h`, the rules that `weavec explain` prints, and what `weavec new` writes                    |
| `unittests/`, `test/`                       | Unit tests, FileCheck tests, whole programs (`test/cases/`) and real projects (`test/corpus/`)       |
| `docs/`                                     | The site, the [architecture](docs/architecture.md) and the [design documents](docs/rfcs/README.md)   |

## Contributing

Read [CONTRIBUTING.md](CONTRIBUTING.md) and the [Code of Conduct](CODE_OF_CONDUCT.md) first. Report security problems privately, as [SECURITY.md](SECURITY.md) describes.

## License

Apache License 2.0 with LLVM Exceptions, the same as LLVM. See [LICENSE](LICENSE).
