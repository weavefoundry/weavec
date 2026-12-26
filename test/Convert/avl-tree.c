// A balanced tree: rotations, insertion and removal return the new root.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>

struct avl {
  int key;
  int height;
  struct avl *left;
  struct avl *right;
};

static int height(const struct avl *n) { return n ? n->height : 0; }
static int max(int a, int b) { return a > b ? a : b; }
static void update(struct avl *n) {
  n->height = 1 + max(height(n->left), height(n->right));
}

static struct avl *rotate_right(struct avl *y) {
  struct avl *x = y->left;
  struct avl *t = x->right;
  x->right = y;
  y->left = t;
  update(y);
  update(x);
  return x;
}

static struct avl *rotate_left(struct avl *x) {
  struct avl *y = x->right;
  struct avl *t = y->left;
  y->left = x;
  x->right = t;
  update(x);
  update(y);
  return y;
}

static struct avl *balance(struct avl *n) {
  update(n);
  int diff = height(n->left) - height(n->right);
  if (diff > 1) {
    if (height(n->left->left) < height(n->left->right))
      n->left = rotate_left(n->left);
    return rotate_right(n);
  }
  if (diff < -1) {
    if (height(n->right->right) < height(n->right->left))
      n->right = rotate_right(n->right);
    return rotate_left(n);
  }
  return n;
}

struct avl *avl_insert(struct avl *root, int key) {
  if (!root) {
    struct avl *n = malloc(sizeof(*n));
    if (!n)
      return NULL;
    n->key = key;
    n->height = 1;
    n->left = n->right = NULL;
    return n;
  }
  if (key < root->key)
    root->left = avl_insert(root->left, key);
  else if (key > root->key)
    root->right = avl_insert(root->right, key);
  else
    return root;
  return balance(root);
}

static struct avl *take_min(struct avl *n, struct avl **min) {
  if (!n->left) {
    struct avl *right = n->right;
    n->right = NULL;
    *min = n;
    return right;
  }
  n->left = take_min(n->left, min);
  return balance(n);
}

struct avl *avl_remove(struct avl *root, int key) {
  if (!root)
    return NULL;
  if (key < root->key) {
    root->left = avl_remove(root->left, key);
  } else if (key > root->key) {
    root->right = avl_remove(root->right, key);
  } else {
    struct avl *left = root->left;
    struct avl *right = root->right;
    free(root);
    if (!right)
      return left;
    struct avl *min;
    right = take_min(right, &min);
    min->left = left;
    min->right = right;
    return balance(min);
  }
  return balance(root);
}

void avl_free(struct avl *n) {
  if (n) {
    avl_free(n->left);
    avl_free(n->right);
    free(n);
  }
}

static void walk(const struct avl *n, int depth) {
  if (!n)
    return;
  walk(n->left, depth + 1);
  printf("%d/%d ", n->key, depth);
  walk(n->right, depth + 1);
}

int main(void) {
  struct avl *root = NULL;
  for (int i = 0; i < 16; i++)
    root = avl_insert(root, (i * 7) % 16);
  walk(root, 0);
  printf("| height %d\n", height(root));
  for (int i = 0; i < 16; i += 3)
    root = avl_remove(root, i);
  walk(root, 0);
  printf("| height %d\n", height(root));
  avl_free(root);
  return 0;
}
