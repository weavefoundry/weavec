---
title: Convert existing C
description: Take a C file from its first Safe C error to a clean audit, one step at a time, with a real leak found on the way.
lead: Convert one file at a time. The program builds, runs and stays guarded the whole way, and you can stop whenever you like.
keywords: [migrate, port, 'weavec fix']
---

<!-- since 0.26.0 -->

Version %VERSION% does not have the `weavec` command, and does not write who owns what. There, check a file with `weavec-cc -fsyntax-only -fweavec-safe names.c`, and write the annotations yourself. It also wants a declared bound on every pointer you index.
<!-- /since -->

This guide converts a small file that collects names. It works, it is guarded, and it has a leak that no test has noticed:

```c title="names.c"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct names {
  char **data;
  size_t length;
  size_t capacity;
};

static char *copy_text(const char *text) {
  size_t size = strlen(text) + 1;
  char *copy = malloc(size);
  if (copy)
    memcpy(copy, text, size);
  return copy;
}

static int names_add(struct names *names, const char *text) {
  if (names->length == names->capacity) {
    size_t capacity = names->capacity ? 2 * names->capacity : 4;
    char **data = realloc(names->data, capacity * sizeof *data);
    if (!data)
      return -1;
    names->data = data;
    names->capacity = capacity;
  }
  char *copy = copy_text(text);
  if (!copy)
    return -1;
  names->data[names->length++] = copy;
  return 0;
}

static void names_free(struct names *names) {
  for (size_t i = 0; i < names->length; i++)
    free(names->data[i]);
  free(names->data);
}

int main(int argc, char **argv) {
  struct names names = {0};
  for (int i = 1; i < argc; i++)
    if (names_add(&names, argv[i]))
      return 1;
  for (size_t i = 0; i < names.length; i++)
    puts(names.data[i]);
  names_free(&names);
  return 0;
}
```

## 1. Read the errors

