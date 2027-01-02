// RFC 0054 amendment 23: what a comparator reads as pointers is where the
// records have pointers to that type: elements of a block, a global, a
// local, a member, a flexible array member's elements. Any other memory
// stops with `bad-cast`, and memory with no record is believed.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.0 | FileCheck %s --check-prefix=OK
// RUN: %t.2 | FileCheck %s --check-prefix=OK
// RUN: %t.full | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.0 numbers 2>&1 | FileCheck %s --check-prefix=NUMBERS
// RUN: not --crash %t.2 numbers 2>&1 | FileCheck %s --check-prefix=NUMBERS
// RUN: not --crash %t.2 entries 2>&1 | FileCheck %s --check-prefix=ENTRIES
// RUN: not --crash %t.2 types 2>&1 | FileCheck %s --check-prefix=TYPES
// RUN: not --crash %t.2 tail 2>&1 | FileCheck %s --check-prefix=TAIL
// RUN: not --crash %t.2 grown 2>&1 | FileCheck %s --check-prefix=GROWN
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct entry { long order; const char *name; };
struct table { int used; const char *names[4]; };
struct tail { size_t n; const char *names[]; };
struct entries { size_t n; struct entry entry[]; };

static int by_string(const void *a, const void *b) {
  // NUMBERS: weavec: bad-cast at {{.*}}sorted-pointers.c:[[@LINE+3]]:{{[0-9]+}}: 0x{{[0-9a-f]+}} is not a '{{(const )?}}char *'
  // ENTRIES: weavec: bad-cast at {{.*}}sorted-pointers.c:[[@LINE+2]]:{{[0-9]+}}: 0x{{[0-9a-f]+}} is not a '{{(const )?}}char *'
  // ENTRIES: heap object of type 'struct entry'
  return strcmp(*(const char *const *)a, *(const char *const *)b);
}
static int by_name(const void *a, const void *b) {
  const struct entry *x = a, *y = b;
  return strcmp(x->name, y->name);
}
static int by_reference(const void *a, const void *b) {
  // TYPES: weavec: bad-cast at {{.*}}sorted-pointers.c:[[@LINE+1]]:{{[0-9]+}}: 0x{{[0-9a-f]+}} is not a 'const struct entry *'
  return by_name(*(const struct entry *const *)a, *(struct entry **)b);
}

__attribute__((noinline)) static void show(const char *const *WEAVEC_COUNTED_BY(n) v, size_t n) {
  for (size_t i = 0; i < n; i++)
    fputs(v[i], stdout);
  putchar('\n');
}
__attribute__((noinline)) static void strings(const char **WEAVEC_COUNTED_BY(n) v, size_t n) {
  qsort(v, n, sizeof *v, by_string);
  show(v, n);
}
static const char *global[5] = {"e", "d", "c", "b", "a"};

static void sorted(void) {
  // OK: bmqz
  const char *local[4] = {"z", "q", "b", "m"};
  strings(local, 4);
  // OK-NEXT: abcde
  strings(global, 5);
  // OK-NEXT: abde
  struct table t = {4, {"d", "b", "e", "a"}};
  qsort(t.names, 4, sizeof t.names[0], by_string);
  for (int i = 0; i < 4; i++)
    fputs(t.names[i], stdout);
  putchar('\n');
  // OK-NEXT: wxy
  struct entry e[3] = {{1, "y"}, {2, "w"}, {3, "x"}};
  struct entry *r[3] = {&e[0], &e[1], &e[2]};
  qsort(r, 3, sizeof *r, by_reference);
  for (int i = 0; i < 3; i++)
    fputs(r[i]->name, stdout);
  putchar('\n');
}

// What follows a flexible array's header is its elements, whatever the
// block's size divides by.
WEAVEC_GUARDED static void tails(void) {
  // OK-NEXT: a a ab a abc a abcd a abcde a
  for (size_t n = 1; n <= 5; n++) {
    struct tail *t = calloc(1, sizeof *t + n * sizeof t->names[0]);
    struct entries *s = calloc(1, sizeof *s + n * sizeof s->entry[0]);
    for (size_t i = 0; i < n; i++)
      t->names[i] = s->entry[i].name = global[n - 1 - i];
    qsort(t->names, n, sizeof t->names[0], by_string);
    qsort(s->entry, n, sizeof s->entry[0], by_name);
    for (size_t i = 0; i < n; i++)
      fputs(t->names[i], stdout);
    printf(" %s ", s->entry[0].name);
    free(t);
    free(s);
  }
  putchar('\n');
}

struct list {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  size_t cap;
};
__attribute__((noinline)) static void *WEAVEC_OWNED WEAVEC_SIZED_BY(size)
xrealloc(void *WEAVEC_OWNED block, size_t size) {
  void *grown = realloc(block, size);
  if (grown == NULL)
    exit(1);
  return grown;
}
__attribute__((noinline)) static void grow(struct list *l, size_t cap) {
  l->items = xrealloc(l->items, cap * sizeof *l->items);
  l->cap = cap;
}
__attribute__((noinline)) static char first(const struct list *l, size_t i) {
  // GROWN: weavec: pointer-out-of-bounds at {{.*}}sorted-pointers.c:[[@LINE+1]]:
  return l->items[i] != NULL ? 'x' : '-';
}
static void grown(size_t at) {
  struct list l = {0};
  grow(&l, 2);
  l.items[1] = malloc(1);
  grow(&l, 9);
  // OK-NEXT: -x-
  printf("%c%c%c\n", first(&l, 0), first(&l, 1), first(&l, at));
  for (size_t i = 0; i < l.cap; i++) {
    free(l.items[i]);
    l.items[i] = NULL;
  }
  free(l.items);
}

static void numbers(void) {
  long v[3] = {3, 2, 1};
  qsort(v, 3, sizeof v[0], by_string);
}
static void entries(void) {
  struct entry *v = calloc(3, sizeof *v);
  if (v == NULL)
    return;
  qsort(v, 3, sizeof *v, by_string);
  free(v);
}

__attribute__((noinline)) static void set(void *place) {
  // TAIL: weavec: bad-cast at {{.*}}sorted-pointers.c:[[@LINE+1]]:{{[0-9]+}}: 0x{{[0-9a-f]+}} is not a 'long'
  *(long *)place = 0x4141414141414141;
}
WEAVEC_GUARDED static void tail(void) {
  struct tail *t = calloc(1, sizeof *t + 3 * sizeof t->names[0]);
  set(&t->names[1]);
}

int main(int argc, char **argv) {
  const char *what = argc > 1 ? argv[1] : "";
  if (strcmp(what, "numbers") == 0)
    numbers();
  else if (strcmp(what, "entries") == 0)
    entries();
  else if (strcmp(what, "types") == 0)
    qsort(global, 5, sizeof global[0], by_reference);
  else if (strcmp(what, "tail") == 0)
    tail();
  else {
    sorted();
    tails();
    grown(strcmp(what, "grown") == 0 ? 9 : 8);
  }
  return 0;
}
