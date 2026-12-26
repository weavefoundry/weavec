// What a walk that keeps the parent knows of the place it began at, a rotation
// of nodes with links to their parent, and what a caller keeps after a function
// that moves blocks and releases none (RFC 0043 amendments 133 to 135).
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// expected-note@* 0+ {{}}
#include <stdlib.h>
#include <weavec.h>

struct n {
  struct n *WEAVEC_OWNED left;
  struct n *WEAVEC_OWNED right;
  struct n *up;
  int k;
};
struct t {
  struct n *WEAVEC_OWNED root;
};
static struct t g;
void look(const struct t *t);
void bad1(struct t *t, struct n *WEAVEC_OWNED z) {
  struct n *prev = NULL, *at = t->root;
  while (at) {
    if (at->k)
      prev = at;
    at = z->k < at->k ? at->left : at->right;
  }
  if (!prev)
    // expected-error@+1 {{'t->root' is assigned over while it may still own its block}}
    t->root = z;
  else if (z->k < prev->k)
    prev->left = z;
  else
    prev->right = z;
}

void bad2(struct t *t, struct n *WEAVEC_OWNED z) {
  struct n *prev = NULL, *at = t->root;
  while (at) {
    if (at->k == 3)
      break;
    prev = at;
    at = z->k < at->k ? at->left : at->right;
  }
  if (!prev)
    // expected-error@+1 {{'t->root' is assigned over while it may still own its block}}
    t->root = z;
  else if (z->k < prev->k)
    prev->left = z;
  else
    prev->right = z;
}

void rotate_bad1(struct t *t, struct n *x) {
  struct n *y = x->right;
  if (!y)
    return;
  x->right = y->left;
  y->up = x->up;
  if (!x->up)
    // expected-error@+1 {{'y' is moved into 't->root' while 'y->left' was moved out of it and not assigned}}
    t->root = y;
  else if (x == x->up->left)
    // expected-error@+1 {{'y' is moved into 'x->up->left' while 'y->left' was moved out of it and not assigned}}
    x->up->left = y;
  else
    // expected-error@+1 {{'y' is moved into 'x->up->right' while 'y->left' was moved out of it and not assigned}}
    x->up->right = y;
  // expected-error@+1 {{'t' is passed to 'look' while 't->root->left' was moved out of it and not assigned}}
  look(t);
  y->left = x;
  x->up = y;
  // expected-error@+1 {{'t->root->left' is left moved when 'rotate_bad1' returns}}
}

void rotate_bad2(struct t *t, struct n *x) {
  struct n *y = x->right;
  if (!y)
    return;
  x->right = y->left;
  y->up = x->up;
  if (!x->up)
    // expected-error@+1 {{'y' is moved into 't->root' while 'y->left' was moved out of it and not assigned}}
    t->root = y;
  else if (x == x->up->left)
    // expected-error@+1 {{'y' is moved into 'x->up->left' while 'y->left' was moved out of it and not assigned}}
    x->up->left = y;
  else
    // expected-error@+1 {{'y' is moved into 'x->up->right' while 'y->left' was moved out of it and not assigned}}
    x->up->right = y;
  x->up = y;
  // expected-error@+2 {{'t->root->left' is left moved when 'rotate_bad2' returns}}
  // expected-error@+1 {{returning while 'x' may still own its block}}
}

void rotate_bad3(struct t *t, struct n *x, int c) {
  struct n *y = x->right;
  if (!y)
    return;
  x->right = y->left;
  y->up = x->up;
  if (!x->up)
    // expected-error@+1 {{'y' is moved into 't->root' while 'y->left' was moved out of it and not assigned}}
    t->root = y;
  else if (x == x->up->left)
    // expected-error@+1 {{'y' is moved into 'x->up->left' while 'y->left' was moved out of it and not assigned}}
    x->up->left = y;
  else
    // expected-error@+1 {{'y' is moved into 'x->up->right' while 'y->left' was moved out of it and not assigned}}
    x->up->right = y;
  if (c)
    y->left = x;
  // expected-error@+1 {{'x' is used after it may have been moved into 'y->left'}}
  x->up = y;
  // expected-error@+1 {{'t->root->left' is left moved when 'rotate_bad3' returns}}
}

void rotate_bad4(struct t *t, struct n *x) {
  struct n *y = x->right;
  if (!y)
    return;
  x->right = y->left;
  y->up = x->up;
  if (!x->up)
    // expected-error@+1 {{'y' is moved into 't->root' while 'y->left' was moved out of it and not assigned}}
    t->root = y;
  else if (x == x->up->left)
    // expected-error@+1 {{'y' is moved into 'x->up->left' while 'y->left' was moved out of it and not assigned}}
    x->up->left = y;
  else
    // expected-error@+1 {{'y' is moved into 'x->up->right' while 'y->left' was moved out of it and not assigned}}
    x->up->right = y;
  y->right = x;
  x->up = y;
  // expected-error@+1 {{'t->root->left' is left moved when 'rotate_bad4' returns}}
}

void rotate_bad5(struct t *t, struct n *x, int c) {
  struct n *y = x->right;
  if (!y)
    return;
  if (c)
    x->right = y->left;
  else
    x->right = NULL;
  y->up = x->up;
  if (!x->up)
    t->root = y;
  else if (x == x->up->left)
    x->up->left = y;
  else
    x->up->right = y;
  // expected-error@+1 {{'y->left' is assigned over while it may still own its block}}
  y->left = x;
  x->up = y;
}

