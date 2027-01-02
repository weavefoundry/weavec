// A hash trie: a node is a leaf or an array of nodes, a flag says which,
// and a leaf that is in the way goes below a new node.
// RUN: %convert %s
/* A persistent-ish hash array mapped trie with in-place updates. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BITS = 4, WIDTH = 1 << BITS };

struct entry {
  char *key;
  int value;
};
struct node {
  bool leaf;
  union {
    struct entry entry;
    struct {
      uint16_t map;
      struct node **kids;
    } inner;
  } u;
};
struct hamt {
  struct node *root;
  size_t count;
};

static uint32_t hash(const char *s) {
  uint32_t h = 2166136261u;
  while (*s)
    h = (h ^ (unsigned char)*s++) * 16777619u;
  return h;
}
static int popcount(uint32_t x) {
  int n = 0;
  while (x) {
    x &= x - 1;
    n++;
  }
  return n;
}
static struct node *leaf_new(const char *key, int value) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return NULL;
  n->leaf = true;
  n->u.entry.key = strdup(key);
  if (!n->u.entry.key) {
    free(n);
    return NULL;
  }
  n->u.entry.value = value;
  return n;
}
static void node_free(struct node *n) {
  if (!n)
    return;
  if (n->leaf)
    free(n->u.entry.key);
  else {
    int count = popcount(n->u.inner.map);
    for (int i = 0; i < count; i++)
      node_free(n->u.inner.kids[i]);
    free(n->u.inner.kids);
  }
  free(n);
}
static bool inner_add(struct node *n, unsigned slot, struct node *kid) {
  int count = popcount(n->u.inner.map);
  int at = popcount(n->u.inner.map & ((1u << slot) - 1));
  struct node **kids =
      realloc(n->u.inner.kids, (size_t)(count + 1) * sizeof *kids);
  if (!kids)
    return false;
  n->u.inner.kids = kids;
  memmove(kids + at + 1, kids + at, (size_t)(count - at) * sizeof *kids);
  kids[at] = kid;
  n->u.inner.map |= (uint16_t)(1u << slot);
  return true;
}
static struct node *inner_new(void) {
  struct node *n = calloc(1, sizeof *n);
  return n;
}
static bool put(struct node **at, uint32_t h, int shift, const char *key,
                int value, bool *added) {
  struct node *n = *at;
  if (!n) {
    *at = leaf_new(key, value);
    *added = *at != NULL;
    return *at != NULL;
  }
  if (n->leaf) {
    if (strcmp(n->u.entry.key, key) == 0) {
      n->u.entry.value = value;
      return true;
    }
    struct node *in = inner_new();
    if (!in)
      return false;
    unsigned slot = (hash(n->u.entry.key) >> shift) & (WIDTH - 1);
    if (!inner_add(in, slot, n)) {
      node_free(in);
      return false;
    }
    *at = in;
    n = in;
  }
  unsigned slot = (h >> shift) & (WIDTH - 1);
  if (!(n->u.inner.map & (1u << slot))) {
    struct node *leaf = leaf_new(key, value);
    if (!leaf)
      return false;
    if (!inner_add(n, slot, leaf)) {
      node_free(leaf);
      return false;
    }
    *added = true;
    return true;
  }
  int i = popcount(n->u.inner.map & ((1u << slot) - 1));
  return put(&n->u.inner.kids[i], h, shift + BITS, key, value, added);
}
static int get(const struct hamt *t, const char *key, int missing) {
  uint32_t h = hash(key);
  const struct node *n = t->root;
  for (int shift = 0; n && !n->leaf; shift += BITS) {
    unsigned slot = (h >> shift) & (WIDTH - 1);
    if (!(n->u.inner.map & (1u << slot)))
      return missing;
    n = n->u.inner.kids[popcount(n->u.inner.map & ((1u << slot) - 1))];
  }
  return n && strcmp(n->u.entry.key, key) == 0 ? n->u.entry.value : missing;
}
static bool del(struct node **at, uint32_t h, int shift, const char *key) {
  struct node *n = *at;
  if (!n)
    return false;
  if (n->leaf) {
    if (strcmp(n->u.entry.key, key) != 0)
      return false;
    node_free(n);
    *at = NULL;
    return true;
  }
  unsigned slot = (h >> shift) & (WIDTH - 1);
  if (!(n->u.inner.map & (1u << slot)))
    return false;
  int i = popcount(n->u.inner.map & ((1u << slot) - 1)),
      count = popcount(n->u.inner.map);
  if (!del(&n->u.inner.kids[i], h, shift + BITS, key))
    return false;
  if (!n->u.inner.kids[i]) {
    memmove(n->u.inner.kids + i, n->u.inner.kids + i + 1,
            (size_t)(count - i - 1) * sizeof *n->u.inner.kids);
    n->u.inner.map &= (uint16_t)~(1u << slot);
    count--;
  }
  if (count == 1 && n->u.inner.kids[0]->leaf) {
    struct node *only = n->u.inner.kids[0];
    n->u.inner.kids[0] = NULL;
    node_free(n);
    *at = only;
  } else if (count == 0) {
    node_free(n);
    *at = NULL;
  }
  return true;
}
static bool hamt_put(struct hamt *t, const char *key, int value) {
  bool added = false;
  bool ok = put(&t->root, hash(key), 0, key, value, &added);
  t->count += added;
  return ok;
}
static bool hamt_del(struct hamt *t, const char *key) {
  if (!del(&t->root, hash(key), 0, key))
    return false;
  t->count--;
  return true;
}
static int depth(const struct node *n) {
  if (!n || n->leaf)
    return n != NULL;
  int most = 0, count = popcount(n->u.inner.map);
  for (int i = 0; i < count; i++) {
    int d = depth(n->u.inner.kids[i]);
    if (d > most)
      most = d;
  }
  return most + 1;
}
int main(void) {
  struct hamt t = {0};
  char key[24];
  for (int i = 0; i < 500; i++) {
    snprintf(key, sizeof key, "key%d", i);
    if (!hamt_put(&t, key, i * 3))
      return 1;
  }
  printf("%zu entries, depth %d\n", t.count, depth(t.root));
  printf("key77 = %d\n", get(&t, "key77", -1));
  for (int i = 0; i < 500; i += 2) {
    snprintf(key, sizeof key, "key%d", i);
    if (!hamt_del(&t, key))
      return 2;
  }
  hamt_put(&t, "key77", 5);
  printf("%zu entries, key77 = %d, key76 %s\n", t.count, get(&t, "key77", -1),
         get(&t, "key76", -1) >= 0 ? "there" : "gone");
  for (int i = 1; i < 500; i += 2) {
    snprintf(key, sizeof key, "key%d", i);
    hamt_del(&t, key);
  }
  printf("%zu entries, %s\n", t.count, t.root ? "a root" : "empty");
  node_free(t.root);
  return 0;
}
