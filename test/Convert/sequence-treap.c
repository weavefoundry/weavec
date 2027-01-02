// A treap keyed by position: split and merge, insert, erase, reverse a
// range, and an in-order walk.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct Node {
  struct Node *left, *right;
  unsigned priority;
  int size;
  bool flipped;
  char *word;
} Node;
static unsigned seed = 7;
static unsigned roll(void) { return seed = seed * 1664525u + 1013904223u; }
static int size(const Node *n) { return n ? n->size : 0; }
static Node *pull(Node *n) {
  n->size = 1 + size(n->left) + size(n->right);
  return n;
}
static void push(Node *n) {
  if (!n || !n->flipped)
    return;
  Node *t = n->left;
  n->left = n->right;
  n->right = t;
  if (n->left)
    n->left->flipped = !n->left->flipped;
  if (n->right)
    n->right->flipped = !n->right->flipped;
  n->flipped = false;
}
static Node *merge(Node *a, Node *b) {
  if (!a)
    return b;
  if (!b)
    return a;
  push(a);
  push(b);
  if (a->priority > b->priority) {
    a->right = merge(a->right, b);
    return pull(a);
  }
  b->left = merge(a, b->left);
  return pull(b);
}
static void split(Node *n, int at, Node **a, Node **b) {
  if (!n) {
    *a = *b = NULL;
    return;
  }
  push(n);
  if (size(n->left) < at) {
    split(n->right, at - size(n->left) - 1, &n->right, b);
    *a = pull(n);
  } else {
    split(n->left, at, a, &n->left);
    *b = pull(n);
  }
}
static Node *node(const char *word) {
  Node *n = calloc(1, sizeof *n);
  if (!n || !(n->word = strdup(word)))
    abort();
  n->priority = roll();
  n->size = 1;
  return n;
}
static void destroy(Node *n) {
  if (!n)
    return;
  destroy(n->left);
  destroy(n->right);
  free(n->word);
  free(n);
}
static void insert(Node **root, int at, const char *word) {
  Node *a, *b;
  split(*root, at, &a, &b);
  *root = merge(merge(a, node(word)), b);
}
static bool erase(Node **root, int at) {
  if (at < 0 || at >= size(*root))
    return false;
  Node *a, *b, *c;
  split(*root, at, &a, &b);
  split(b, 1, &b, &c);
  destroy(b);
  *root = merge(a, c);
  return true;
}
static void reverse(Node **root, int from, int to) {
  Node *a, *b, *c;
  split(*root, from, &a, &b);
  split(b, to - from, &b, &c);
  if (b)
    b->flipped = !b->flipped;
  *root = merge(merge(a, b), c);
}
static const char *at(Node *n, int i) {
  while (n) {
    push(n);
    if (i < size(n->left))
      n = n->left;
    else if (i == size(n->left))
      return n->word;
    else {
      i -= size(n->left) + 1;
      n = n->right;
    }
  }
  return "?";
}
static void show(Node *n) {
  if (!n)
    return;
  push(n);
  show(n->left);
  printf(" %s", n->word);
  show(n->right);
}
int main(void) {
  Node *root = NULL;
  static const char *const words[] = {"the",  "quick", "brown", "fox", "jumps",
                                      "over", "a",     "lazy",  "dog"};
  for (int i = 0; i < 9; i++)
    insert(&root, i, words[i]);
  show(root);
  puts("");
  reverse(&root, 2, 7);
  show(root);
  puts("");
  erase(&root, 0);
  insert(&root, 3, "red");
  printf("%d %s %s\n", size(root), at(root, 3), at(root, 99));
  for (int i = 0; i < 2000; i++) {
    char w[16];
    snprintf(w, sizeof w, "w%d", i);
    insert(&root, (int)(roll() >> 8) % (size(root) + 1), w);
    if (i % 3 == 0)
      erase(&root, (int)(roll() >> 8) % size(root));
    if (i % 50 == 0)
      reverse(&root, 0, size(root) / 2);
  }
  printf("%d %s\n", size(root), at(root, 100));
  destroy(root);
}
