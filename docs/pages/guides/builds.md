---
title: Fast and checked builds
description: Safe code can be built two ways. Test the checked build, which keeps every guard, and ship the fast one, which relies on the rules.
lead: Safe code can be built two ways, like a debug and a release build. Test the one that checks everything, and ship the one that is fast.
keywords: [debug, release, optimization, '-O0', '-O2', '-fweavec-safe-checks']
---

## Choose a build

|                             | Checked                                                                                 | Fast                                                                                   |
| --------------------------- | --------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------- |
| For                         | Developing, tests, CI                                                                   | Shipping, benchmarks                                                                   |
| Get it with                 | No optimization, or `-fweavec-safe-checks=full`                                         | `-fweavec-safe` and `-O1` or above                                                     |
| When it runs                | Every access is guarded, as in ordinary guarded code, and the rules' own checks run too | Only what the rules cannot settle is checked, mostly indices                           |
| Freed memory                | Waits until nothing points to it                                                        | Goes straight to the next object of the same type, unless something still refers to it |
| A bug the rules missed      | Stops, with a full report                                                               | Goes unreported. It reads zeros, or an object of the same type                         |
| Typical cost, against Clang | About 3.5×                                                                              | 1.0 to 1.3×, or 1.6× for the one converted library measured                            |

The rules are the same in both. What compiles in one compiles in the other, and files built either way link together.

```sh
weavec-cc -g -O1 -fweavec-safe -fweavec-safe-checks=full app.c   # test this
weavec-cc -O2 -fweavec-safe app.c                                # ship this
```

:::note[WEAVEC_SAFE and WEAVEC_SAFE_FILE]
Marks in the source turn the rules on, but not the whole fast build. Without `-fweavec-safe` on the command line, marked code compares indices the fast way, and its freed memory still waits as guarded code's does.
:::

## See the difference

<!-- since 0.26.0 -->

In version %VERSION%, both builds stop here with `heap-use-after-free`, at the moment the stale pointer is loaded. If the fast build has already reused the block, the load is not caught.
<!-- /since -->

The rules follow owners and borrows. They do not follow a pointer that one object keeps to another without owning it. The Safe C guide calls this a [reference](/guides/safe-c/ownership/#pointers-that-only-refer), and the Safe C++ guide a [kept pointer](/guides/safe-cxx/#four-words). Here is a bug they cannot see:

```c title="cache.c"
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct user {
  int id;
};

struct cache {
  struct user *WEAVEC_OWNED current;
  struct user *last_seen; // refers to a user that something else owns
};

static void sign_in(struct cache *c, int id) {
  struct user *user = malloc(sizeof *user);
  if (!user)
    return;
  user->id = id;
  free(c->current);
  c->current = user;
}

int main(void) {
  struct cache c = {0};
  sign_in(&c, 7);
  c.last_seen = c.current;
  sign_in(&c, 8); // frees user 7
  printf("last seen: %d\n", c.last_seen->id);
  free(c.current);
  c.current = NULL;
  return 0;
}
```

The checked build stops at it:

```console run
$ weavec-cc -g -O1 -fweavec-safe -fweavec-safe-checks=full cache.c -o checked
$ WEAVEC_RT_HEAP_STACKS=8 ./checked
weavec: heap-use-after-free at cache.c:28:42: read of 4 bytes at 0x7cee00000000
...
weavec: 0x7cee00000000 is 0 bytes inside the 4-byte heap block of type 'struct user' at 0x7cee00000000, released by thread T0:
...
```

The fast build carries on, and reads the old block, cleared:

```console run
$ weavec-cc -O2 -fweavec-safe cache.c -o fast
$ ./fast
last seen: 0
```

The answer is wrong, and the memory is still safe: `last_seen` reads its own dead block, never user 8 or anything else. That is why you test the other build.

## What to test, and when

1. **Checked**, for your whole test suite. Set `WEAVEC_RT_HEAP_STACKS=8` to see where a block was allocated and freed. A program with safe files does not record that unless you ask.
2. **Verify**, now and then. `-fweavec-checks=verify` keeps every guard the compiler removed, and reports one that would have failed as `weavec.proven`. In safe code, look first for a pointer that one object keeps to another, as in the example above, then for a guarded function that broke a promise. If it is neither, WeaveC has a bug: [please report it](/reference/troubleshooting/#report-a-problem).
3. **Fast**, before you ship it. A report about heap memory ends with a note that the program was built for speed. Rebuild it checked to see more.

## What makes the fast build fast

- **Freed memory is reused by type.** The compiler knows the type of most allocations. A freed block is cleared and reused at once, by the next object of its type, with no lock taken.
- **Trust in declarations.** A pointer that safe code receives or loads is what its type says. Reaching a field through it needs no check.
- **One check for each fact.** An index is compared with its bound, once, and often that moves out of the loop. The standard library's own checks are not repeated.

What still costs the most is a pointer that one object keeps to another. When its target is freed, that memory cannot be reused before a sweep. [The audit](/guides/audit/) lists these, with how many stores each one has.

[Performance](/guides/performance/) has the measurements, and how to make your own.
