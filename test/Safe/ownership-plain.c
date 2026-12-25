// RFC 0043 amendment 34: a local with no annotation takes the block of the
// place it was read from when the place is assigned: list code as C writes it.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// RUN: %weavec_cc -O2 -fweavec-safe -DRUN %s -o %t && %t
// expected-note@* 0+ {{}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  int v;
};
struct list {
  struct node *WEAVEC_OWNED head;
  int n;
};
struct table {
  struct node *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(size) slots;
  int size;
  int mask;
};

int pop(struct list *l) {
  struct node *n = l->head;
  if (!n)
    return -1;
  int v = n->v;
  l->head = n->next;
  free(n);
  return v;
}

int pop_by_name(struct list *l) {
  struct node *n = l->head;
  if (!n)
    return -1;
  int v = n->v;
  l->head = l->head->next;
  free(n);
  return v;
}

struct node *WEAVEC_OWNED detach(struct list *l) {
  struct node *n = l->head;
  if (n) {
    l->head = n->next;
    n->next = NULL;
  }
  return n;
}

int add_sorted(struct list *l, int v) {
  struct node *n = malloc(sizeof *n);
  if (!n)
    return -1;
  n->v = v;
  struct node *prev = NULL, *cur = l->head;
  while (cur && cur->v < v) {
    prev = cur;
    cur = cur->next;
  }
  n->next = cur;
  if (prev)
    prev->next = n;
  else
    l->head = n;
  l->n++;
  return 0;
}

int del(struct list *l, int v) {
  struct node *prev = NULL, *cur = l->head;
  while (cur && cur->v != v) {
    prev = cur;
    cur = cur->next;
  }
  if (!cur)
    return 0;
  if (prev)
    prev->next = cur->next;
  else
    l->head = cur->next;
  free(cur);
  l->n--;
  return 1;
}

int del_in_loop(struct table *t, int v) {
  int i = v % t->size;
  for (struct node *cur = t->slots[i], *prev = NULL; cur;
       prev = cur, cur = cur->next) {
    if (cur->v != v)
      continue;
    if (prev == NULL)
      t->slots[i] = cur->next;
    else
      prev->next = cur->next;
    free(cur);
    return 1;
  }
  return 0;
}

int del_by_link(struct list *l, int v) {
  for (struct node *WEAVEC_OWNED *p = &l->head; *p; p = &(*p)->next) {
    struct node *n = *p;
    if (n->v == v) {
      *p = n->next;
      free(n);
      return 1;
    }
  }
  return 0;
}

// A list that is a global, or in an array of them, and an owner local.
static struct node *WEAVEC_OWNED stack;
static struct node *WEAVEC_OWNED table[4];

static int push_global(int v) {
  struct node *n = malloc(sizeof *n);
  if (!n)
    return 0;
  n->v = v;
  n->next = stack;
  stack = n;
  return 1;
}
int pop_global(void) {
  struct node *n = stack;
  if (!n)
    return -1;
  int v = n->v;
  stack = n->next;
  free(n);
  return v;
}
int del_global(int v) {
  struct node *prev = NULL, *cur = table[v & 3];
  while (cur && cur->v != v) {
    prev = cur;
    cur = cur->next;
  }
  if (!cur)
    return 0;
  if (prev)
    prev->next = cur->next;
  else
    table[v & 3] = cur->next;
  free(cur);
  return 1;
}
// A list of the function's own, which other functions fill.
static int push(struct list *l, int v) {
  struct node *n = malloc(sizeof *n);
  if (!n)
    return 0;
  n->v = v;
  n->next = l->head;
  l->head = n;
  return 1;
}
int drain(void) {
  struct list l = {0};
  int sum = 0;
  if (!push(&l, 1) || !push(&l, 2))
    sum = -1;
  while (l.head) {
    struct node *n = l.head;
    l.head = n->next;
    sum += n->v;
    free(n);
  }
  return sum;
}
void free_all(struct node *WEAVEC_OWNED head) {
  while (head) {
    struct node *n = head;
    head = head->next;
    free(n);
  }
}

#ifndef RUN
void node_free(struct node *WEAVEC_OWNED n);
void use(struct list *l);

