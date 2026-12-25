// RFC 0043 amendment 38: a local that is read from an owner's place, and that
// the function releases or gives away, is an owner: nothing is written on it.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// RUN: %weavec_cc -O2 -fweavec-safe -DRUN %s -o %t && %t
// expected-note@* 0+ {{}}
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
};
struct list {
  struct node *WEAVEC_OWNED head;
};
struct table {
  struct node *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(size) slots;
  int size;
};

int push(struct list *l, const char *name) {
  struct node *n = malloc(sizeof *n);
  if (!n)
    return 0;
  n->name = strdup(name);
  n->next = l->head;
  l->head = n;
  return 1;
}

void clear_while(struct list *l) {
  struct node *n = l->head;
  while (n) {
    struct node *next = n->next;
    free(n->name);
    free(n);
    n = next;
  }
  l->head = NULL;
}

void clear_for(struct list *l) {
  struct node *n, *next;
  for (n = l->head; n != NULL; n = next) {
    next = n->next;
    free(n->name);
    free(n);
  }
  l->head = NULL;
}

// The list is whole at each step.
void clear_steps(struct list *l) {
  struct node *n, *next;
  for (n = l->head; n != NULL; n = next) {
    next = n->next;
    l->head = next;
    free(n->name);
    free(n);
  }
}

void clear_test(struct list *l) {
  struct node *n;
  while ((n = l->head) != NULL) {
    l->head = n->next;
    free(n->name);
    free(n);
  }
}

void table_free(struct table *WEAVEC_DROPS t) {
  for (int i = 0; i < t->size; i++) {
    for (struct node *e = t->slots[i], *next; e; e = next) {
      next = e->next;
      free(e->name);
      free(e);
    }
  }
  free(t->slots);
  t->slots = NULL;
}

void table_free_while(struct table *WEAVEC_DROPS t) {
  for (int i = 0; i < t->size; i++) {
    struct node *e = t->slots[i];
    while (e) {
      struct node *next = e->next;
      free(e->name);
      free(e);
      e = next;
    }
  }
  free(t->slots);
  t->slots = NULL;
}

// It gave its block to the list, and has it back.
int push_named(struct list *l, const char *name) {
  struct node *n = malloc(sizeof *n);
  if (!n)
    return 0;
  n->next = l->head;
  l->head = n;
  n->name = strdup(name);
  if (!n->name) {
    l->head = n->next;
    free(n);
    return 0;
  }
  return 1;
}

char *WEAVEC_OWNED steal(struct node *n) {
  char *s = n->name;
  n->name = NULL;
  return s;
}

// The removal of a tree's node: its only child takes its place. (The store to
// `t->right` above is of another path.)
struct tree {
  int key;
  struct tree *WEAVEC_OWNED left, *WEAVEC_OWNED right;
};
struct tree *WEAVEC_OWNED tree_remove(struct tree *WEAVEC_OWNED t, int key) {
  if (!t)
    return NULL;
  if (key < t->key)
    t->left = tree_remove(t->left, key);
  else if (key > t->key)
    t->right = tree_remove(t->right, key);
  else {
    if (!t->left) {
      struct tree *r = t->right;
      free(t);
      return r;
    }
    if (!t->right) {
      struct tree *l = t->left;
      free(t);
      return l;
    }
    struct tree *m = t->right;
    while (m->left)
      m = m->left;
    t->key = m->key;
    t->right = tree_remove(t->right, m->key);
  }
  return t;
}

// The first element of a heap, whose place the last one takes. (With one
// element, both are `a[0]`, which is null then.)
struct heap {
  struct node *WEAVEC_OWNED a[8];
  int n;
};
struct node *WEAVEC_OWNED heap_pop(struct heap *h) {
  if (h->n == 0)
    return NULL;
  struct node *top = h->a[0];
  h->a[0] = h->a[--h->n];
  h->a[h->n] = NULL;
  for (int i = 0; i + 1 < h->n; i++) {
    struct node *t = h->a[i];
    h->a[i] = h->a[i + 1];
    h->a[i + 1] = t;
  }
  return top;
}

// The root goes out and the last element, which may be the root, takes its
// place.
struct node *WEAVEC_OWNED heap_replace(struct heap *h) {
  if (h->n == 0)
    return NULL;
  struct node *root = h->a[0];
  struct node *last = h->a[h->n - 1];
  h->a[0] = last;
  h->a[h->n - 1] = NULL;
  if (root->next || last->next)
    abort();
  h->n--;
  return root;
}

