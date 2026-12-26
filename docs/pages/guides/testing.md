---
title: Test and fuzz
description: Get the most out of a guarded build with your unit tests, a fuzzer and CI. Includes a complete libFuzzer example with weavec-cc and a way to replay inputs.
lead: A guard only checks code that runs. These are ways to run more of it.
keywords: [fuzzing, libFuzzer, AFL, CI, continuous integration, GitHub Actions, unit tests]
---

## Your tests

Use the default mode. A failure stops the test at the exact access, and the test runner sees a crash.

Some habits help:

- **Test without optimization too.** Guards work at every optimization level, and `-O0` keeps accesses that the optimizer would have removed.
- **Do not hide standard error.** If your runner does, set [`WEAVEC_RT_REPORT_LOG`](/reference/runtime/#weavec_rt_report_log).
- **Test the error paths.** Memory bugs gather where a function cleans up early.

<!-- since 0.26.0 -->

- **Look for leaks.** With [`WEAVEC_RT_LEAKS=1`](/reference/runtime/#weavec_rt_leaks) in its environment, a program reports the heap blocks it lost when it ends, and exits with status 23. No rebuild is needed.

Version %VERSION% does not look for leaks. Keep a LeakSanitizer build for that.
<!-- /since -->

This build can replace an AddressSanitizer job. Keep ThreadSanitizer and MemorySanitizer, since WeaveC does not look for races or uninitialized reads in guarded code. A program cannot use WeaveC's runtime and one of these at once, so give each its own build.

## Fuzzing

A fuzzer tries inputs, and WeaveC says when one goes wrong. Here is a parser with a bug that needs a particular two-byte header:

```c title="fuzz_header.c"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void parse(const uint8_t *data, size_t size) {
  char *text = malloc(size);
  if (!text)
    return;
  memcpy(text, data, size);
  if (size > 2 && text[0] == 'W' && text[1] == 'C')
    text[size] = '\0';   // one past the end
  free(text);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  parse(data, size);
  return 0;
}
```

Build it with `-fsanitize=fuzzer`, which adds libFuzzer and its `main`:

```sh
weavec-cc -g -O1 -fsanitize=fuzzer fuzz_header.c -o fuzz_header
./fuzz_header corpus/
```

<!-- since 0.26.0 -->

Version %VERSION% does not come with libFuzzer. Take its library from a Clang 23 installation: compile with `-fsanitize=fuzzer-no-link`, and link `libclang_rt.fuzzer-x86_64.a` with `weavec-c++`.
<!-- /since -->

It finds the header in a few seconds:

```text
weavec: heap-buffer-overflow at fuzz_header.c:12:16: write of 1 bytes at 0x76978001a444
...
artifact_prefix='./'; Test unit written to ./crash-31c58ed9388cb2126ada36eea78a95b68b271cfc
```

## Replay an input

You do not need a fuzzer to run the inputs one has found. Link the same function with a small `main`, and keep the inputs as regression tests:

```c title="replay.c"
#include <stdint.h>
#include <stdio.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int main(int argc, char **argv) {
  static uint8_t data[1 << 20];
  for (int i = 1; i < argc; i++) {
    FILE *file = fopen(argv[i], "rb");
    if (!file)
      return 1;
    size_t size = fread(data, 1, sizeof data, file);
    fclose(file);
    LLVMFuzzerTestOneInput(data, size);
  }
  return 0;
}
```

```console run
$ weavec-cc fuzz_header.c replay.c -o replay
$ printf 'WC!' > crash
$ ./replay crash 2>&1 | head -1
weavec: heap-buffer-overflow at fuzz_header.c:12:16: write of 1 bytes at 0x7698000a0003
```

## In CI

Fail the job on a report, and keep the reports. [Adopt it on a codebase](/guides/adoption/#4-keep-it-that-way) has a GitHub Actions example. If you write reports as JSON, a script can group them by `kind` and `site`:

```sh
WEAVEC_RT_REPORT_FORMAT=json WEAVEC_RT_REPORT_LOG=reports.jsonl make check
jq -r '"\(.kind) \(.site.file):\(.site.line)"' reports.jsonl | sort | uniq -c
```

For safe code, also run the tests in [the checked build](/guides/builds/), with `-fweavec-safe-checks=full`. It keeps the guards that the fast build does without.
