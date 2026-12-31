// A red-black tree with parent pointers, as the textbooks write it. (RFC
// 0043, amendment 281: the deletion of textbooks, and `weavec fix` alone.)
// RUN: %convert %s
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

enum color { RED, BLACK };
struct node {
  int key;
  enum color color;
  struct node *left, *right, *parent;
};
struct tree {
  struct node *root;
  int count;
};

static enum color color_of(const struct node *n) {
  return n ? n->color : BLACK;
}
static void transplant(struct tree *t, struct node *u, struct node *v) {
  if (!u->parent)
    t->root = v;
  else if (u == u->parent->left)
    u->parent->left = v;
  else
    u->parent->right = v;
  if (v)
    v->parent = u->parent;
}
static void rotate_left(struct tree *t, struct node *x) {
  struct node *y = x->right;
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
static void rotate_right(struct tree *t, struct node *x) {
  struct node *y = x->left;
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
static void insert_fixup(struct tree *t, struct node *z) {
  while (z->parent && z->parent->color == RED) {
    struct node *g = z->parent->parent;
    if (z->parent == g->left) {
      struct node *y = g->right;
      if (color_of(y) == RED) {
        z->parent->color = BLACK;
        y->color = BLACK;
        g->color = RED;
        z = g;
      } else {
        if (z == z->parent->right) {
          z = z->parent;
          rotate_left(t, z);
        }
        z->parent->color = BLACK;
        z->parent->parent->color = RED;
        rotate_right(t, z->parent->parent);
      }
    } else {
      struct node *y = g->left;
      if (color_of(y) == RED) {
        z->parent->color = BLACK;
        y->color = BLACK;
        g->color = RED;
        z = g;
      } else {
        if (z == z->parent->left) {
          z = z->parent;
          rotate_right(t, z);
        }
        z->parent->color = BLACK;
        z->parent->parent->color = RED;
        rotate_left(t, z->parent->parent);
      }
    }
  }
  t->root->color = BLACK;
}
static bool insert(struct tree *t, int key) {
  struct node *y = NULL, *x = t->root;
  while (x) {
    y = x;
    if (key == x->key)
      return false;
    x = key < x->key ? x->left : x->right;
  }
  struct node *z = malloc(sizeof *z);
  if (!z)
    return false;
  z->key = key;
  z->color = RED;
  z->left = z->right = NULL;
  z->parent = y;
  if (!y)
    t->root = z;
  else if (key < y->key)
    y->left = z;
  else
    y->right = z;
  t->count++;
  insert_fixup(t, z);
  return true;
}
static void delete_fixup(struct tree *t, struct node *x, struct node *parent) {
  while (x != t->root && color_of(x) == BLACK) {
    if (x == parent->left) {
      struct node *w = parent->right;
      if (color_of(w) == RED) {
        w->color = BLACK;
        parent->color = RED;
        rotate_left(t, parent);
        w = parent->right;
      }
      if (color_of(w->left) == BLACK && color_of(w->right) == BLACK) {
        w->color = RED;
        x = parent;
        parent = x->parent;
      } else {
        if (color_of(w->right) == BLACK) {
          if (w->left)
            w->left->color = BLACK;
          w->color = RED;
          rotate_right(t, w);
          w = parent->right;
        }
        w->color = parent->color;
        parent->color = BLACK;
        if (w->right)
          w->right->color = BLACK;
        rotate_left(t, parent);
        x = t->root;
        break;
      }
    } else {
      struct node *w = parent->left;
      if (color_of(w) == RED) {
        w->color = BLACK;
        parent->color = RED;
        rotate_right(t, parent);
        w = parent->left;
      }
      if (color_of(w->right) == BLACK && color_of(w->left) == BLACK) {
        w->color = RED;
        x = parent;
        parent = x->parent;
      } else {
        if (color_of(w->left) == BLACK) {
          if (w->right)
            w->right->color = BLACK;
          w->color = RED;
          rotate_left(t, w);
          w = parent->left;
        }
        w->color = parent->color;
        parent->color = BLACK;
        if (w->left)
          w->left->color = BLACK;
        rotate_right(t, parent);
        x = t->root;
        break;
      }
    }
  }
  if (x)
    x->color = BLACK;
}
static struct node *minimum(struct node *n) {
  while (n->left)
    n = n->left;
  return n;
}
static struct node *find(const struct tree *t, int key) {
  struct node *n = t->root;
  while (n && n->key != key)
    n = key < n->key ? n->left : n->right;
  return n;
}
static bool erase(struct tree *t, int key) {
  struct node *z = find(t, key);
  if (!z)
    return false;
  struct node *y = z, *x, *parent;
  enum color was = y->color;
  if (!z->left) {
    x = z->right;
    parent = z->parent;
    transplant(t, z, z->right);
  } else if (!z->right) {
    x = z->left;
    parent = z->parent;
    transplant(t, z, z->left);
  } else {
    y = minimum(z->right);
    was = y->color;
    x = y->right;
    if (y->parent == z)
      parent = y;
    else {
      parent = y->parent;
      transplant(t, y, y->right);
      y->right = z->right;
      y->right->parent = y;
    }
    transplant(t, z, y);
    y->left = z->left;
    y->left->parent = y;
    y->color = z->color;
  }
  free(z);
  t->count--;
  if (was == BLACK)
    delete_fixup(t, x, parent);
  return true;
}
static int check(const struct node *n, const struct node *parent) {
  if (!n)
    return 1;
  assert(n->parent == parent);
  assert(n->color == BLACK ||
         (color_of(n->left) == BLACK && color_of(n->right) == BLACK));
  int l = check(n->left, n), r = check(n->right, n);
  assert(l == r);
  return l + (n->color == BLACK);
}
static struct node *next(struct node *n) {
  if (n->right)
    return minimum(n->right);
  while (n->parent && n == n->parent->right)
    n = n->parent;
  return n->parent;
}
static void clear(struct node *n) {
  if (!n)
    return;
  clear(n->left);
  clear(n->right);
  free(n);
}
int main(void) {
  struct tree t = {0};
  unsigned r = 7;
  for (int i = 0; i < 300; i++) {
    r = r * 1103515245u + 12345u;
    insert(&t, (int)(r >> 16) % 500);
  }
  printf("%d nodes, black height %d\n", t.count, check(t.root, NULL));
  for (int i = 0; i < 400; i++) {
    r = r * 1103515245u + 12345u;
    erase(&t, (int)(r >> 16) % 500);
    check(t.root, NULL);
  }
  int sum = 0, n = 0;
  for (struct node *each = t.root ? minimum(t.root) : NULL; each;
       each = next(each)) {
    sum += each->key;
    n++;
  }
  printf("%d nodes, %d walked, sum %d, black height %d\n", t.count, n, sum,
         check(t.root, NULL));
  clear(t.root);
}
