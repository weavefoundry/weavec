// RFC 0043, amendment 294: two elements, or two objects, that a test tells
// apart, given to one call.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct item {
  int id;
  char *WEAVEC_OWNED name;
};
struct list {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) items;
  size_t count;
};
static void merge(struct item *a, struct item *b) {
  free(a->name);
  a->name = b->name;
  b->name = NULL;
}
void a1(struct list *l, size_t i, size_t j) {
  if (i != j)
    merge(&l->items[i], &l->items[j]);
}
void a2(struct list *l, size_t i, size_t j) {
  if (i == j)
    return;
  merge(&l->items[i], &l->items[j]);
}
void a3(struct list *l) {
  for (size_t i = 0; i < l->count; i++)
    for (size_t j = i + 1; j < l->count; j++)
      if (l->items[i].id == l->items[j].id)
        merge(&l->items[i], &l->items[j]);
}
void a4(struct list *l) {
  for (size_t i = 0; i < l->count; i++)
    for (size_t j = 0; j < i; j++)
      if (l->items[i].id == l->items[j].id)
        merge(&l->items[i], &l->items[j]);
}
void a5(struct list *l) {
  for (size_t i = 0; i + 1 < l->count; i++)
    merge(&l->items[i], &l->items[i + 1]);
}
void a6(struct list *l, size_t i, size_t j) {
  if (i < j && j < l->count)
    merge(&l->items[i], &l->items[j]);
}
void a7(struct list *l, size_t i, size_t j) {
  if (i != j)
    merge(l->items + i, l->items + j);
}
void b1(struct list *l, size_t i, size_t j) {
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
  merge(&l->items[i], &l->items[j]);
}
void b2(struct list *l, size_t i, size_t j) {
  if (i != j) {
    i = j;
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    merge(&l->items[i], &l->items[j]);
  }
}
void b3(struct list *l, size_t i, size_t j) {
  if (i != j || l->count > 3)
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    merge(&l->items[i], &l->items[j]);
}
void b4(struct list *l) {
  for (size_t i = 0; i < l->count; i++)
    for (size_t j = i; j < l->count; j++)
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
      merge(&l->items[i], &l->items[j]);
}
void b5(struct list *l) {
  for (size_t i = 0; i < l->count; i++)
    for (size_t j = i + 1; j < l->count; j++) {
      j--;
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
      merge(&l->items[i], &l->items[j]);
    }
}
void b6(struct list *l, size_t i, size_t j) {
  if (i == j)
    l->count = 0;
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
  merge(&l->items[i], &l->items[j]);
}
void b7(struct list *l, size_t i, size_t j) {
  if (i <= j)
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    merge(&l->items[i], &l->items[j]);
}
void a8(struct list *l, size_t i, size_t j) {
  struct item *a = &l->items[i];
  struct item *b = &l->items[j];
  if (a != b)
    merge(a, b);
}
void a9(struct list *l, size_t i, size_t j) {
  if (i == j)
    return;
  struct item *a = &l->items[i];
  struct item *b = &l->items[j];
  merge(a, b);
}
static struct item *find(struct list *l, int id) {
  for (size_t i = 0; i < l->count; i++)
    if (l->items[i].id == id)
      return &l->items[i];
  return NULL;
}
void a10(struct list *l, int x, int y) {
  struct item *a = find(l, x), *b = find(l, y);
  if (!a || !b || a == b)
    return;
  merge(a, b);
}
void a11(struct list *l, int x, int y) {
  struct item *a = find(l, x), *b = find(l, y);
  if (a && b && a != b)
    merge(a, b);
}
void a12(struct list *l, size_t i) {
  size_t last = l->count - 1;
  if (i != last)
    merge(&l->items[i], &l->items[last]);
}
void a13(struct list *l, size_t i) {
  if (i + 1 < l->count)
    merge(&l->items[i], &l->items[l->count - 1]);
}
void a15(struct list *l, size_t i, size_t j) {
  if (i == j) {
    return;
  } else {
    merge(&l->items[i], &l->items[j]);
  }
}
void a16(struct list *l, size_t i, size_t j) {
  i != j ? merge(&l->items[i], &l->items[j]) : (void)0;
}
void a17(struct list *l) {
  for (struct item *a = l->items; a < l->items + l->count; a++)
    for (struct item *b = a + 1; b < l->items + l->count; b++)
      merge(a, b);
}
void a18(struct list *l) {
  size_t kept = 0;
  for (size_t i = 0; i < l->count; i++) {
    if (kept != i)
      merge(&l->items[kept], &l->items[i]);
    kept++;
  }
}
void b8(struct list *l, size_t i, size_t j) {
  if (i != j) {
    for (int k = 0; k < 3; k++) {
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
      merge(&l->items[i], &l->items[j]);
      i++;
    }
  }
}
void b9(struct list *l, size_t i, size_t j) {
  if (i == j)
    goto out;
  merge(&l->items[i], &l->items[j]);
  return;
out:
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
  merge(&l->items[i], &l->items[j]);
}
void b10(struct list *l, size_t i, size_t j) {
  if (i == j)
    goto out;
  i = j;
out:
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
  merge(&l->items[i], &l->items[j]);
}
void b11(struct list *l, size_t i, size_t j) {
  if (i < j - 1)
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    merge(&l->items[i], &l->items[j]);
}
void b12(struct list *l, size_t i, size_t j) {
  struct item *a = &l->items[i];
  struct item *b = &l->items[j];
  i++;
  if (i != j)
// expected-error@+1 {{'b' and 'a' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    merge(a, b);
}
void b13(struct list *l, size_t i, size_t j) {
  if (i != j || i == 0)
    return;
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
  merge(&l->items[i], &l->items[j]);
}
void b14(struct list *l, size_t i, size_t j) {
  while (i == j) {
    if (l->count)
      break;
  }
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
  merge(&l->items[i], &l->items[j]);
}
static void bump(size_t *p) { ++*p; }
void b15(struct list *l, size_t i, size_t j) {
  if (i != j) {
    bump(&i);
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    merge(&l->items[i], &l->items[j]);
  }
}
void b18(struct list *l, size_t i, size_t j) {
  if (l->items[i].id != l->items[j].id && j)
// expected-error@+1 {{'&l->items[j]' and '&l->items[i]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    i = j, merge(&l->items[i], &l->items[j]);
}
