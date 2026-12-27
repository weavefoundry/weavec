// A walk down a tree that makes the nodes that are missing: the local that made
// some of them only looks at the root (RFC 0043 amendment 188).
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
struct node { int v[4]; struct node *down[4]; };
struct tree { struct node *root; int depth; };

static struct node *node_new(void) {
  struct node *n = calloc(1, sizeof *n);
  if (!n) exit(1);
  return n;
}

int *find(struct tree *t, int a, int depth) {
  struct node *n;
  while (t->depth < depth) {
    n = node_new();
    n->down[0] = t->root;
    t->root = n;
    t->depth++;
  }
  n = t->root;
  while (depth-- > 1) {
    if (n->down[a] == NULL) {
      n->down[a] = node_new();
      n = n->down[a];
    } else
      n = n->down[a];
  }
  return &n->v[a];
}

int main(void) {
  static struct tree t;
  *find(&t, 1, 3) = 7;
  printf("%d\n", *find(&t, 1, 3));
  return 0;
}
