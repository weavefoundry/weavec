// Amendment 46 of RFC 0041: what a local was given since it was a copy of a
// parameter is what is stored; on each path that leads there.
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
  int count;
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
static struct n *find(const struct t *t, int k) {
  struct n *n = t->root;
  while (n && n->k != k)
    n = k < n->k ? n->left : n->right;
  return n;
}
static struct n *keep;
struct box {
  struct n *at;
};
void u1(struct box *b, struct n *z, struct n *w) {
  struct n *y = z;
// expected-error@+1 {{'z' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  b->at = y;
}
void u2(struct box *b, struct n *z, int k) {
  struct n *y = z;
  if (k)
    y = z->right;
// expected-error@+1 {{'z' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  b->at = y;
}
void u3(struct box *b, struct n *z, int k) {
  struct n *y = z->right;
  for (int i = 0; i < k; i++) {
// expected-error@+1 {{'z' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
    b->at = y;
    y = z;
  }
}
void u4(struct box *b, struct n *z, int k) {
  struct n *y = z;
  switch (k) {
  case 1:
    y = z->left;
    break;
  default:
// expected-error@+1 {{'z' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
    b->at = y;
  }
}
void u5(struct box *b, struct n *z, int k) {
  struct n *y = z;
  y = z->right;
  b->at = y;
}
void u6(struct box *b, struct n *z, int k) {
  struct n *y = z;
  if (k) {
    y = z->right;
    b->at = y;
  } else if (z->left) {
    y = z->left;
    b->at = y;
  } else
    return;
  b->at = y;
}
void u7(struct box *b, struct n *z, int k) {
  struct n *y = z;
again:
// expected-error@+1 {{'z' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  b->at = y;
  y = z->right;
  if (k--)
    goto again;
}
void u8(struct box *b, struct n *z, int k) {
  struct n *y = z->right;
  k && (y = z);
// expected-error@+1 {{'z' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  b->at = y;
}
void u9(struct box *b, struct n *z, int k) {
  struct n *y = z->right, *q = z;
  y = q;
  q = z->left;
// expected-error@+1 {{'z' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  b->at = y;
}
void u10(struct box *b, struct n *z, int k) {
  struct n *y = z;
  while (k--) {
    if (k == 3) {
      y = z->left;
      break;
    }
  }
// expected-error@+1 {{'z' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  b->at = y;
}
