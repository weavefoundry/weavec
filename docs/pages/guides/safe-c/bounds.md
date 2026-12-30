---
title: Bounds
description: Say how many elements a C pointer reaches with WEAVEC_COUNTED_BY and its relatives, and what Safe C does with a pointer that says nothing.
lead: A safe function never reads or writes outside the object its pointer points into. You can also hold it to a tighter limit, the one your program means.
keywords:
  [
    WEAVEC_COUNTED_BY,
    WEAVEC_SIZED_BY,
    WEAVEC_ENDED_BY,
    WEAVEC_NULL_TERMINATED,
    buffer overflow,
    array length,
  ]
---

## Say how far a pointer reaches

Put the annotation after the `*`:

```c accepted
int sum(const int *WEAVEC_COUNTED_BY(count) values, size_t count) {
  int total = 0;
  for (size_t i = 0; i < count; i++)
    total += values[i];
  return total;
}
```

An access past `count` stops the program with `pointer-out-of-bounds`. Here the loop's own condition proves each access, so the optimizer removes the check.

| Annotation               | The pointer reaches                     |
| ------------------------ | --------------------------------------- |
| `WEAVEC_COUNTED_BY(n)`   | `n` elements                            |
| `WEAVEC_SIZED_BY(n)`     | `n` bytes                               |
| `WEAVEC_ENDED_BY(end)`   | Up to `end`, another pointer            |
| `WEAVEC_NULL_TERMINATED` | The end of a string, with its zero byte |

They work on parameters, results, struct fields and globals. `n` is another parameter, another field of the same struct, or a constant. Each has a form ending in `_OR_NULL` for a pointer that may be null, except `WEAVEC_ENDED_BY`. Clang's own `counted_by` on a struct field means the same.

A header and a definition must agree, so write the annotation on both.

## Keep a pointer and its count together

In a struct, the count is another field:

```c accepted
struct samples {
  float *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) data;
  size_t length, capacity;
};

int samples_add(struct samples *s, float value) {
  if (s->length == s->capacity) {
    size_t capacity = s->capacity ? 2 * s->capacity : 16;
    float *data = realloc(s->data, capacity * sizeof *data);
    if (!data)
      return -1;
    s->data = data;
    s->capacity = capacity;
  }
  s->data[s->length++] = value;
  return 0;
}
```

The two belong together, so change them in adjacent statements (assignments of other numbers may stand between them). The compiler checks that the new pointer covers the new count, once, there. After that, `s->data[i]` costs one comparison with `s->capacity`.

The bound is `capacity`, not `length`. With `WEAVEC_COUNTED_BY(length)`, `s->data[s->length++]` would be one past the end each time. The compiler finds such an index, and a loop whose last turn goes too far.

<!-- since 0.26.0 -->

Version %VERSION% does not find it when it compiles. The program stops when it runs.

<!-- /since -->

```c rejected counted-pair
struct samples {
  float *WEAVEC_COUNTED_BY(capacity) data;
  size_t length, capacity;
};

void samples_reserve(struct samples *s, size_t capacity) {
  s->capacity = capacity;   // data still has the old size
}
```

## Strings

A `WEAVEC_NULL_TERMINATED` pointer is read at the current character and stepped forward:

```c accepted
size_t count_spaces(const char *WEAVEC_NULL_TERMINATED text) {
  size_t spaces = 0;
  for (; *text; text++)
    if (*text == ' ')
      spaces++;
  return spaces;
}
```

You can also index it, and step it by what a call measured (`text += strspn(text, " ")`). Its bound is then found when the function runs. After `size_t length = strlen(text);` nothing is left to find: the compiler knows how far `text` reaches.

A string is for reading. To build one, write into a counted buffer, and hand it out as a string once it is terminated. See [string-index](/reference/rules/string-index/) and [string-write](/reference/rules/string-write/).

## When you declare nothing

<!-- since 0.26.0 -->

In version %VERSION%, an index through a pointer that declares no bound is an error, [`index-single`](/reference/rules/index-single/). Declare every bound there.
<!-- /since -->