// The place still owns the block.
void early(struct list *l, int c) {
  struct node *n = l->head;
  if (c)
    node_free(n);
  l->head = NULL;
  node_free(n); // expected-error {{'n' is used after it may have been moved to 'node_free' [weavec-safe:owner-moved]}}
}

void twice(struct list *l) {
  struct node *n = l->head;
  if (!n)
    return;
  l->head = n->next;
  free(n);
  free(n); // expected-error {{'n' is used after it was released by 'free' [weavec-safe:owner-moved]}}
}

// Another owner took the block.
void moved(struct list *l) {
  struct node *n = l->head;
  struct node *WEAVEC_OWNED m = l->head;
  l->head = NULL;
  node_free(m);
  node_free(n); // expected-error 1+ {{weavec-safe:}}
}

// A call may have released it.
void called(struct list *l) {
  struct node *n = l->head;
  use(l);
  l->head = NULL; // expected-error {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  node_free(n); // expected-error 1+ {{weavec-safe:}}
}

// Another element.
void element(struct table *t, int i) {
  struct node *n = t->slots[i]; // expected-error {{'t->slots[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  i++;
  t->slots[i] = NULL;
  node_free(n);
}
void size(struct table *t, int h) {
  struct node *n = t->slots[h & t->mask]; // expected-error {{weavec-safe:owner-slot}}
  t->mask = 1;
  t->slots[h & t->mask] = NULL;
  node_free(n);
}
void widen(struct table *t);
void resized(struct table *t, int h) {
  struct node *n = t->slots[h & t->mask]; // expected-error {{weavec-safe:owner-slot}}
  widen(t);
  t->slots[h & t->mask] = NULL;
  node_free(n);
}
// Once it is given up, the index may change.
void unlinked(struct table *t, int h, FILE *log) {
  struct node *n = t->slots[h & t->mask];
  fprintf(log, "%d\n", n->v);
  t->slots[h & t->mask] = n->next;
  t->mask = 1;
  free(n);
}
// The element that `i` says then is another.
void later(struct table *t, struct node *WEAVEC_OWNED y) {
  int i = 5;
  struct node *n = t->slots[i]; // expected-error {{'t->slots[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  i = 0;
  t->slots[i] = y;
  node_free(n);
}
// (Where one path had assigned it, and the index changed since.)
void looped(struct table *t, struct node *WEAVEC_OWNED y, int k) {
  int i = 0;
  struct node *n = NULL;
  while (i < k) {
    n = t->slots[i];
    if (n && n->v)
      break;
    t->slots[i] = NULL;
    node_free(n);
    i++;
  }
  i = 0;
  t->slots[i] = y;
  node_free(n); // expected-error {{weavec-safe:owner-moved}}
}

// `prev` is not the node before `cur`.
void behind(struct list *l, int v) {
  struct node *prev = NULL, *cur = l->head;
  while (cur && cur->v != v) {
    prev = cur;
    cur = cur->next;
    if (cur)
      cur = cur->next;
  }
  if (!cur)
    return;
  if (prev)
    prev->next = cur->next; // expected-error {{weavec-safe:owner-slot}}
  else
    l->head = cur->next; // expected-error 2 {{weavec-safe:owner-}}
  node_free(cur); // expected-error 1+ {{weavec-safe:}}
}

// The branches are the wrong way round.
void reversed(struct list *l, int v) {
  struct node *prev = NULL, *cur = l->head;
  while (cur && cur->v != v) {
    prev = cur;
    cur = cur->next;
  }
  if (!cur)
    return;
  if (prev)
    l->head = NULL; // expected-error {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  node_free(cur); // expected-error 1+ {{weavec-safe:}}
}

