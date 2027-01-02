// Amendment 281 of RFC 0043: the deletion from a search tree with parent
// pointers as the textbooks write it. The node is searched for first, the
// walks up from where the tree changed go on after the node was freed, and 'y
// = z' may stand before all of it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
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
void f1(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z || (z->left && z->right))
    return;
  put(t, z, z->left ? z->left : z->right);
  free(z);
}
void f2(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else
    return;
  free(z);
}
void f3(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else {
    struct n *y = min(z->right);
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
}
void f4(struct t *t, int k) {
  struct n *z = t->root;
  while (z && z->k != k)
    z = k < z->k ? z->left : z->right;
  if (!z)
    return;
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else {
    struct n *y = min(z->right);
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
}
void f5(struct t *t, struct n *z) {
  struct n *x, *p;
  if (!z->left) {
    x = z->right;
    p = z->up;
    put(t, z, z->right);
  } else if (!z->right) {
    x = z->left;
    p = z->up;
    put(t, z, z->left);
  } else
    return;
  free(z);
  if (x)
    x->k = 1;
  if (p)
    p->k = 2;
}
void f6(struct t *t, struct n *z) {
  struct n *x, *p;
  if (!z->left) {
    x = z->right;
    p = z->up;
    put(t, z, z->right);
  } else if (!z->right) {
    x = z->left;
    p = z->up;
    put(t, z, z->left);
  } else {
    struct n *y = min(z->right);
    x = y->right;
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
  }
  free(z);
  if (x)
    x->k = 1;
  if (p)
    p->k = 2;
}
void f7(struct t *t, struct n *z) {
  struct n *p = z->up;
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else {
    struct n *y = min(z->right);
    p = y->up == z ? y : y->up;
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  for (; p; p = p->up)
    p->k++;
  free(z);
}
void f8(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z, *x, *p;
  if (!z->left) {
    x = z->right;
    p = z->up;
    put(t, z, z->right);
  } else if (!z->right) {
    x = z->left;
    p = z->up;
    put(t, z, z->left);
  } else {
    y = min(z->right);
    x = y->right;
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
  }
  free(z);
  if (x)
    x->k = 1;
  if (p)
    p->k = 2;
}
void g1(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z || !z->right)
    return;
  struct n *y = min(z->right);
  put(t, y, y->right);
  z->k = 1;
  y->right = NULL;
  if (y->left)
    abort();
  free(y);
}
void g2(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z || !z->right)
    return;
  struct n *y = min(z->right);
  if (y->up != z) {
    put(t, y, y->right);
    z->k = 1;
    y->right = NULL;
    if (y->left)
      abort();
    free(y);
  }
}
void g3(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z || !z->right)
    return;
  struct n *y = min(z->right);
  put(t, y, y->right);
  y->right = z->right;
  y->right->up = y;
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
}
void g4(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z || !z->right || !z->left)
    return;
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
}
void q1(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z, *p;
  if (!z->left) {
    p = z->up;
    put(t, z, z->right);
  } else {
    y = min(z->right);
    if (y->up == z)
      p = y;
    else
      p = 0;
    return;
  }
  free(z);
  if (p)
    p->k = 2;
}
void q2(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z, *x;
  if (!z->left) {
    x = z->right;
    put(t, z, z->right);
  } else {
    y = min(z->right);
    x = y->right;
    return;
  }
  free(z);
  if (x)
    x->k = 2;
}
void q3(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z;
  if (!z->left) {
    put(t, z, z->right);
  } else if (!z->right) {
    put(t, z, z->left);
  } else {
    y = min(z->right);
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
}
void q4(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z, *p;
  if (!z->left) {
    p = z->up;
    put(t, z, z->right);
  } else if (!z->right) {
    p = z->up;
    put(t, z, z->left);
  } else {
    y = min(z->right);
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
  }
  free(z);
  if (p)
    p->k = 2;
}
void q5(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z, *x;
  if (!z->left) {
    x = z->right;
    put(t, z, z->right);
  } else if (!z->right) {
    x = z->left;
    put(t, z, z->left);
  } else {
    y = min(z->right);
    x = y->right;
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
  if (x)
    x->k = 2;
}
void k1(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z;
  if (!z->left) {
    put(t, z, z->right);
  } else
    return;
  free(z);
}
void k2(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z)
    return;
  struct n *y = z;
  int was = y->k;
  if (!z->left) {
    put(t, z, z->right);
  } else
    return;
  free(z);
  if (was)
    t->count--;
}
void k3(struct t *t, int k) {
  struct n *z = find(t, k);
  if (!z || !z->left || !z->right)
    return;
  struct n *y = z;
  int was = y->k;
  y = min(z->right);
  was = y->k;
  if (y->up != z) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
  if (was)
    t->count--;
}
void k4(struct t *t, struct n *z) {
  if (!z->left || !z->right)
    return;
  struct n *y = z;
  int was = y->k;
  y = min(z->right);
  was = y->k;
  if (y->up != z) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
  if (was)
    t->count--;
}
void k5(struct t *t, struct n *z) {
  if (!z->left || !z->right)
    return;
  struct n *y;
  y = min(z->right);
  if (y->up != z) {
    put(t, y, y->right);
    y->right = z->right;
    y->right->up = y;
  }
  put(t, z, y);
  y->left = z->left;
  y->left->up = y;
  free(z);
}
void k6(struct t *t, struct n *z) {
  struct n *y = z;
  if (!z->left)
    put(t, z, z->right);
  else if (!z->right)
    put(t, z, z->left);
  else {
    y = min(z->right);
    if (y->up != z) {
      put(t, y, y->right);
      y->right = z->right;
      y->right->up = y;
    }
    put(t, z, y);
    y->left = z->left;
    y->left->up = y;
  }
  free(z);
}