static void reverse(struct t *l) {
  struct n *WEAVEC_OWNED r = NULL;
  while (l->root) {
    struct n *n = l->root;
    l->root = n->right;
    n->right = r;
    r = n;
  }
  l->root = r;
}

static void clear(struct t *l) {
  while (l->root) {
    struct n *n = l->root;
    l->root = n->right;
    // expected-error@+1 {{'n->left' may still own its block when 'n' is released}}
    free(n);
  }
}

static void give(struct t *a, struct t *b) {
  clear(b);
  b->root = a->root;
  a->root = NULL;
}

static void swap(struct t *a, struct t *b) {
  struct n *t = b->root;
  b->root = a->root;
  a->root = t;
}

static void hide(struct t *a) {
  struct n *t = g.root;
  g.root = a->root;
  a->root = t;
}

static struct n *WEAVEC_OWNED pop(struct t *a) {
  struct n *t = a->root;
  if (!t)
    return NULL;
  a->root = t->right;
  t->right = NULL;
  return t;
}

int moved_bad1(struct t *l) {
  struct n *n = l->root;
  if (!n)
    return 0;
  reverse(l);
  clear(l);
  // expected-error@+1 {{'n' was taken from 'l' before the call to 'clear', which may release or replace what 'l' owns}}
  return n->k;
}

int moved_bad2(struct t *l, struct t *m) {
  struct n *n = l->root;
  if (!n)
    return 0;
  swap(l, m);
  clear(m);
  // expected-error@+1 {{'n' was taken from 'm' before the call to 'clear', which may release or replace what 'm' owns}}
  return n->k;
}

int moved_bad3(struct t *l, struct t *m) {
  struct n *n = l->root;
  if (!n)
    return 0;
  swap(l, m);
  clear(l);
  // expected-error@+1 {{'n' was taken from 'l' before the call to 'clear', which may release or replace what 'l' owns}}
  return n->k;
}

int moved_bad4(struct t *l) {
  struct n *n = l->root;
  if (!n)
    return 0;
  hide(l);
  clear(&g);
  // expected-error@+1 {{'n' was taken from 'l' before the call to 'hide', which may release or replace what 'l' owns}}
  return n->k;
}

int moved_bad5(struct t *l) {
  struct n *n = l->root;
  if (!n)
    return 0;
  struct n *p = pop(l);
  // expected-error@+1 {{'p->left' may still own its block when 'p' is released}}
  free(p);
  // expected-error@+1 {{'n' was taken from 'l' before the call to 'pop', which may release or replace what 'l' owns}}
  return n->k;
}

int moved_bad6(struct t *l, struct t *m) {
  struct n *n = m->root;
  if (!n)
    return 0;
  give(l, m);
  // expected-error@+1 {{'n' was taken from 'm' before the call to 'give', which may release or replace what 'm' owns}}
  return n->k;
}

int moved_bad7(struct t *l) {
  struct t m = {0};
  struct n *n = l->root;
  if (!n)
    return 0;
  swap(l, &m);
  clear(&m);
  // expected-error@+1 {{'n' was taken from 'm' before the call to 'clear', which may release or replace what 'm' owns}}
  return n->k;
}

// All of these are fine.
void append(struct t *t, struct n *WEAVEC_OWNED z) {
  struct n *prev = NULL, *at = t->root;
  z->right = NULL;
  while (at) {
    prev = at;
    at = at->right;
  }
  if (!prev)
    t->root = z;
  else
    prev->right = z;
}

void bst1(struct t *t, struct n *WEAVEC_OWNED z) {
  struct n *prev = NULL, *at = t->root;
  while (at) {
    prev = at;
    if (z->k < at->k)
      at = at->left;
    else
      at = at->right;
  }
  if (!prev)
    t->root = z;
  else if (z->k < prev->k)
    prev->left = z;
  else
    prev->right = z;
}

void bst2(struct t *t, struct n *WEAVEC_OWNED z) {
  struct n *prev = NULL, *at = t->root;
  while (at) {
    prev = at;
    at = z->k < at->k ? at->left : at->right;
  }
  if (!prev)
    t->root = z;
  else if (z->k < prev->k)
    prev->left = z;
  else
    prev->right = z;
}

void bst3(struct t *t, struct n *WEAVEC_OWNED z) {
  struct n *prev = NULL;
  for (struct n *at = t->root; at; at = z->k < at->k ? at->left : at->right)
    prev = at;
  if (prev == NULL)
    t->root = z;
  else if (z->k < prev->k)
    prev->left = z;
  else
    prev->right = z;
}

void rotate(struct t *t, struct n *x) {
  struct n *y = x->right;
  if (!y)
    return;
  x->right = y->left;
  if (y->left)
    y->left->up = x;
  y->up = x->up;
  if (!x->up)
    t->root = y;
  else if (x == x->up->left)
    x->up->left = y;
  else
    x->up->right = y;
  y->left = x;
  x->up = y;
}

int moved_ok1(struct t *l) {
  struct n *n = l->root;
  if (!n)
    return 0;
  reverse(l);
  return n->k;
}

int moved_ok2(struct t *l, struct t *m) {
  struct n *n = l->root;
  if (!n)
    return 0;
  swap(l, m);
  return n->k;
}
