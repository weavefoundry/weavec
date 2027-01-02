// RFC 0043 amendment 52: in the sift of a binary heap and in an insertion
// sort, `a[i] = a[e]; i = e;`, one element is there twice, `a[i]`, at the head
// of the loop and after it, and the assignment after the loop fills it.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -fweavec-safe -DRUN %s -o %t && %t
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  int freq, at;
};
struct heap {
  struct node *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  int len, cap;
  int (*order)(const void *, const void *);
};
struct entry {
  char *WEAVEC_OWNED key;
  int rank;
};
struct queue {
  struct entry *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) a;
  int len, cap;
};

#ifdef RUN
int less(const struct node *a, const struct node *b) {
  return a->freq < b->freq;
}
#else
int less(const struct node *a, const struct node *b);
#endif

void push(struct heap *h, struct node *WEAVEC_OWNED n) {
  if (h->len == h->cap)
    abort();
  int i = h->len++;
  while (i > 0 && h->items[(i - 1) / 2]->freq > n->freq) {
    h->items[i] = h->items[(i - 1) / 2];
    i = (i - 1) / 2;
  }
  h->items[i] = n;
}
struct node *WEAVEC_OWNED pop(struct heap *h) {
  if (h->len == 0)
    return NULL;
  struct node *top = h->items[0];
  h->items[0] = NULL;
  struct node *last = h->items[--h->len];
  h->items[h->len] = NULL;
  int i = 0;
  for (;;) {
    int c = 2 * i + 1;
    if (c >= h->len)
      break;
    if (c + 1 < h->len && less(h->items[c + 1], h->items[c]))
      c++;
    if (last->freq <= h->items[c]->freq)
      break;
    h->items[i] = h->items[c];
    i = c;
  }
  h->items[i] = last;
  return top;
}
// From 1, stepped by the `for`, and through a local for the array.
void push_from_one(struct heap *h, struct node *WEAVEC_OWNED n) {
  if (h->len + 1 >= h->cap)
    abort();
  struct node **a = h->items;
  int i;
  for (i = ++h->len; i > 1 && a[i / 2]->freq > n->freq; i /= 2)
    a[i] = a[i / 2];
  a[i] = n;
}
// The element says where it is.
void push_indexed(struct heap *h, struct node *WEAVEC_OWNED n) {
  if (h->len == h->cap)
    abort();
  int i = h->len++;
  while (i > 0) {
    int p = (i - 1) / 2;
    if (h->order(n, h->items[p]) >= 0)
      break;
    h->items[i] = h->items[p];
    h->items[i]->at = i;
    i = p;
  }
  h->items[i] = n;
  h->items[i]->at = i;
}
void sink(struct heap *h, int i, struct node *WEAVEC_OWNED n) {
  int c;
  while ((c = 2 * i + 1) < h->len) {
    if (less(h->items[c], n)) {
      h->items[i] = h->items[c];
      i = c;
    } else {
      break;
    }
  }
  h->items[i] = n;
}
void push_entry(struct queue *q, struct entry e) {
  if (q->len == q->cap)
    abort();
  struct entry *a = q->a;
  int i = q->len++;
  while (i > 0 && a[(i - 1) / 2].rank > e.rank) {
    a[i] = a[(i - 1) / 2];
    i = (i - 1) / 2;
  }
  a[i] = e;
}
void sort(struct node *WEAVEC_OWNED *WEAVEC_COUNTED_BY(n) a, int n) {
  for (int i = 1; i < n; i++) {
    struct node *x = a[i];
    int j = i;
    while (j > 0 && less(x, a[j - 1])) {
      a[j] = a[j - 1];
      --j;
    }
    a[j] = x;
  }
}
void sort_entries(struct entry *WEAVEC_COUNTED_BY(n) a, int n) {
  for (int i = 1; i < n; i++) {
    struct entry x = a[i];
    int j;
    for (j = i; j > 0 && strcmp(x.key, a[j - 1].key) < 0; j--)
      a[j] = a[j - 1];
    a[j] = x;
  }
}
// A pointer to an entry is not to what the entry owns.
void swap(struct queue *q, int i, int j) {
  struct entry *a = &q->a[i], *b = &q->a[j];
  struct entry t = *a;
  *a = *b;
  *b = t;
}

