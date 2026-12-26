// RFC 0043 amendment 138: an element that a function takes out of an array
// that has a count, whose place the last element takes unless it was the last
// one: its place holds nothing then, on either way.

// RUN: %weavec_cc -fweavec-safe -O2 %s -o %t
// RUN: env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -fweavec-safe -O0 -fweavec-safe-checks=bounds %s -o %t
// RUN: env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -fweavec-safe -O2 -fweavec-safe-checks=full %s -o %t
// RUN: env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -fweavec-safe -O2 -fweavec-checks=verify %s -o %t
// RUN: env WEAVEC_RT_LEAKS=1 %t | FileCheck %s

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item {
  int v;
};
struct heap {
  struct item *WEAVEC_OWNED *WEAVEC_COUNTED_BY(cap) WEAVEC_OWNED a;
  size_t cap;
  size_t n;
};
struct pair {
  char *WEAVEC_OWNED k;
  int v;
};
struct table {
  struct pair *WEAVEC_COUNTED_BY(cap) WEAVEC_OWNED a;
  size_t cap;
  size_t n;
};

static void sift(struct heap *h, size_t i) {
  for (;;) {
    size_t least = i;
    for (size_t c = 2 * i + 1; c < h->n && c <= 2 * i + 2; c++)
      if (h->a[c]->v < h->a[least]->v)
        least = c;
    if (least == i)
      return;
    struct item *t = h->a[i];
    h->a[i] = h->a[least];
    h->a[least] = t;
    i = least;
  }
}

static struct item *WEAVEC_OWNED pop1(struct heap *h) {
  if (h->n == 0)
    return NULL;
  struct item *top = h->a[0];
  struct item *last = h->a[--h->n];
  if (h->n > 0) {
    h->a[0] = last;
    sift(h, 0);
  }
  return top;
}

static struct item *WEAVEC_OWNED pop2(struct heap *h) {
  if (h->n == 0)
    return NULL;
  struct item *top = h->a[0];
  if (--h->n > 0) {
    h->a[0] = h->a[h->n];
    sift(h, 0);
  }
  return top;
}

static struct item *WEAVEC_OWNED pop3(struct heap *h) {
  if (h->n == 0)
    return NULL;
  struct item *top = h->a[0];
  struct item *last = h->a[h->n - 1];
  h->n--;
  if (h->n == 0)
    return top;
  h->a[0] = last;
  sift(h, 0);
  return top;
}

static struct item *WEAVEC_OWNED take(struct heap *h, size_t i) {
  struct item *it = h->a[i];
  if (i + 1 < h->n)
    h->a[i] = h->a[h->n - 1];
  h->n--;
  return it;
}

static void drop(struct heap *h, size_t i) {
  free(h->a[i]);
  h->n--;
  if (i != h->n)
    h->a[i] = h->a[h->n];
}

static int removed(struct table *t, const char *k) {
  for (size_t i = 0; i < t->n; i++)
    if (strcmp(t->a[i].k, k) == 0) {
      size_t last = t->n - 1;
      free(t->a[i].k);
      if (i != last)
        t->a[i] = t->a[last];
      t->n = last;
      return 1;
    }
  return 0;
}

static struct pair first(struct table *t) {
  struct pair top = t->a[0];
  struct pair last = t->a[--t->n];
  if (t->n > 0)
    t->a[0] = last;
  return top;
}

static void replace(struct table *t, size_t i) {
  struct pair last = t->a[--t->n];
  if (i < t->n) {
    free(t->a[i].k);
    t->a[i] = last;
  } else {
    free(last.k);
  }
}

static void push(struct heap *h, int v) {
  struct item *it = malloc(sizeof *it);
  if (it == NULL)
    abort();
  it->v = v;
  size_t i = h->n++;
  h->a[i] = it;
  while (i > 0 && h->a[(i - 1) / 2]->v > h->a[i]->v) {
    struct item *t = h->a[i];
    h->a[i] = h->a[(i - 1) / 2];
    h->a[(i - 1) / 2] = t;
    i = (i - 1) / 2;
  }
}

static void add(struct table *t, const char *k, int v) {
  t->a[t->n].k = strdup(k);
  t->a[t->n].v = v;
  t->n++;
}

static void show(struct item *WEAVEC_OWNED it, const struct heap *h) {
  printf(" %d", it != NULL ? it->v : -1);
  free(it);
  if (h->a[h->n] != NULL)
    printf("(held)");
}

int main(void) {
  struct heap h = {calloc(8, sizeof(struct item *)), 8, 0};
  struct table t = {calloc(8, sizeof(struct pair)), 8, 0};
  if (h.a == NULL || t.a == NULL)
    abort();
  // CHECK: pops: 1 2 3 4 5 6
  printf("pops:");
  for (int v = 6; v > 0; v--)
    push(&h, v);
  while (h.n > 0) {
    show(pop1(&h), &h);
    show(pop2(&h), &h);
    show(pop3(&h), &h);
  }
  // CHECK-NEXT: one: 7 8 9 10
  printf("\none:");
  push(&h, 7);
  show(pop1(&h), &h);
  push(&h, 8);
  show(pop2(&h), &h);
  push(&h, 9);
  show(pop3(&h), &h);
  push(&h, 10);
  show(take(&h, 0), &h);
  // CHECK-NEXT: takes: 2 3 1
  printf("\ntakes:");
  for (int v = 1; v < 5; v++)
    push(&h, v);
  show(take(&h, 1), &h);
  drop(&h, 1);
  show(take(&h, 1), &h);
  show(take(&h, 0), &h);
  push(&h, 1);
  drop(&h, 0);
  printf("\n");
  free(h.a);
  // CHECK-NEXT: 1 0 1 1: 2
  add(&t, "a", 1);
  add(&t, "b", 2);
  add(&t, "c", 3);
  add(&t, "d", 4);
  int first_removed = removed(&t, "a");
  int missing = removed(&t, "x");
  int second = removed(&t, "c");
  int third = removed(&t, "d");
  printf("%d %d %d %d: %d\n", first_removed, missing, second, third,
         t.a[0].v);
  // CHECK-NEXT: b 2, e 5, f 6, null, 0
  struct pair p = first(&t);
  printf("%s %d", p.k, p.v);
  free(p.k);
  add(&t, "e", 5);
  add(&t, "f", 6);
  p = first(&t);
  printf(", %s %d", p.k, p.v);
  free(p.k);
  add(&t, "g", 7);
  replace(&t, 1);
  p = first(&t);
  printf(", %s %d, %s, %zu\n", p.k, p.v, t.a[0].k ? "held" : "null", t.n);
  free(p.k);
  free(t.a);
  return 0;
}