// Two owners of one block, while a call may look.
void shared(struct list *l) {
  struct node *n = malloc(sizeof *n);
  if (!n)
    return;
  struct node *cur = l->head;
  n->next = cur;
  use(l); // expected-error {{'l' is passed to 'use' while 'l->head' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  l->head = n; // expected-error {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
void counted(struct list *l) {
  struct node *n = malloc(sizeof *n);
  struct node *cur = l->head;
  if (!n)
    return;
  n->next = cur;
  l->n++;
  l->head = n;
}

// Two names of one element, or of one global.
void one_element(struct table *t, int i, int j) {
  struct node *n = t->slots[i];
  struct node *m = t->slots[j];
  t->slots[j] = NULL;
  t->slots[i] = NULL;
  node_free(m);
  node_free(n); // expected-error 2 {{weavec-safe:}}
}
void one_global(struct node *WEAVEC_OWNED *p) {
  struct node *n = stack;
  struct node *m = *p;
  *p = NULL;
  stack = NULL;
  node_free(m);
  node_free(n); // expected-error {{'n' is given up while 'stack' still owns its block [weavec-safe:owner-moved]}}
}
void called_global(void);
void between(void) {
  struct node *n = stack;
  called_global();
  stack = NULL;
  node_free(n); // expected-error {{'n' is given up while 'stack' still owns its block [weavec-safe:owner-moved]}}
}

// A call changes a list whose address it is given, and another name of it is
// the same list.
void call_between(void) {
  struct list l = {0};
  push(&l, 1);
  struct node *n = l.head;
  push(&l, 2);
  l.head = NULL; // expected-error {{'l.head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  node_free(n); // expected-error 1+ {{weavec-safe:}}
}
void two_names(void) {
  struct list l = {0};
  push(&l, 1);
  struct list *p = &l;
  struct node *n = l.head;
  struct node *m = p->head;
  p->head = NULL;
  l.head = NULL;
  node_free(m);
  node_free(n); // expected-error 1+ {{weavec-safe:}}
}

void leaves_one(struct list *l, int v) {
  struct node *WEAVEC_OWNED n = malloc(sizeof *n);
  struct node *prev = NULL, *cur = l->head;
  while (cur && cur->v < v) {
    prev = cur;
    cur = cur->next;
  }
  if (!n)
    return;
  n->next = cur; // expected-error {{weavec-safe:owner}}
  if (prev)
    prev->next = n;
  else
    node_free(n);
} // expected-error {{'cur' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
#endif

static void list_free(struct list *WEAVEC_DROPS l) {
  while (l->head) {
    struct node *n = l->head;
    l->head = n->next;
    free(n);
  }
}

static int lists(struct list *l) {
  for (int v = 1; v < 9; v++)
    if (add_sorted(l, (v * 5) % 9))
      return 1;
  int last = 0;
  for (struct node *n = l->head; n; n = n->next) {
    if (n->v <= last)
      return 2;
    last = n->v;
  }
  if (!del(l, 1) || !del(l, 5) || !del(l, 8) || del(l, 9) ||
      !del_by_link(l, 3) || !del_by_link(l, 2) || del_by_link(l, 2))
    return 3;
  int sum = pop(l);
  sum += 10 * pop_by_name(l);
  return sum == 64 && l->head && l->head->v == 7 && !l->head->next ? 0 : 4;
}

static int tables(struct table *t) {
  for (int v = 0; v < 12; v++) {
    struct node *WEAVEC_OWNED n = malloc(sizeof *n);
    if (!n)
      return 5;
    n->v = v;
    n->next = t->slots[v % 4];
    t->slots[v % 4] = n;
  }
  int gone = 0;
  for (int v = 11; v >= 0; v--)
    gone += del_in_loop(t, (v * 7) % 12);
  for (int i = 0; i < 4; i++)
    if (t->slots[i])
      return 6;
  return gone == 12 ? 0 : 7;
}

int main(void) {
  struct list l = {0};
  int bad = lists(&l);
  struct node *WEAVEC_OWNED rest = detach(&l);
  bad = bad ? bad : l.head ? 8 : 0;
  struct list left = {.head = rest};
  list_free(&left);
  list_free(&l);
  if (!push_global(3) || !push_global(4) || pop_global() != 4 || !stack)
    return 10;
  table[3] = stack;
  stack = NULL;
  if (del_global(7) || !del_global(3) || pop_global() != -1)
    return 11;
  struct table t = {.slots = calloc(4, sizeof *t.slots), .size = 4};
  if (!t.slots)
    return 9;
  bad = bad ? bad : tables(&t);
  for (int i = 0; i < 4; i++) {
    struct list slot = {.head = t.slots[i]};
    t.slots[i] = NULL;
    list_free(&slot);
  }
  free(t.slots);
  return bad;
}
