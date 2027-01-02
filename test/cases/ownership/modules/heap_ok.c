// RFC 0043: a priority queue of structs that own a string, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

/* A priority queue of structs by value with owners, sifted by swaps. */
struct task { int prio; char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL name; };
struct heap { struct task *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) t; size_t n, cap; };

static void swap(struct task *a, struct task *b) {
  struct task tmp = *a;
  *a = *b;
  *b = tmp;
}

int heap_push(struct heap *h, int prio, const char *WEAVEC_NULL_TERMINATED name) {
  if (h->n == h->cap) {
    size_t cap = h->cap ? h->cap * 2 : 4;
    struct task *t = realloc(h->t, cap * sizeof *t);
    if (!t)
      return -1;
    h->t = t;
    h->cap = cap;
  }
  char *copy = strdup(name);
  if (!copy)
    return -1;
  size_t i = h->n++;
  h->t[i] = (struct task){prio, copy};
  while (i > 0 && h->t[(i - 1) / 2].prio > h->t[i].prio) {
    struct task tmp = h->t[i];
    h->t[i] = h->t[(i - 1) / 2];
    h->t[(i - 1) / 2] = tmp;
    i = (i - 1) / 2;
  }
  return 0;
}

int heap_pop(struct heap *h, struct task *WEAVEC_DROPS out) {
  free(out->name);
  out->name = NULL;
  return h->n > 0;
}

struct task heap_take(struct heap *h) {
  struct task none = {0};
  if (h->n == 0)
    return none;
  struct task top = h->t[0];
  h->t[0] = h->t[--h->n];
  h->t[h->n] = none;
  size_t i = 0;
  for (;;) {
    size_t l = 2 * i + 1, m = i;
    if (l < h->n && h->t[l].prio < h->t[m].prio) m = l;
    if (l + 1 < h->n && h->t[l + 1].prio < h->t[m].prio) m = l + 1;
    if (m == i) break;
    struct task tmp = h->t[i];
    h->t[i] = h->t[m];
    h->t[m] = tmp;
    i = m;
  }
  return top;
}

void heap_free(struct heap *WEAVEC_DROPS h) {
  for (size_t i = 0; i < h->n; ++i)
    free(h->t[i].name);
  free(h->t);
  memset(h, 0, sizeof *h);
}

int main(void) {
  struct heap h = {0};
  heap_push(&h, 3, "c");
  heap_push(&h, 1, "a");
  heap_push(&h, 2, "b");
  while (h.n) {
    struct task t = heap_take(&h);
    if (t.name)
      printf("%s ", t.name);
    free(t.name);
  }
  puts("");
  heap_free(&h);
  return 0;
}
