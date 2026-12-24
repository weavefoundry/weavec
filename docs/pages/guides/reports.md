---
title: Read a report
description: How to go from a WeaveC report to the bug, using its first line, the stacks, the object it names and its history, and how to collect reports from tests and CI.
lead: A report names the bad access, the object it missed, and where that object came from. Usually that is enough to find the bug without a debugger.
keywords: [crash, stack trace, symbolize, SIGILL, SIGTRAP, trap]
---

Here is a use after free from start to finish.

```c title="cache.c"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct entry {
  char *text;
  size_t length;
};

static struct entry last;

static void remember(char *text) {
  last.text = text;
  last.length = strlen(text);
}

static void handle(const char *input) {
  char *line = malloc(strlen(input) + 1);
  strcpy(line, input);
  remember(line);
  free(line);
}

int main(void) {
  handle("hello");
  printf("last: %c\n", last.text[0]);
  return 0;
}
```

```console run
$ weavec-cc cache.c -o cache
$ ./cache
weavec: heap-use-after-free at cache.c:26:24: read of 1 bytes at 0x76ed00000000
    #0 0x560eae6aa1e2 in main cache.c:26:24
weavec: 0x76ed00000000 is 0 bytes inside the 6-byte heap block of type 'char' at 0x76ed00000000, released by thread T0:
    #0 0x560eae6aa291 in handle cache.c:21:3
    #1 0x560eae6aa177 in main cache.c:25:3
weavec: the block was allocated by thread T0:
    #0 0x560eae6aa23f in handle cache.c:18:16
    #1 0x560eae6aa177 in main cache.c:25:3
weavec: summary: heap-use-after-free at cache.c:26:24 in main (thread T0)
```

## Work from the top

1. **The kind and the place.** `heap-use-after-free at cache.c:26:24`: line 26 read memory that had been freed. [The reference](/reference/reports/) says what each kind means and what usually causes it.
2. **The stack of the access.** Innermost call first. Two lines with the same number are one machine frame: the compiler inlined the first function into the second.
3. **The object.** The line starting `is 0 bytes inside` says which object the address belongs to, or how far past it the access was. An offset of 0 often means the pointer itself is stale. A large one often means a bad index.
4. **Its history.** For the heap, where the block was freed and where it was allocated.

The bug is often at the second stack and not the first. Line 26 is innocent here. `handle` freed on line 21 a string that `remember` had kept on line 20. Either `remember` has to copy the text, or `handle` must not free it.

## When there is no line number

A frame such as `in inflate (/usr/lib/x86_64-linux-gnu/libz.so.1+0x9ab4)` is in code with no line table: a system library, or a file compiled with `-g0`. `weavec-cc` writes line tables by default, so your own files have them, in release builds too.

If your own frames have no lines:

- On macOS, keep the object files where they were, or run `dsymutil` on the program. The line tables live there.
- On a machine without the toolchain, the runtime has nothing to look the lines up with. Save the report and name the frames later, where the same binaries and the toolchain are:

  ```sh
  weavec-cc --weavec-symbolize report.log
  ```

If a heap report says a stack was `not recorded`, the program has safe code, or stacks are turned off. Run it with `WEAVEC_RT_HEAP_STACKS=8`.

## In a debugger

The program stops at the bad access before it happens, so a debugger shows the variables that led to it:

```sh
gdb -ex run --args ./cache
```

The innermost frames are the runtime's. Type `bt`, and select the first frame that is yours with `frame`. Build with `-g -O0` if you want to look around. The guards are the same.

## Collect reports from tests

Reports go to standard error. A test runner may hide that, so send them to a file:

```sh
WEAVEC_RT_REPORT_LOG=$PWD/reports.log ctest --test-dir build-weavec
grep 'weavec: summary' reports.log | sort | uniq -c | sort -rn
```

The second command lists each failure once, the most frequent first. For a tool to read, `WEAVEC_RT_REPORT_FORMAT=json` writes [one JSON object per line](/reference/reports/#json).

## Is it a real bug?

Almost always. A report on code you know to be correct is one of these:

- **It reads past an object on purpose**, such as a word at a time. See [Unsafe boundaries](/guides/unsafe/).
- **It looks at freed memory on purpose**, such as a test that a destructor cleared a field. Mark the test [`WEAVEC_UNSAFE`](/guides/unsafe/).
- **A container was resized by code WeaveC did not compile**, and the kind is `container-overflow`.
- **Its kind starts with `weavec.proven:`** and the function it names is not safe. WeaveC removed a guard that it should have kept. [In safe code](/reference/reports/#a-guard-that-should-not-have-been-removed) it can also be a bug of yours.

[Compatibility](/reference/compatibility/#working-code-that-stops) has the full list. If you think a report is wrong for another reason, please [open an issue](https://github.com/weavefoundry/weavec/issues/new?template=bug_report.yml).