#ifdef RUN
int main(void) {
  struct heap h = {.items = calloc(8, sizeof *h.items), .len = 0, .cap = 8};
  if (!h.items)
    return 1;
  const int in[] = {5, 3, 8, 1, 9, 2, 7};
  for (int i = 0; i < 7; ++i) {
    struct node *n = calloc(1, sizeof *n);
    if (!n)
      abort();
    n->freq = in[i];
    push(&h, n);
  }
  int last = 0;
  struct node *n;
  while ((n = pop(&h)) != NULL) {
    if (n->freq < last)
      abort();
    last = n->freq;
    free(n);
  }
  for (int i = 0; i < 8; ++i) {
    free(h.items[i]);
    h.items[i] = NULL;
  }
  free(h.items);
  return last != 9;
}
#else
// The index stays where it was, or goes elsewhere.
void no_step(struct heap *h, int i, int c, struct node *WEAVEC_OWNED n) {
  while (h->items[c]->freq < n->freq) {
    h->items[i] = h->items[c]; // expected-error {{'h->items[c]' is moved out and still holds the pointer}}
    c = 2 * c + 1;
  }
  h->items[i] = n;
}
void other_step(struct heap *h, int i, struct node *WEAVEC_OWNED n) {
  while (i > 0) {
    h->items[i] = h->items[(i - 1) / 2]; // expected-error {{'h->items[(i - 1) / 2]' is moved out}}
    i = i / 2;
  }
  h->items[i] = n;
}
void steps_first(struct heap *h, int i, struct node *WEAVEC_OWNED n) {
  while (i > 0) {
    int p = (i - 1) / 2;
    h->items[i] = h->items[p]; // expected-error {{'h->items[p]' is moved out}}
    p = p / 2;
    i = p;
  }
  h->items[i] = n;
}
void skips(struct heap *h, int i, struct node *WEAVEC_OWNED n) {
  for (; i > 1; i /= 2) {
    if (h->items[i / 2]->freq == 3)
      continue;
    h->items[i] = h->items[i / 2]; // expected-error {{'h->items[i / 2]' is moved out}}
  }
  h->items[i] = n;
}
// Leaving in between, and leaving with the hole.
void leaves(struct heap *h, int i, struct node *WEAVEC_OWNED n) {
  while (i > 0) {
    int p = (i - 1) / 2;
    h->items[i] = h->items[p]; // expected-error {{'h->items[p]' is moved out}}
    if (h->items[i]->freq == 4)
      break;
    i = p;
  }
  h->items[i] = n;
}
int returns(struct heap *h, int i, struct node *WEAVEC_OWNED n) {
  while (i > 0) {
    int p = (i - 1) / 2;
    if (h->items[p]->freq == 4) {
      free(n);
      return 0;
    }
    h->items[i] = h->items[p]; // expected-error {{'h->items[p]' is moved out}}
    i = p;
  }
  h->items[i] = n;
  return 1;
}
void never_filled(struct heap *h, int i) {
  while (i > 0) {
    h->items[i] = h->items[(i - 1) / 2]; // expected-error {{'h->items[(i - 1) / 2]' is moved out}}
    i = (i - 1) / 2;
  }
}
void fills_another(struct heap *h, int i, struct node *WEAVEC_OWNED n) {
  while (i > 0) {
    h->items[i] = h->items[(i - 1) / 2]; // expected-error {{'h->items[(i - 1) / 2]' is moved out}}
    i = (i - 1) / 2;
  }
  h->items[i + 1] = n;
}
void fills_sometimes(struct heap *h, int i, struct node *WEAVEC_OWNED n) {
  while (i > 0) {
    h->items[i] = h->items[(i - 1) / 2]; // expected-error {{'h->items[(i - 1) / 2]' is moved out}}
    i = (i - 1) / 2;
  }
  if (n)
    h->items[i] = n;
}
// The hole is read, released, or given to a function that may do either.
void reads(struct heap *h, int i, struct node *WEAVEC_OWNED n) {
  while (i > 0 && h->items[i]->freq != 2) {
    h->items[i] = h->items[(i - 1) / 2]; // expected-error {{'h->items[(i - 1) / 2]' is moved out}}
    i = (i - 1) / 2;
  }
  h->items[i] = n;
}
void releases(struct heap *h, int i, struct node *WEAVEC_OWNED n) {
  while (i > 0) {
    int p = (i - 1) / 2;
    free(h->items[i]);
    h->items[i] = h->items[p]; // expected-error {{'h->items[p]' is moved out}}
    i = p;
  }
  h->items[i] = n;
}
void shrink(struct heap *h);
void calls(struct heap *h, int i, struct node *WEAVEC_OWNED n) {
  while (i > 0) {
    int p = (i - 1) / 2;
    shrink(h);
    h->items[i] = h->items[p]; // expected-error {{'h->items[p]' is moved out}}
    i = p;
  }
  h->items[i] = n;
}
static struct heap shared;
void in_a_global(int i, struct node *WEAVEC_OWNED n) {
  while (i > 0 && less(n, shared.items[(i - 1) / 2])) {
    shared.items[i] = shared.items[(i - 1) / 2]; // expected-error {{'shared.items[(i - 1) / 2]' is moved out}}
    i = (i - 1) / 2;
  }
  shared.items[i] = n;
}
void too_small(struct heap *h, unsigned char i, struct node *WEAVEC_OWNED n) {
  while (i > 0) {
    int p = i * 2;
    h->items[i] = h->items[p]; // expected-error {{'h->items[p]' is moved out}}
    i = p;
  }
  h->items[i] = n;
}
// The loop starts elsewhere than at the element that was taken.
void sorts_wrong(struct node *WEAVEC_OWNED *WEAVEC_COUNTED_BY(n) a, int n,
                 int i) {
  struct node *x = a[i]; // expected-error {{'a[i]' is moved out and still holds the pointer}}
  int j = i + 1;
  while (j > 0 && less(x, a[j - 1])) {
    a[j] = a[j - 1];
    --j;
  }
  a[j] = x;
}
// What an entry owned does go with it.
int reads_key(struct queue *q) {
  const char *key = q->a[0].key;
  struct entry e = q->a[0];
  q->a[0] = (struct entry){0};
  free(e.key);
  return key[0]; // expected-error {{'key' points into what 'q->a[...]' owned before it was moved into 'e'}}
}
struct tree {
  struct tree *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) kids;
  int n;
};
void drop(struct tree t);
int reads_kid(struct tree *t) {
  struct tree *kid = &t->kids[0].kids[0];
  struct tree first = t->kids[0];
  t->kids[0] = (struct tree){0};
  drop(first);
  return kid->n; // expected-error {{'kid' points into what 't->kids[...]' owned before it was moved into 'first'}}
}
#endif
