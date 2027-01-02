// RFC 0041 amendment 52: the comparison that says which link gave its block
// away may stand after what the block was given to.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  int key;
  struct node *parent;
  struct node *WEAVEC_OWNED first, *WEAVEC_OWNED second;
};
struct window {
  struct node *WEAVEC_OWNED root;
  struct node *focus;
};
static void node_free(struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  node_free(n->first);
  node_free(n->second);
  free(n);
}
struct node *t_a_early(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep = parent->first == n ? parent->second : parent->first;
  if (parent->first == keep)
    parent->first = NULL;
  else
    parent->second = NULL;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(parent);
  return keep;
}

struct node *t_a_late(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  if (parent->first == keep)
    parent->first = NULL;
  else
    parent->second = NULL;
  node_free(parent);
  return keep;
}

struct node *t_b_early(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep = parent->first == n ? parent->second : parent->first;
  if (parent->first == n)
    parent->second = NULL;
  else
    parent->first = NULL;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(parent);
  return keep;
}

struct node *t_b_late(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  if (parent->first == n)
    parent->second = NULL;
  else
    parent->first = NULL;
  node_free(parent);
  return keep;
}

struct node *t_c_early(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep = parent->first == n ? parent->second : parent->first;
  if (keep == parent->second)
    parent->second = NULL;
  else
    parent->first = NULL;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(parent);
  return keep;
}

struct node *t_c_late(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  if (keep == parent->second)
    parent->second = NULL;
  else
    parent->first = NULL;
  node_free(parent);
  return keep;
}

struct node *i_a_early(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep;
  if (parent->first == n)
    keep = parent->second;
  else
    keep = parent->first;
  if (parent->first == keep)
    parent->first = NULL;
  else
    parent->second = NULL;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(parent);
  return keep;
}

struct node *i_a_late(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep;
  if (parent->first == n)
    keep = parent->second;
  else
    keep = parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  if (parent->first == keep)
    parent->first = NULL;
  else
    parent->second = NULL;
  node_free(parent);
  return keep;
}

struct node *i_b_early(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep;
  if (parent->first == n)
    keep = parent->second;
  else
    keep = parent->first;
  if (parent->first == n)
    parent->second = NULL;
  else
    parent->first = NULL;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(parent);
  return keep;
}

struct node *i_b_late(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep;
  if (parent->first == n)
    keep = parent->second;
  else
    keep = parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  if (parent->first == n)
    parent->second = NULL;
  else
    parent->first = NULL;
  node_free(parent);
  return keep;
}

struct node *i_c_early(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep;
  if (parent->first == n)
    keep = parent->second;
  else
    keep = parent->first;
  if (keep == parent->second)
    parent->second = NULL;
  else
    parent->first = NULL;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  node_free(parent);
  return keep;
}

struct node *i_c_late(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
  struct node *keep;
  if (parent->first == n)
    keep = parent->second;
  else
    keep = parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  if (keep == parent->second)
    parent->second = NULL;
  else
    parent->first = NULL;
  node_free(parent);
  return keep;
}

// The link of the other child: both nodes would be lost.
struct node *t_b_wrong(struct window *w, struct node *n) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
// expected-error@+2 {{'parent->second' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'parent->first' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  struct node *keep = parent->first == n ? parent->second : parent->first;
  struct node *grand = parent->parent;
  keep->parent = grand;
  if (!grand)
    w->root = keep;
  else if (grand->first == parent)
    grand->first = keep;
  else
    grand->second = keep;
  if (parent->first == n)
    parent->first = NULL;
  else
    parent->second = NULL;
  node_free(parent);
// expected-error@+1 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
  return keep;
}
// What stands between the two reads the link.
struct node *reads(struct window *w, struct node *n, int *kept) {
  struct node *parent = n->parent;
  if (!parent) {
    node_free(n);
    w->root = NULL;
    return NULL;
  }
// expected-error@+2 {{'parent->second' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
// expected-error@+1 {{'parent->first' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  struct node *keep = parent->first == n ? parent->second : parent->first;
  w->root = keep;
  keep->parent = NULL;
  *kept = parent->first->key;
  if (parent->first == keep)
    parent->first = NULL;
  else
    parent->second = NULL;
  node_free(parent);
// expected-error@+1 {{'keep' is used after it may have been moved into 'w->root' [weavec-safe:owner-moved]}}
  return keep;
}