#ifndef RUN
void node_free(struct node *WEAVEC_OWNED n);
// Released, the root may have been the last.
int heap_drop(struct heap *h) {
  struct node *root = h->a[0];
  struct node *last = h->a[h->n - 1];
  h->a[0] = last;
  h->a[h->n - 1] = NULL;
  node_free(root);
  return last->next != NULL; // expected-error {{weavec-safe:stale-borrow}}
}
// Both taken: one element would be released twice.
void heap_both(struct heap *h, struct node *WEAVEC_OWNED x) {
  struct node *root = h->a[0];
  struct node *last = h->a[h->n - 1];
  h->a[0] = x;
  h->a[h->n - 1] = NULL;
  node_free(root);
  node_free(last); // expected-error 1+ {{weavec-safe:}}
}
// A local is lent the block on one path only: on the other the place is full.
void lent_on_one(struct list *l, struct node *WEAVEC_OWNED x, int c) {
  struct node *n = l->head;
  if (c)
    n = NULL;
  l->head = x; // expected-error {{'l->head' is assigned over while it may still own its block}}
  free(n); // expected-error 0+ {{weavec-safe:}}
}
void null_on_one(struct list *l, struct node *WEAVEC_OWNED x) {
  struct node *n = l->head;
  if (n)
    n = NULL;
  if (!n)
    l->head = x; // expected-error {{'l->head' is assigned over while it may still own its block}}
  else
    node_free(x);
}
// A borrow of an element lives on while the elements beside it move.
int beside(struct heap *h, int i) {
  struct node *kept = h->a[i];
  for (int j = h->n; j > i + 1; j--)
    h->a[j] = h->a[j - 1];
  h->a[i + 1] = NULL;
  int used = kept->next != NULL;
  struct node *gone = h->a[i];
  h->a[i] = NULL;
  node_free(gone);
  return used + (kept->next != NULL); // expected-error {{'kept' points into what}}
}
struct node *WEAVEC_OWNED heap_pop_kept(struct heap *h) {
  struct node *top = h->a[0];
  h->a[0] = h->a[--h->n]; // expected-error {{'h->a[--h->n]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  return top; // expected-error 1+ {{weavec-safe:}}
}
void use(const struct node *n);
void node_free(struct node *WEAVEC_OWNED n);

void not_cleared(struct list *l) {
  struct node *n = l->head;
  while (n) {
    struct node *next = n->next;
    n->next = NULL;
    node_free(n);
    n = next;
  }
} // expected-error {{'l->head' is left moved when 'not_cleared' returns [weavec-safe:owner-moved]}}

// Read after its node was released.
void next_after(struct list *l) {
  struct node *n = l->head;
  l->head = NULL;
  while (n) { // expected-error 0+ {{'n' is used after it may have been moved}}
    struct node *next;
    free(n->name);
    free(n); // expected-error {{'n->next' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
    next = n->next; // expected-error {{'n' is used after it was released by 'free' [weavec-safe:owner-moved]}}
    n = next;
  }
}

void read_again(struct table *WEAVEC_DROPS t) {
  for (int i = 0; i < t->size; i++) {
    struct node *e = t->slots[i]; // expected-error {{'t->slots[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    if (e)
      use(t->slots[0]);
    node_free(e);
  }
  free(t->slots);
  t->slots = NULL;
}

void left_early(struct table *WEAVEC_DROPS t) {
  for (int i = 0; i < t->size; i++) {
    struct node *e = t->slots[i]; // expected-error {{'t->slots[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    node_free(e);
    if (i == 3)
      return; // expected-error 0+ {{weavec-safe:}}
  }
  free(t->slots);
  t->slots = NULL;
}

void array_kept(struct table *t) {
  for (int i = 0; i < t->size; i++) {
    struct node *e = t->slots[i]; // expected-error {{'t->slots[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    node_free(e);
  }
}

void one_slot(struct table *WEAVEC_DROPS t, int k) {
  for (int i = 0; i < t->size; i++) {
    struct node *e = t->slots[k]; // expected-error {{'t->slots[k]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    node_free(e);
  }
  free(t->slots);
  t->slots = NULL;
}

// What was moved out from below goes with the block.
void hole(struct list *l) {
  struct node *n = l->head;
  if (!n)
    return;
  struct node *next = n->next;
  l->head = NULL;
  node_free(n); // expected-error {{while 'n->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  node_free(next);
}
#endif

static void slots_free(struct table *WEAVEC_DROPS t, int k) {
  if (k)
    table_free(t);
  else
    table_free_while(t);
}

int main(void) {
  void (*const clear[])(struct list *) = {clear_while, clear_for, clear_steps,
                                          clear_test};
  for (int i = 0; i < 4; i++) {
    struct list l = {0};
    int ok = push(&l, "a") && push(&l, "b") && push_named(&l, "c");
    char *s = l.head ? steal(l.head) : NULL;
    ok = ok && s && strcmp(s, "c") == 0;
    free(s);
    clear[i](&l);
    if (!ok || l.head)
      abort();
  }
  struct tree *t = NULL;
  for (int i = 0; i < 5; i++) {
    struct tree *n = calloc(1, sizeof *n);
    if (!n)
      abort();
    n->key = i;
    n->left = t;
    t = n;
  }
  for (int i = 0; i < 5; i++)
    t = tree_remove(t, i);
  if (t)
    abort();
  struct heap h = {0};
  for (int i = 0; i < 3; i++) {
    struct list l = {0};
    if (!push(&l, "h"))
      abort();
    h.a[h.n++] = l.head;
    l.head = NULL;
  }
  int popped = 0;
  for (struct node *n; (n = heap_pop(&h)) != NULL; popped++) {
    free(n->name);
    if (n->next)
      abort();
    free(n);
  }
  if (popped != 3)
    return 4;
  for (int k = 0; k < 2; k++) {
    struct table t = {.slots = calloc(3, sizeof *t.slots), .size = 3};
    if (!t.slots)
      return 2;
    int ok = 1;
    for (int i = 0; i < 9; i++) {
      struct list l = {.head = t.slots[i % 3]};
      t.slots[i % 3] = NULL;
      ok = ok && push(&l, "x");
      t.slots[i % 3] = l.head;
      l.head = NULL;
    }
    slots_free(&t, k);
    if (!ok)
      return 3;
  }
  return 0;
}
