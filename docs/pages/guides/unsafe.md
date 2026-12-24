---
title: Unsafe boundaries
description: Leave a function or a block unguarded with WEAVEC_UNSAFE when correct code has to touch memory a guard would reject, and keep track of every place that does.
lead: Some correct code touches memory that a guard rejects. WEAVEC_UNSAFE marks it, at a boundary small enough to review.
keywords: [suppress, exclude, ignore, WEAVEC_UNSAFE, WEAVEC_GUARDED, no_sanitize]
---

## When you need one

Rarely. The usual cases are:

- a string or hash function that reads a whole word at a time, past the end of the data;
- an allocator that uses the memory around its own blocks;
- a garbage collector that scans the stack;
- a hardware register at a fixed address;
- a test that looks into a block after it was freed.

If a report surprises you, assume it is right until you know otherwise. An unsafe region hides the bug and leaves it in place.

**Code that already works under AddressSanitizer needs nothing.** WeaveC honors `__attribute__((no_sanitize("address")))`, and `#if` tests for ASan take the ASan path.

## Mark a function or a block

`weavec.h` is on the include path already. Put `WEAVEC_UNSAFE` before a function definition, or before a block:

```c title="hash.c"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

/* Reads whole words, so it may read up to 7 bytes past `length`. That is
   within an aligned word, so it cannot fault. */
static uint64_t hash(const char *key, size_t length) {
  uint64_t result = 0;
  for (size_t i = 0; i < length; i += 8) {
    uint64_t word;
    WEAVEC_UNSAFE { word = *(const uint64_t *)(key + i); }
    if (length - i < 8)
      word &= (1ull << (8 * (length - i))) - 1;
    result = (result ^ word) * 0x9e3779b97f4a7c15;
  }
  return result;
}

int main(void) {
  char *key = malloc(5);
  if (!key)
    return 1;
  memcpy(key, "weave", 5);
  printf("%d\n", hash(key, 5) != 0);
  free(key);
  return 0;
}
```

```console run
$ weavec-cc -fweavec-summary hash.c -o hash
weavec: hash.c: 3 accesses: 1 proven, 1 guarded, 1 unguarded
$ ./hash
1
```

Inside the region there are no guards and no checks on array indexes. A helper function that is guarded stays guarded when it is inlined there, and a bad `free` still stops the program.

[Safe functions](/guides/safe-c/) cannot contain an unsafe region. Put the code in a function of its own, and call that.

## Keep it narrow

A mistake in a region is not caught there. It can corrupt a pointer that fails a guard much later, in code that is right.

- Mark one block rather than the function around it.
- Do the unusual access in the region, and nothing else.
- Say in a comment why it is valid.

## Keep count

Each region shows in the last number of [the summary line](/reference/ledger/#the-summary-line), and [the ledger](/reference/ledger/) lists each access with the reason `unsafe`. To find them all in the source, search for `WEAVEC_UNSAFE` and `no_sanitize`. Review a change that adds one as you would any other unchecked code.
