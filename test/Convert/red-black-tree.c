// A red-black tree whose nodes keep a pointer to their parent: the insert that
// walks down with it, the rotations and what uses them compile as written
// (RFC 0043 amendments 133 to 135).
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>

enum color { RED, BLACK };
typedef struct node {
  int key;
  enum color color;
  struct node *left, *right, *parent;
} node;
typedef struct {
  node *root;
  size_t size;
} rbtree;

static void rotate_left(rbtree *t, node *x) {
  node *y = x->right;
  x->right = y->left;
  if (y->left)
    y->left->parent = x;
  y->parent = x->parent;
  if (!x->parent)
    t->root = y;
  else if (x == x->parent->left)
    x->parent->left = y;
  else
    x->parent->right = y;
  y->left = x;
  x->parent = y;
}
static void rotate_right(rbtree *t, node *x) {
  node *y = x->left;
  x->left = y->right;
  if (y->right)
    y->right->parent = x;
  y->parent = x->parent;
  if (!x->parent)
    t->root = y;
  else if (x == x->parent->right)
    x->parent->right = y;
  else
    x->parent->left = y;
  y->right = x;
  x->parent = y;
}
static void fix_insert(rbtree *t, node *z) {
  while (z->parent && z->parent->color == RED) {
    node *grand = z->parent->parent;
    if (z->parent == grand->left) {
      node *uncle = grand->right;
      if (uncle && uncle->color == RED) {
        z->parent->color = uncle->color = BLACK;
        grand->color = RED;
        z = grand;
      } else {
        if (z == z->parent->right) {
          z = z->parent;
          rotate_left(t, z);
        }
        z->parent->color = BLACK;
        grand->color = RED;
        rotate_right(t, grand);
      }
    } else {
      node *uncle = grand->left;
      if (uncle && uncle->color == RED) {
        z->parent->color = uncle->color = BLACK;
        grand->color = RED;
        z = grand;
      } else {
        if (z == z->parent->left) {
          z = z->parent;
          rotate_right(t, z);
        }
        z->parent->color = BLACK;
        grand->color = RED;
        rotate_left(t, grand);
      }
    }
  }
  t->root->color = BLACK;
}
static int insert(rbtree *t, int key) {
  node *parent = NULL, *at = t->root;
  while (at) {
    parent = at;
    if (key == at->key)
      return 0;
    at = key < at->key ? at->left : at->right;
  }
  node *z = malloc(sizeof *z);
  if (!z)
    return -1;
  z->key = key;
  z->color = RED;
  z->left = z->right = NULL;
  z->parent = parent;
  if (!parent)
    t->root = z;
  else if (key < parent->key)
    parent->left = z;
  else
    parent->right = z;
  fix_insert(t, z);
  t->size++;
  return 1;
}
static node *minimum(node *n) {
  while (n->left)
    n = n->left;
  return n;
}
static node *successor(node *n) {
  if (n->right)
    return minimum(n->right);
  while (n->parent && n == n->parent->right)
    n = n->parent;
  return n->parent;
}
static int height(const node *n) {
  if (!n)
    return 0;
  int l = height(n->left), r = height(n->right);
  return 1 + (l > r ? l : r);
}
static void free_nodes(node *n) {
  if (!n)
    return;
  free_nodes(n->left);
  free_nodes(n->right);
  free(n);
}
int main(void) {
  rbtree t = {0};
  for (int i = 0; i < 100; i++)
    insert(&t, (i * 37) % 101);
  int sum = 0, count = 0;
  for (node *n = minimum(t.root); n; n = successor(n)) {
    sum += n->key;
    count++;
  }
  printf("%zu nodes, %d seen, sum %d, height %d\n", t.size, count, sum, height(t.root));
  free_nodes(t.root);
  return 0;
}
