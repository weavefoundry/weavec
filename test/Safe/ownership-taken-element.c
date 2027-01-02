// RFC 0043 amendment 136: an element that a function takes out of an array of
// owners is cleared by the compiler, where a count says that the array holds
// one less, and the function neither reads that element again nor clears one.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  int k;
};
struct list {
  struct node *WEAVEC_OWNED *WEAVEC_OWNED a;
  int n, cap;
};
struct entry {
  char *WEAVEC_OWNED key;
  int value;
};
struct table {
  struct entry *WEAVEC_OWNED a;
  int n;
};

// The last one.
struct node *WEAVEC_OWNED pop(struct list *l) {
  return l->n ? l->a[--l->n] : NULL;
}
struct entry pop_entry(struct table *t) { return t->a[--t->n]; }
struct node *WEAVEC_OWNED pop_local(struct list *l) {
  struct node *x = l->a[l->n - 1];
  l->n--;
  return x;
}
void pop_free(struct list *l) {
  while (l->n > 0)
    free(l->a[--l->n]);
}

// Another takes its place: the two may be one element.
void remove_swap(struct list *l, int i) {
  free(l->a[i]);
  l->a[i] = l->a[--l->n];
}
struct node *WEAVEC_OWNED take_swap(struct list *l, int i) {
  struct node *x = l->a[i];
  l->a[i] = l->a[--l->n];
  return x;
}
struct node *WEAVEC_OWNED take_root(struct list *l) {
  struct node *root = l->a[0];
  struct node *last = l->a[l->n - 1];
  l->a[0] = last;
  last->k = 0;
  l->n--;
  return root;
}
struct node *WEAVEC_OWNED take_root_step(struct list *l) {
  struct node *root = l->a[0];
  struct node *last = l->a[--l->n];
  l->a[0] = last;
  return root;
}
void remove_last(struct list *l, int i) {
  int last = l->n - 1;
  free(l->a[i]);
  l->a[i] = l->a[last];
  l->n = last;
}
void remove_entry(struct table *t, int i) {
  free(t->a[i].key);
  t->a[i] = t->a[--t->n];
}

// The ones after it move up.
void remove_shift(struct list *l, int i) {
  free(l->a[i]);
  for (int j = i; j < l->n - 1; j++)
    l->a[j] = l->a[j + 1];
  l->n--;
}
void remove_shift_entry(struct table *t, int i) {
  free(t->a[i].key);
  for (int j = i; j < t->n - 1; j++)
    t->a[j] = t->a[j + 1];
  t->n--;
}
struct node *WEAVEC_OWNED take_shift(struct list *l, int i) {
  struct node *x = l->a[i];
  for (int j = i; j < l->n - 1; j++)
    l->a[j] = l->a[j + 1];
  l->n--;
  return x;
}

// What stays moves together: `w` may be `r`.
void keep_odd(struct list *l) {
  int w = 0;
  for (int r = 0; r < l->n; r++) {
    if (l->a[r]->k % 2)
      l->a[w++] = l->a[r];
    else
      free(l->a[r]);
  }
  l->n = w;
}
void keep_odd_local(struct list *l) {
  int w = 0;
  for (int r = 0; r < l->n; r++) {
    struct node *x = l->a[r];
    if (x->k % 2 == 0) {
      free(x);
      continue;
    }
    l->a[w++] = x;
  }
  l->n = w;
}
void keep_entries(struct table *t) {
  int w = 0;
  for (int r = 0; r < t->n; r++) {
    if (t->a[r].value)
      t->a[w++] = t->a[r];
    else
      free(t->a[r].key);
  }
  t->n = w;
}

// Nothing leaves the array: the hole that moves is filled at the end.
void insertion_sort(struct list *l) {
  for (int i = 1; i < l->n; i++) {
    struct node *x = l->a[i];
    int j = i - 1;
    while (j >= 0 && l->a[j]->k > x->k) {
      l->a[j + 1] = l->a[j];
      j--;
    }
    l->a[j + 1] = x;
  }
}
void insertion_sort_off(struct list *l) {
  for (int i = 1; i < l->n; i++) {
    struct node *x = l->a[i]; // expected-error {{'l->a[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    int j = i - 1;
    while (j >= 0 && l->a[j]->k > x->k) {
      l->a[j + 1] = l->a[j]; // expected-error {{owner-slot}}
      j--;
    }
    l->a[j] = x;
  }
}

// No count goes down.
void no_count(struct list *l, int i) {
  free(l->a[i]); // expected-error {{'l->a[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
}
struct node *WEAVEC_OWNED peek(struct list *l) {
  return l->a[l->n - 1]; // expected-error {{'l->a[l->n - 1]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
}
// It is read again.
void read_again(struct list *l, int i) {
  free(l->a[i]); // expected-error {{'l->a[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  printf("%d\n", l->a[i]->k);
  l->n--;
}
void read_drained(struct list *l) {
  for (int i = 0; i < l->n; i++)
    free(l->a[i]); // expected-error {{'l->a[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  printf("%d\n", l->a[0]->k);
  l->n = 0;
}
void same_index(struct list *l, int i) {
  for (; l->n > 0; l->n--)
    free(l->a[i]); // expected-error {{owner-slot}}
}
// Where one element is left, `l->a[0]` is the one that was cleared first.
struct node *WEAVEC_OWNED cleared_early(struct list *l) {
  struct node *root = l->a[0];
  struct node *last = l->a[--l->n];
  l->a[l->n] = NULL;
  l->a[0] = last;
  return root; // expected-error 1+ {{weavec-safe:}}
}
// It is one from the middle that moves, not the last: the count says nothing
// of where it was.
void past_the_end(struct list *l) {
  free(l->a[l->n - 1]);
  l->a[l->n - 1] = l->a[1]; // expected-error {{'l->a[1]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  l->n--;
}
void one_place(struct list *l, int i) {
  free(l->a[i]);
  for (int j = i + 1; j < l->n; j++)
    l->a[i] = l->a[j]; // expected-error {{owner-slot}}
  l->n--;
}
// The element is assigned what it held.
struct node *WEAVEC_OWNED itself(struct list *l, int i) {
  struct node *x = l->a[i]; // expected-error {{'l->a[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  l->a[i] = l->a[i];
  return x;
}
