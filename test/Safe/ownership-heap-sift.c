// The last element of a heap goes where the sifting ended, unless it was the
// only one: RFC 0043, amendment 351.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct m {
  int k;
};
struct timer {
  long due;
  struct m *WEAVEC_OWNED m;
};
struct heap {
  struct timer *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) v;
  int count, cap;
};
struct timer p1(struct heap *h) {
  if (h->count == 0)
    abort();
  struct timer top = h->v[0], last = h->v[--h->count];
  int i = 0;
  while (2 * i + 1 < h->count) {
    int c = 2 * i + 1;
    if (c + 1 < h->count && h->v[c + 1].due < h->v[c].due)
      c++;
    if (last.due <= h->v[c].due)
      break;
    h->v[i] = h->v[c];
    i = c;
  }
  if (h->count > 0)
    h->v[i] = last;
  return top;
}
struct timer p2(struct heap *h) {
  if (h->count == 0)
    abort();
  struct timer top = h->v[0];
  struct timer last = h->v[--h->count];
  int i = 0;
  while (2 * i + 1 < h->count) {
    int c = 2 * i + 1;
    if (c + 1 < h->count && h->v[c + 1].due < h->v[c].due)
      c++;
    if (last.due <= h->v[c].due)
      break;
    h->v[i] = h->v[c];
    i = c;
  }
  if (h->count > 0)
    h->v[i] = last;
  return top;
}
struct pq {
  struct m * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) v;
  int count, cap;
  int (*cmp)(const struct m *, const struct m *);
};
struct m *WEAVEC_OWNED q1(struct pq *h) {
  if (h->count == 0)
    abort();
  struct m *top = h->v[0], *last = h->v[--h->count];
  int i = 0;
  while (2 * i + 1 < h->count) {
    int c = 2 * i + 1;
    if (c + 1 < h->count && h->v[c + 1]->k < h->v[c]->k)
      c++;
    if (last->k <= h->v[c]->k)
      break;
    h->v[i] = h->v[c];
    i = c;
  }
  if (h->count > 0)
    h->v[i] = last;
  return top;
}
static bool less(const struct m *a, const struct m *b) { return a->k < b->k; }
static void shrink(struct pq *h) {
  if (h->count > 0)
    h->count--;
}
struct m *WEAVEC_OWNED g1(struct pq *h) {
  if (!h->count)
    return NULL;
  struct m *top = h->v[0];
  struct m *last = h->v[--h->count];
  int i = 0, c;
  while ((c = 2 * i + 1) < h->count) {
    if (c + 1 < h->count && less(h->v[c + 1], h->v[c]))
      c++;
    if (!less(h->v[c], last))
      break;
    h->v[i] = h->v[c];
    i = c;
  }
  if (h->count)
    h->v[i] = last;
  return top;
}
struct m *WEAVEC_OWNED g2(struct pq *h) {
  if (!h->count)
    return NULL;
  struct m *top = h->v[0];
  h->count--;
  struct m *last = h->v[h->count];
  int i = 0;
  for (int c = 1; c < h->count; c = 2 * i + 1) {
    if (c + 1 < h->count && h->cmp(h->v[c + 1], h->v[c]) < 0)
      c++;
    if (h->cmp(h->v[c], last) >= 0)
      break;
    h->v[i] = h->v[c];
    i = c;
  }
  if (h->count > 0) {
    h->v[i] = last;
  }
  return top;
}
struct m *WEAVEC_OWNED g3(struct pq *h) {
  if (!h->count)
    return NULL;
  struct m *top = h->v[0];
  struct m *last = h->v[h->count - 1];
  h->count--;
  int i = 0;
  while (2 * i + 1 < h->count) {
    int c = 2 * i + 1;
    if (h->v[c]->k >= last->k)
      break;
    h->v[i] = h->v[c];
    i = c;
  }
  if (h->count != 0)
    h->v[i] = last;
  return top;
}
// the wrong test
struct m *WEAVEC_OWNED b1(struct pq *h) {
  if (!h->count)
    return NULL;
  struct m *top = h->v[0], *last = h->v[--h->count];
  int i = 0;
  while (2 * i + 1 < h->count) {
    int c = 2 * i + 1;
    if (h->v[c]->k >= last->k)
      break;
    h->v[i] = h->v[c];
    i = c;
  }
  if (h->count > 1)
    h->v[i] = last;
// expected-error@+1 {{returning while 'last' may still own its block, when 'h->count > 1' is false [weavec-safe:owner-leak]}}
  return top;
}
// not the first
struct m *WEAVEC_OWNED b2(struct pq *h) {
  if (!h->count)
    return NULL;
  struct m *top = h->v[1], *last = h->v[--h->count];
  int i = 1;
  while (2 * i + 1 < h->count) {
    int c = 2 * i + 1;
    if (h->v[c]->k >= last->k)
      break;
    h->v[i] = h->v[c];
    i = c;
  }
  if (h->count > 0)
    h->v[i] = last;
// expected-error@+1 {{returning while 'last' may still own its block, when 'h->count > 0' is false [weavec-safe:owner-leak]}}
  return top;
}
// the count changes in between
struct m *WEAVEC_OWNED b3(struct pq *h) {
  if (!h->count)
    return NULL;
  struct m *top = h->v[0], *last = h->v[--h->count];
  int i = 0;
  while (2 * i + 1 < h->count) {
    int c = 2 * i + 1;
    if (h->v[c]->k >= last->k)
      break;
    h->v[i] = h->v[c];
    i = c;
  }
  shrink(h);
  if (h->count > 0)
    h->v[i] = last;
// expected-error@+1 {{returning while 'last' may still own its block, when 'h->count > 0' is false [weavec-safe:owner-leak]}}
  return top;
}
struct m *WEAVEC_OWNED b4(struct pq *h) {
  if (!h->count)
    return NULL;
  struct m *top = h->v[0], *last = h->v[--h->count];
  int i = 0;
  while (2 * i + 1 < h->count) {
    int c = 2 * i + 1;
    if (h->v[c]->k >= last->k) {
      h->v[i] = last;
      break;
    }
    h->v[i] = h->v[c];
    i = c;
  }
  if (h->count > 0)
// expected-error@+1 {{'last' is used after it may have been moved into 'h->v[i]' [weavec-safe:owner-moved]}}
    h->v[i] = last;
// expected-error@+1 {{returning while 'last' may still own its block, when '2 * i + 1 < h->count' is false [weavec-safe:owner-leak]}}
  return top;
}
