---
title: Convert existing C
description: Take a C file from its first Safe C error to a clean audit, one step at a time, with a real leak found on the way.
lead: Convert one file at a time. The program builds, runs and stays guarded the whole way, and you can stop whenever you like.
keywords: [migrate, port, 'weavec fix']
---

<!-- since 0.26.0 -->

Version %VERSION% rejects more of the code on this page: there, every pointer you index needs a declared bound. The steps are the same, and the errors and counts you see will differ.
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

Check the file as safe code. This generates nothing, so it takes a moment:

```console run
$ weavec-cc -fsyntax-only -fweavec-safe names.c 2>&1 | grep error:
names.c:16:10: error: 'copy' owns a block and 'copy_text' does not return an owner [weavec-safe:owner-leak]
names.c:22:27: error: 'names->data' is released by 'realloc' and is not an owner [weavec-safe:owner-source]
names.c:27:3: error: 'data' goes out of scope while it may still own its block [weavec-safe:owner-leak]
names.c:38:8: error: 'names->data' is released by 'free' and is not an owner [weavec-safe:owner-source]
names.c:37:10: error: 'names->data[i]' is released by 'free' and is not an owner [weavec-safe:owner-source]
```

Clang stops after 20 errors. `-ferror-limit=0` shows them all.

In existing C, nearly all of the first errors are about ownership, because that is what C has no way to say. Each error comes with a note that says what to write.

## 2. Say who owns what

Go through the declarations, not the code. For each pointer to heap memory, ask who frees it, and mark:

- each struct field that is responsible for its block;
- each result that the caller has to free;
- each parameter that the function frees or keeps.

Leave the rest alone. Here that comes to two declarations:

```diff lang="c" title="names.c"
 #include <string.h>
+#include <weavec.h>

 struct names {
-  char **data;
+  char *WEAVEC_OWNED *WEAVEC_OWNED data;   // owns the array, and each name in it
```

```diff lang="c" title="names.c"
-static char *copy_text(const char *text) {
+static char *WEAVEC_OWNED copy_text(const char *text) {
```

The first five errors are gone, and the compiler can now follow the blocks:

```console run
$ weavec-cc -fsyntax-only -fweavec-safe names.c 2>&1 | grep error:
names.c:40:1: error: 'names->data' is left moved when 'names_free' returns [weavec-safe:owner-moved]
names.c:38:10: error: 'names->data[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]
names.c:50:3: error: returning while 'names.data' may still own its block [weavec-safe:owner-leak]
names.c:46:7: error: returning while 'names.data' may still own its block [weavec-safe:owner-leak]
```

## 3. Fix what that shows

The last error, on line 46, is the leak. When `names_add` fails, `main` returns and forgets every name it had added. An `owner-leak` or `owner-moved` in code that has always worked is often a real bug on an error path, so read each one before you write around it.

So `main` has to clean up on that path too:

```diff lang="c" title="names.c"
   struct names names = {0};
-  for (int i = 1; i < argc; i++)
-    if (names_add(&names, argv[i]))
-      return 1;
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

The other three are about `names_free`. It frees the blocks but leaves their addresses behind, and nothing tells its caller that it frees them. Set the pointers to null, and mark the parameter `WEAVEC_DROPS`, which says that the function releases what is inside:

```diff lang="c" title="names.c"
-static void names_free(struct names *names) {
-  for (size_t i = 0; i < names->length; i++)
+static void names_free(struct names *WEAVEC_DROPS names) {
+  for (size_t i = 0; i < names->length; i++) {
     free(names->data[i]);
+    names->data[i] = NULL;
+  }
   free(names->data);
+  names->data = NULL;
+  names->length = names->capacity = 0;
 }
```

Now it compiles as safe code, and runs as before:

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
names.c:32:10: remark: the bound of 'names->data' is found when 'names_add' runs; 'char *WEAVEC_OWNED *WEAVEC_COUNTED_BY(length) WEAVEC_OWNED data' compares with a count instead [-Rpass=weavec-safe]
```

Read a suggestion before you take it. This one says `length`, since that is what the loops compare with. But the block has room for `capacity` names, and `names_add` writes at `length`, so `capacity` is the right count:

```diff lang="c" title="names.c"
-  char *WEAVEC_OWNED *WEAVEC_OWNED data;   // owns the array, and each name in it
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

Put `WEAVEC_SAFE_FILE` below the includes, so that the file is always checked as safe code, whatever the command line says. Then test it [in a checked build](/guides/builds/), and read [its audit](/guides/audit/) to see what it trusts.

## A whole project

Survey it first. If the build writes a `compile_commands.json`, as CMake and Meson can, `weavec audit` finds the files there and does it all. With another build, let the survey build the program as usual, and write down what the rules would have said:

```sh
make CC=weavec-cc CFLAGS="-O2 -g -fweavec-safe-survey -fweavec-ledger=$PWD/ledger/"
weavec audit ledger/
```

The audit lists the files closest to being safe, and the declarations behind the most errors. Then let the compiler write what it can. It edits your files, so commit first:

```sh
weavec fix ledger/
```

It writes `WEAVEC_ESCAPES` on parameters a function keeps, `WEAVEC_LIFETIMEBOUND` on those it returns, and the tags of unions that are always read under a test. It marks each file with no errors left `WEAVEC_SAFE_FILE`. `--dry-run` shows the changes and writes none. Who owns what is up to you: it does not write `WEAVEC_OWNED`.

**Run the tests again after this.** `WEAVEC_ESCAPES` is a promise that callers have to keep, and guarded callers are only checked when they run. One that passes the address of a local now stops with [`stack-escape`](/reference/reports/#stack-escape), even if the local lives long enough.

Start with the files that the rest of the program is built on and that call little else: strings, buffers, lists. Their declarations are what the rest of the program is checked against.

## Things that come up

**Inline assembly, `setjmp`, or a pointer from an integer.** Move it to a small `WEAVEC_GUARDED` function.

**Ownership that depends on a flag, or a release through a back pointer.** Also a `WEAVEC_GUARDED` function. Keep it small, because the rest of the file trusts it.

**Functions that edit a string in place.** Give them a counted buffer. A `WEAVEC_NULL_TERMINATED` string is read only.

**An error that makes no sense.** A few correct patterns [are rejected today](/guides/safe-c/#correct-code-that-is-rejected-today). The list has a way around each.

**An `init` function that sets each field to null.** It is `owner-leak`, because the struct might already own something. Write `= {0}` where the struct is defined, or have the function return the struct.

**A block taken out of a field.** `struct node *n = list->head;` only borrows. Declare `n` as `WEAVEC_OWNED` and set `list->head` to null in the next statement.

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