You do not have to annotate everything. When a safe function indexes a pointer that declares no bound, it looks the bound up in the runtime's records, once, when it receives the pointer or loads it:

```c title="put.c"
#include <stdlib.h>
#include <weavec.h>

struct buffer {
  char *data;
  size_t length;
};

WEAVEC_SAFE void put(struct buffer *b, size_t i, char c) { b->data[i] = c; }

int main(void) {
  struct buffer b = {malloc(64), 0};
  if (b.data)
    put(&b, 64, 'x');
  free(b.data);
  return 0;
}
```

```console run
$ weavec-cc -O2 put.c -o put
$ ./put
weavec: pointer-out-of-bounds at put.c:9:71: write of 1 bytes at 0x7a7100000040
...
weavec: 0x7a7100000040 is 0 bytes after the 64-byte bounds of the pointer at 0x7a7100000000
weavec: the bounds were found: 0x7a7100000000 is 0 bytes inside the 64-byte heap object of type 'char' at 0x7a7100000000; it was allocated (not recorded: run with WEAVEC_RT_HEAP_STACKS=8 for its stack)
...
```

Memory that WeaveC did not allocate, map or define, such as a buffer that a library hands to a callback, has no record there. A pointer into it counts as a pointer to one element, so declare its bound. The exception is a string, such as what `strerror` returns: it reaches to its zero byte.

For a heap block, the bound is the whole object, and not what the program means by it. A read of `b->data[b->length]` is inside the 64 bytes, so it goes ahead. `WEAVEC_COUNTED_BY(length)` would stop it. It would also save the lookup, which takes longer than a comparison.

So declare the bounds that are part of an interface, and leave the rest until they matter. The compiler can write many of them for you:

- `-Rpass=weavec-safe` says, as you compile, where a bound is looked up and which declaration would replace it.
- [`weavec fix --bounds`](/reference/weavec/#weavec-fix) writes those it is certain of into your source.
- `-fweavec-safe-bounds=declared` makes a missing bound an error, for a file that should never have one.

## A cursor and its end

C often reads a buffer with two pointers. With numbers or characters behind them, their bounds need no annotation. (`WEAVEC_BORROWED` says something else: the reader lives no longer than the text it points into.)

```c accepted
struct reader {
  const char *WEAVEC_BORROWED cur;
  const char *WEAVEC_BORROWED end;
};

int next(struct reader *r) { return r->cur < r->end ? *r->cur++ : -1; }

int sum(const char *WEAVEC_COUNTED_BY(n) text, size_t n) {
  struct reader r = {text, text + n};
  int total = 0;
  for (int c = next(&r); c != -1; c = next(&r))
    total += c;
  return total;
}
```

`end` points to no element, and neither does `cur` once the loop is done. You can keep, pass, return and compare such a pointer. Reading through it stops the program with `pointer-out-of-bounds`.

A cursor over structs works the same way, where the file that has the struct also has the functions that step it:

```c accepted
struct token { int kind; };
struct tokens {
  const struct token *WEAVEC_BORROWED cur;
  const struct token *WEAVEC_BORROWED end;
};

int kind(const struct tokens *t) { return t->cur < t->end ? t->cur->kind : -1; }
void step(struct tokens *t) { t->cur++; }
```

In a header, where other files do the stepping, `cur` says it: `const struct token *WEAVEC_ENDED_BY(end) cur`. Without it a pointer to a struct is taken to point to one, and the program stops where `cur` is given the end. The report names the annotation, and `weavec fix --bounds` writes it for you.

## A pointer to one thing

Most pointers point to a single object, and need nothing: `struct session *s`. Fields at `s->id` are inside it, and there is nothing to check when the program runs.

## Going further

- [index-bound](/reference/rules/index-bound/), for an index that is always out of bounds.
- [index-single](/reference/rules/index-single/) and [call-args](/reference/rules/call-args/), for what cannot be indexed or passed on.
- [All of `weavec.h`](/reference/annotations/).
- [What a bound promises](/reference/specification/#safe-functions), precisely.
