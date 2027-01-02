// Amendment 281 of RFC 0043: what is wrong in such a deletion stays an error:
// a child that was not moved, the node or what it owned used after it was
// freed, by any of its names.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct n {
  int k;
  struct n *WEAVEC_OWNED left, *WEAVEC_OWNED right;
  struct n *up;
};
struct t {
  struct n *WEAVEC_OWNED root;
};
static void put(struct t *t, struct n *u, struct n *WEAVEC_OWNED v) {
  if (!u->up)
    t->root = v;
  else if (u == u->up->left)
    u->up->left = v;
  else
    u->up->right = v;
  if (v)
    v->up = u->up;
}
static struct n *min(struct n *x) {
  while (x->left)
    x = x->left;
  return x;
}
void a1(struct t *t, struct n *z) {
  struct n *y = min(z->right);
  if (y->up != z) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
  put(t, z, y);
// expected-error@+1 {{'z->left' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
}
void a2(struct t *t, struct n *z) {
  struct n *y = min(z->right);
  if (y->up == z) {
// expected-error@+1 {{'y->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    put(t, y, y->right);
  }
// expected-error@+1 {{'y' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
}
void a3(struct t *t, struct n *z) {
  struct n *y = min(z->right);
  if (y->up != z) {
// expected-error@+1 {{'y->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    put(t, y, y->right);
  }
// expected-error@+1 {{'y' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
}
void a4(struct t *t, struct n *z) {
  struct n *y = min(z->right);
// expected-error@+1 {{argument 3 of 'put' is an owner and 'y' is a borrow, not an owner [weavec-safe:owner-source]}}
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
}
int a5(struct t *t, struct n *z) {
  struct n *y = min(z->right);
  if (y->up != z) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
// expected-error@+1 {{'z' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  return z->k;
}
void a6(struct t *t, struct n *z) {
  struct n *y = min(z->right);
  if (y->up == z) {
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
    free(z);
  }
}
void a7(struct t *t, struct n *z) {
  struct n *y = min(z->right);
  if (y->up != z) {
// expected-error@+1 {{'y' is given up and only borrows 'min(z->right)' [weavec-safe:owner-source]}}
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
    free(z);
  }
}
void a8(struct t *t, struct n *z) {
  struct n *y = min(z->right);
  if (y->up == z)
// expected-error@+1 {{'y->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    z->right = y->right;
// expected-error@+2 {{'y' points into what 'z->right' owned before it was replaced [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'y' is given up and only borrows 'min(z->right)' [weavec-safe:owner-source]}}
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
// expected-error@+1 {{'z->right' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
}
static struct n *find(const struct t *t, int k) {
  struct n *n = t->root;
  while (n && n->k != k)
    n = k < n->k ? n->left : n->right;
  return n;
}
void m1(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z;
  if (!z->left) {
// expected-error@+1 {{'z->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    put(t, z, z->right);
  } else
    return;
// expected-error@+1 {{'y->right' may be 'z->right', which was moved to 'put' [weavec-safe:owner-moved]}}
  if (y->right)
    y->right->k = 1;
  free(z);
}
void m2(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z;
  if (!z->left) {
    put(t, z, z->right);
  } else
    return;
  free(z);
// expected-error@+1 {{'y' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  y->k = 1;
}
void m3(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z, *q = y;
  if (!z->left) {
// expected-error@+1 {{'z->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    put(t, z, z->right);
  } else
    return;
// expected-error@+2 {{'q->right' may be 'z->right', which was moved to 'put' [weavec-safe:owner-moved]}}
// expected-error@+1 {{'q->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(q->right);
  free(z);
}
void m4(struct t *t, struct n *z) {
  struct n *x;
  if (!z->left) {
    x = z->right;
    put(t, z, z->right);
  } else
    return;
  x = z;
  free(z);
  if (x)
// expected-error@+1 {{'x' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    x->k = 1;
}
void m5(struct t *t, struct n *z) {
  struct n *x;
  if (!z->left) {
    x = z->right;
    put(t, z, z->right);
  } else
    return;
  free(z);
  struct n *r = t->root;
  t->root = NULL;
  if (r) {
    if (r->left || r->right)
      abort();
  }
  free(r);
  if (x)
// expected-error@+1 {{'x' points into what 'r' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    x->k = 1;
}
void m6(struct t *t, struct n *z) {
  if (!z->left || !z->right)
    return;
  struct n *y = min(z->right), *p;
  if (y->up == z)
    p = y;
  else {
    p = y->up;
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  p = z;
  free(z);
// expected-error@+1 {{'p' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  p->k = 2;
}
void m7(struct t *t, struct n *z) {
  if (!z->left || !z->right)
    return;
  struct n *y = min(z->left);
  if (y->up != z) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
// expected-error@+1 {{'y' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
// expected-error@+1 {{'z->right' may still own its block when 'z' is released [weavec-safe:owner-leak]}}
  free(z);
}
void r1(struct t *t, int k) {
  struct n *z = find(t, k), *q;
  if (!z)
    return;
  struct n *y = z;
  if (k)
    y = min(z);
  q = y;
  if (!z->left) {
// expected-error@+1 {{'z->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    put(t, z, z->right);
  } else
    return;
// expected-error@+1 {{'q' points into what 'z->right' owned before it was moved to 'put' [weavec-safe:stale-borrow]}}
  if (q->right)
    q->right->k = 1;
  free(z);
}
void r2(struct t *t, int k) {
  struct n *z = find(t, k), *q = 0;
  if (!z)
    return;
  struct n *y = 0;
  for (int i = 0; i < 2; i++) {
    if (y)
      q = y;
    y = z;
  }
  if (!z->left) {
// expected-error@+1 {{'z->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    put(t, z, z->right);
  } else
    return;
// expected-error@+1 {{'q' points into what 'z->right' owned before it was moved to 'put' [weavec-safe:stale-borrow]}}
  if (q && q->right)
    q->right->k = 1;
  free(z);
}
void r3(struct t *t, int k) {
  struct n *z = find(t, k), *q = 0;
  if (!z)
    return;
  struct n *y = z;
  switch (k) {
  case 1:
    y = min(z);
    break;
  case 2:
    q = y;
    break;
  }
  if (!z->left) {
// expected-error@+1 {{'z->right' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    put(t, z, z->right);
  } else
    return;
// expected-error@+1 {{'q->right' may be 'z->right', which was moved to 'put' [weavec-safe:owner-moved]}}
  if (q && q->right)
    q->right->k = 1;
  free(z);
}
void r4(struct t *t, int k, struct n **out) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z;
  if (!z->left) {
    put(t, z, z->right);
  } else
    return;
  free(z);
  if (y)
// expected-error@+1 {{'y' points into what 'z' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    y->k = 1;
}
void s1(struct t *t, struct t *u, int k) {
  struct n *z = find(t, k), *x;
  if (!z || u->root)
    return;
  x = z->right;
  struct n *y = min(z);
  u->root = z->right;
  z->right = NULL;
  if (x)
    x->k = 1;
}
void s2(struct t *t, struct t *u, int k) {
  struct n *z = find(t, k), *x;
  if (!z || !u->root || u->root->right)
    return;
  x = z->right;
  u->root->right = z->right;
  z->right = NULL;
  if (x)
    x->k = 1;
}
void drop(struct n *WEAVEC_OWNED n) {
  if (!n)
    return;
  drop(n->left);
  drop(n->right);
  free(n);
}
void s3(struct t *t, struct t *u, int k) {
  struct n *z = find(t, k), *x;
  if (!z || !u->root || u->root->right)
    return;
  x = z->right;
  u->root->right = z->right;
  z->right = NULL;
  drop(u->root);
  u->root = NULL;
  if (x)
// expected-error@+1 {{'x' points into what 'u->root' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
    x->k = 1;
}
void s4(struct t *t, struct t *u, int k) {
  struct n *z = find(t, k), *x;
  if (!z || !u->root)
    return;
  x = u->root->right;
  struct n *old = u->root->right;
  u->root->right = z->right;
  z->right = NULL;
  drop(old);
  if (x)
// expected-error@+1 {{'x' points into what 'old' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
    x->k = 1;
}
void s5(struct t *t, struct t *u, int k) {
  struct n *z = find(t, k), *x;
  if (!z || !u->root || u->root->right)
    return;
  x = z->right;
  u->root->right = z->right;
  z->right = NULL;
  drop(t->root);
  t->root = NULL;
  if (x)
// expected-error@+1 {{'x' points into what 't->root' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
    x->k = 1;
}
void s6(struct t *t, struct t *u, int k) {
  struct n *z = find(t, k), *x;
  if (!z || !u->root || u->root->right)
    return;
  x = z->right;
  if (x)
    x = x->left;
  u->root->right = z->right;
  z->right = NULL;
  struct n *w = u->root->right;
  u->root->right = NULL;
  drop(w);
  if (x)
// expected-error@+1 {{'x' points into what 'w' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
    x->k = 1;
}
