// Word trees with links to the parents, in a list of trees.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct node {
  struct node *left, *right, *parent, *next;
  char *word;
  int count;
};
struct forest {
  struct node *trees;
  int n;
};

static struct node *node_new(const char *word, struct node *parent) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return NULL;
  n->word = strdup(word);
  if (!n->word) {
    free(n);
    return NULL;
  }
  n->count = 1;
  n->parent = parent;
  return n;
}
static void node_free(struct node *n) {
  if (!n)
    return;
  node_free(n->left);
  node_free(n->right);
  free(n->word);
  free(n);
}
static int add(struct node *root, const char *word) {
  for (struct node *at = root;;) {
    int c = strcmp(word, at->word);
    if (c == 0) {
      at->count++;
      return 1;
    }
    struct node **slot = c < 0 ? &at->left : &at->right;
    if (!*slot) {
      *slot = node_new(word, at);
      return *slot != NULL;
    }
    at = *slot;
  }
}
static int plant(struct forest *f, const char *word) {
  struct node *n = node_new(word, NULL);
  if (!n)
    return 0;
  n->next = f->trees;
  f->trees = n;
  f->n++;
  return 1;
}
static const struct node *first(const struct node *n) {
  while (n && n->left)
    n = n->left;
  return n;
}
static const struct node *after(const struct node *n) {
  if (n->right)
    return first(n->right);
  while (n->parent && n == n->parent->right)
    n = n->parent;
  return n->parent;
}
static void forest_free(struct forest *f) {
  while (f->trees) {
    struct node *t = f->trees;
    f->trees = t->next;
    node_free(t);
  }
  f->n = 0;
}

int main(void) {
  struct forest f = {0};
  const char *const words[] = {"m", "c", "x", "a", "d", "z", "c", "y"};
  for (int t = 0; t < 2; t++) {
    if (!plant(&f, t ? "k" : "m"))
      break;
    for (size_t i = 0; i < sizeof words / sizeof *words; i++)
      if (!add(f.trees, words[i]))
        break;
  }
  for (const struct node *t = f.trees; t; t = t->next) {
    for (const struct node *n = first(t); n; n = after(n))
      printf("%s%d ", n->word, n->count);
    printf("\n");
  }
  forest_free(&f);
  return 0;
}
