// RFC 0054 amendment 40: a block that is made through a pointer to the struct
// that others begin with (`allocate(size, kind)`) becomes one of those at the
// first conversion that says so, unless something wrote what is to be the rest.
// RUN: split-file %s %t
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %t/good.c -o %t/good && %t/good | FileCheck --check-prefix=GOOD %s
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe %t/good.c -o %t/good0 && %t/good0 | FileCheck --check-prefix=GOOD %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -fweavec-safe-checks=full %t/good.c -o %t/goodf && %t/goodf | FileCheck --check-prefix=GOOD %s
// GOOD: circle 3 5, square 7
// GOOD: named 1 deep
// GOOD: sum 10
// GOOD: text hello
// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe %t/bad.c -o %t/bad
// RUN: %t/bad same
// RUN: not --crash %t/bad other 2>&1 | FileCheck --check-prefix=OTHER %s
// OTHER: weavec: bad-cast at {{.*}}bad.c:[[#]]{{.*}} is not a 'struct square'
// RUN: not --crash %t/bad larger 2>&1 | FileCheck --check-prefix=LARGER %s
// LARGER: weavec: bad-cast at {{.*}}bad.c:[[#]]{{.*}} is not a 'struct circle'
// RUN: not --crash %t/bad bytes 2>&1 | FileCheck --check-prefix=BYTES %s
// BYTES: weavec: bad-cast at {{.*}}bad.c:[[#]]{{.*}} is not a 'struct circle'
// RUN: not --crash %t/bad copied 2>&1 | FileCheck --check-prefix=COPIED %s
// COPIED: weavec: bad-cast at {{.*}}bad.c:[[#]]{{.*}} is not a 'struct circle'
// RUN: not --crash %t/bad array 2>&1 | FileCheck --check-prefix=ARRAY %s
// ARRAY: weavec: bad-cast at {{.*}}bad.c:[[#]]{{.*}} is not a 'struct circle'
// RUN: not --crash %t/bad later 2>&1 | FileCheck --check-prefix=LATER %s
// LATER: weavec: {{bad-cast|pointer-out-of-bounds}} at {{.*}}bad.c:

//--- shapes.h
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct shape {
  long kind;
};
struct circle {
  struct shape shape;
  char *name;
  long radius;
};
struct square {
  struct shape shape;
  long side;
  long color;
};
struct named {
  struct circle circle;
  char *WEAVEC_OWNED label;
};

static struct shape *WEAVEC_OWNED make(size_t size, long kind) {
  struct shape *s = calloc(1, size);
  if (!s)
    abort();
  s->kind = kind;
  return s;
}

//--- good.c
#include "shapes.h"

static void *WEAVEC_OWNED xmalloc(size_t size) {
  void *p = malloc(size);
  if (!p)
    abort();
  return p;
}
static struct shape *WEAVEC_OWNED made(size_t size, long kind) {
  struct shape *s;
  void *memory = xmalloc(size);
  s = memory;
  s->kind = kind;
  return s;
}
static long sum(const struct shape *all, size_t n) {
  long total = 0;
  for (size_t i = 0; i < n; i++)
    total += all[i].kind;
  return total;
}
static void number(struct shape *all, size_t n) {
  for (size_t i = 0; i < n; i++)
    all[i].kind = (long)i;
}

int main(void) {
  struct circle *c = (struct circle *)make(sizeof *c, 3);
  c->name = "c";
  c->radius = 5;
  struct square *q = (struct square *)made(sizeof *q, 1);
  q->side = 7;
  printf("circle %ld %ld, square %ld\n", c->shape.kind, c->radius, q->side);

  // One that begins with one that begins with it.
  struct shape *s = make(sizeof(struct named), 1);
  struct circle *middle = (struct circle *)s;
  middle->name = "m";
  struct named *n = (struct named *)middle;
  n->label = strdup("deep");
  printf("named %ld %s\n", n->circle.shape.kind, n->label ? n->label : "-");
  free(n->label);
  n->label = NULL;
  free(s);

  // An array, whose size a function was given.
  size_t bytes = 5 * sizeof(struct shape);
  struct shape *all = make(bytes, 0);
  number(all, 5);
  printf("sum %ld\n", sum(all, 5));
  free(all);

  // Text after the header.
  struct shape *header = make(sizeof *header + 6, 2);
  char *text = (char *)(header + 1);
  strcpy(text, "hello");
  printf("text %s\n", text);
  free(header);

  free(c);
  free(q);
  return 0;
}

//--- bad.c
#include "shapes.h"

static void fill(struct shape *all, size_t n) {
  for (size_t i = 0; i < n; i++)
    all[i].kind = 0x4141414141414141;
}

int main(int argc, char **argv) {
  const char *what = argc > 1 ? argv[1] : "";
  if (strcmp(what, "larger") == 0) {
    struct shape *s = make(sizeof(struct square) - 8, 1);
    printf("%ld\n", ((struct circle *)s)->radius);
    free(s);
    return 0;
  }
  struct shape *s = make(sizeof(struct circle), 1);
  if (strcmp(what, "same") == 0) {
    printf("%ld %ld\n", ((struct circle *)s)->radius,
           ((struct circle *)s)->shape.kind);
  } else if (strcmp(what, "other") == 0) {
    ((struct circle *)s)->name = "c";
    printf("%ld\n", ((struct square *)s)->side);
  } else if (strcmp(what, "bytes") == 0) {
    strcpy((char *)(s + 1), "AAAAAAAAAA");
    printf("%s\n", ((struct circle *)s)->name);
  } else if (strcmp(what, "copied") == 0) {
    char from[24];
    memset(from, 'A', sizeof from);
    memcpy(s, from, sizeof from);
    printf("%s\n", ((struct circle *)s)->name);
  } else if (strcmp(what, "array") == 0) {
    fill(s, 3);
    printf("%s\n", ((struct circle *)s)->name);
  } else if (strcmp(what, "later") == 0) {
    struct circle *c = (struct circle *)s;
    c->name = "c";
    fill(s, 3);
    printf("%s\n", c->name);
  }
  free(s);
  return 0;
}