[`weavec check`](/reference/weavec/#weavec-check) checks a file as safe code. It builds nothing, so it takes a moment. The flags after `--` are those the file is compiled with, and there are none here:

```console run
$ weavec check --limit=1 names.c --
names.c:16:10: error: 'copy' owns a block and 'copy_text' does not return an owner [weavec-safe:owner-leak]
   16 |   return copy;
      |          ^
names.c:11:14: note: fix (likely): declare it 'static char *WEAVEC_OWNED copy_text'; it returns a block that nothing else owns
   11 | static char *copy_text(const char *text) {
      |              ^

weavec: 3 more causes (--limit=0 prints all)
...
weavec: 'weavec fix' can write 4 of them
...
```

In existing C, nearly all of the first errors are about ownership, because that is what C has no way to say. `WEAVEC_OWNED` says it: this pointer is responsible for its block. Each error has a note that says where it goes.

## 2. Let the compiler say who owns what

[`weavec fix`](/reference/weavec/#weavec-fix) writes those changes, checks the file again, and goes on until there is nothing left to write. It edits your files, so commit first:

```console run
$ weavec fix names.c --
weavec: fix: round 1: 3 edits in 1 file (0 certain, 3 likely); 3 errors after
weavec: fix: round 2: 4 edits in 1 file (1 certain, 2 likely); no errors after
weavec: fix: round 3: nothing to apply
weavec: fix: marked 1 file WEAVEC_SAFE_FILE
weavec: fix: 9 edits in 1 file; 5 errors before, 0 after
...
```

It read who frees what, and wrote it down:

```console run
$ grep -n 'WEAVEC\|= NULL' names.c
5:WEAVEC_SAFE_FILE
8:  char *WEAVEC_OWNED *WEAVEC_OWNED data;
13:static char *WEAVEC_OWNED copy_text(const char *text) {
37:static void names_free(struct names *WEAVEC_DROPS names) {
41:  names->data = NULL;
```

- `data` owns the array, and each name in it.
- `copy_text` returns a block that its caller has to free.
- `names_free` is `WEAVEC_DROPS`: it frees what is inside the struct, and leaves it null. That is why the compiler added a line that clears `data`.
- `WEAVEC_SAFE_FILE` says that no error is left, and that from now on the file is always checked as safe code, whatever the command line says.

Read what it wrote as you would a colleague's change. It is taken from what the code does, so if the code frees the wrong pointer, that is what it says.

## 3. Look at what it changed

Not every line it wrote is an annotation. Once the compiler could follow every block, it found one that nothing frees, and wrote this:

```console run
$ grep -n -B 2 'return 1' names.c
46-  for (int i = 1; i < argc; i++)
47-    if (names_add(&names, argv[i]))
48:      { names_free(&names); return 1; }
```

When `names_add` failed, `main` returned and forgot every name it had added. An `owner-leak` or `owner-moved` in code that has always worked is often a real bug on an error path. `weavec fix` writes the release where nothing can still need the block, and leaves the others to you, so read them all.

This one reads better when the clean-up is in one place:

```diff lang="c" title="names.c"
   struct names names = {0};
-  for (int i = 1; i < argc; i++)
-    if (names_add(&names, argv[i]))
-      { names_free(&names); return 1; }
+  int failed = 0;
+  for (int i = 1; i < argc && !failed; i++)
+    failed = names_add(&names, argv[i]) != 0;
   for (size_t i = 0; i < names.length; i++)
     puts(names.data[i]);
   names_free(&names);
-  return 0;
+  return failed;
 }
```

It compiles as safe code, and runs as before:

```console run
$ weavec-cc -O2 -fweavec-safe names.c -o names
$ ./names Ada Grace
Ada
Grace
```

## 4. Declare the bounds that matter

Nothing so far said how long `data` is. The program is safe without it, because [the runtime knows how big each block is](/guides/safe-c/bounds/#when-you-declare-nothing). But the compiler can suggest a bound from how a pointer is used:

```console run
$ weavec-cc -c -fweavec-safe -Rpass=weavec-safe names.c 2>&1 | grep names_add
names.c:33:10: remark: the bound of 'names->data' is found when 'names_add' runs; 'char *WEAVEC_OWNED *WEAVEC_COUNTED_BY(length) WEAVEC_OWNED data' compares with a count instead [-Rpass=weavec-safe]
```

Read a suggestion before you take it. This one says `length`, since that is what the loops compare with. But the block has room for `capacity` names, and `names_add` writes at `length`, so `capacity` is the right count:

```diff lang="c" title="names.c"
-  char *WEAVEC_OWNED *WEAVEC_OWNED data;
+  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) data;
```

```console run
$ weavec-cc -O2 -fweavec-safe names.c -o names
$ ./names Ada Grace Edsger Barbara Donald
Ada
Grace
Edsger
Barbara
Donald
```

[`weavec fix --bounds`](/reference/weavec/#weavec-fix) writes the suggestions into your files. On its own it writes those that are certain. With `=likely` it writes guesses like this one too, so run the tests after it. A bound that is too small stops the program, and never makes it unsafe.

## 5. Make it stay

`WEAVEC_SAFE_FILE` below the includes keeps the file safe. Test it [in a checked build](/guides/builds/), and read [its audit](/guides/audit/) to see what it trusts.

## A whole project

If the build writes a `compile_commands.json`, as CMake and Meson can, run the same two commands with no arguments: `weavec check`, then `weavec fix`. Both find the files and their flags there. With another build, let the build itself write down what the rules would have said, and give that to the commands:

```sh
make CC=weavec-cc CFLAGS="-O2 -g -fweavec-safe-survey -fweavec-ledger=$PWD/ledger/"
weavec audit ledger/
```

The audit lists the files closest to being safe, and the declarations behind the most errors. Then let the compiler write what it can:

```sh
weavec fix ledger/
```

Besides owners, it writes `WEAVEC_ESCAPES` on parameters a function keeps, `WEAVEC_LIFETIMEBOUND` on those it returns, and the tags of unions that are always read under a test. It marks each file with no errors left `WEAVEC_SAFE_FILE`. `--dry-run` shows the changes and writes none.

Give it the tests and programs that use a library too. Where a function takes a block and can fail, only its callers show who frees the block then: if one of them does, the function gets `WEAVEC_OWNED_IF`, and if none does, it gets the `free` that was missing. Without callers, the compiler assumes that they do.

The number of errors can go up. Once the compiler knows the owners, it follows them through code that it could say nothing about before.

**Run the tests again after this.** `WEAVEC_ESCAPES` is a promise that callers have to keep: what they pass stays where it is for as long as it is used. A safe caller is checked for it, and a local that it passes is put on the heap. Any other caller is trusted.

Start with the files that the rest of the program is built on and that call little else: strings, buffers, lists. Their declarations are what the rest of the program is checked against.

## Things that come up

**Inline assembly, `setjmp`, or a pointer from an integer.** Move it to a small `WEAVEC_GUARDED` function.

**Ownership that depends on a flag.** A flag in a local needs nothing: the compiler [follows it](/guides/safe-c/ownership/#a-flag-that-says-who-owns). A flag in a struct (`bool owned;` beside a pointer) is the tag of a [tagged union](/guides/safe-c/variants/) with an owner in one member and a reference in the other.

**A function that takes a block, or fails.** `weavec fix` writes [`WEAVEC_OWNED_IF`](/guides/safe-c/ownership/#functions-that-can-fail) where the body shows which results mean which. If it offers to remove a release after a failed call as a choice, look at the function first: it may leave the block to you.

**Reference counts.** `weavec fix` finds the member that counts, and marks it and every pointer that holds a share. What it leaves is worth a look: it is often a share that is never given up. See [blocks with several owners](/guides/safe-c/ownership/#blocks-with-several-owners).

**Lists from `<sys/queue.h>`.** <!-- since 0.26.0 -->`weavec fix` includes [`<weavec/queue.h>`](/guides/safe-c/ownership/#the-lists-of-sysqueueh) in its place, or in place of your own copy. The macros are the same, and the lists own their nodes.<!-- /since -->

**A release through a back pointer.** Move it to a small `WEAVEC_GUARDED` function, because the rest of the file trusts it.

**Functions that edit a string in place.** Give them a counted buffer. A `WEAVEC_NULL_TERMINATED` string is read only.

**An error that makes no sense.** Print its rule's page with `weavec explain <rule>`: it says what the rule protects, and how to write the code it accepts. If the code is right and there is no reasonable way to write it, [report it](/reference/troubleshooting/#report-a-problem).

**A node that is freed alone.** `free(n)` in a `node_free` that leaves `n->next` is `owner-leak`, because the rest of the list would be lost. Free the rest first, or say that the caller has taken it out: `if (n->next) abort();`, which `weavec fix` writes where every caller has.

**A header other compilers read.** `weavec.h` comes with WeaveC. Copy it into your project, or include it only when it is there:

```c
#if defined(__has_include) && __has_include(<weavec.h>)
#include <weavec.h>
#else
#define WEAVEC_OWNED
#define WEAVEC_COUNTED_BY(count)
#endif
```

**`unused parameter` for a count.** A parameter that only appears in a bound is unused to Clang. Write `(void)count;`.
