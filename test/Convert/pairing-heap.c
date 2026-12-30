// A pairing heap: what `meld` returns is a node that it was given, two nodes
// leave a list at once, and a node is removed after its children were joined
// (RFC 0043, amendments 259 and 260; RFC 0061, amendment 58).
// RUN: %convert %s
// A pairing heap with decrease-key and delete, used by Dijkstra on a grid
// graph.
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct pnode {
  int key, vertex;
  struct pnode *child;
  struct pnode *next; // next sibling
  struct pnode *prev; // previous sibling, or parent for the first child
} pnode;

typedef struct pheap {
  pnode *root;
  size_t len;
} pheap;

static pnode *meld(pnode *a, pnode *b) {
  if (!a)
    return b;
  if (!b)
    return a;
  if (b->key < a->key) {
    pnode *t = a;
    a = b;
    b = t;
  }
  b->prev = a;
  b->next = a->child;
  if (a->child)
    a->child->prev = b;
  a->child = b;
  return a;
}

static pnode *pheap_push(pheap *h, int key, int vertex) {
  pnode *n = calloc(1, sizeof *n);
  if (!n)
    return NULL;
  n->key = key;
  n->vertex = vertex;
  h->root = meld(h->root, n);
  h->len++;
  return n;
}

static pnode *merge_pairs(pnode *first) {
  pnode *pairs = NULL;
  while (first) {
    pnode *a = first;
    pnode *b = a->next;
    pnode *rest = b ? b->next : NULL;
    a->next = a->prev = NULL;
    if (b)
      b->next = b->prev = NULL;
    pnode *m = meld(a, b);
    m->next = pairs;
    pairs = m;
    first = rest;
  }
  pnode *root = NULL;
  while (pairs) {
    pnode *n = pairs->next;
    pairs->next = NULL;
    root = meld(root, pairs);
    pairs = n;
  }
  return root;
}

static bool pheap_pop(pheap *h, int *key, int *vertex) {
  pnode *top = h->root;
  if (!top)
    return false;
  *key = top->key;
  *vertex = top->vertex;
  h->root = merge_pairs(top->child);
  if (top->next)
    abort(); // the root has none beside it
  top->child = NULL;
  free(top);
  h->len--;
  return true;
}

static void pheap_decrease(pheap *h, pnode *n, int key) {
  n->key = key;
  if (n == h->root)
    return;
  if (n->prev->child == n)
    n->prev->child = n->next;
  else
    n->prev->next = n->next;
  if (n->next)
    n->next->prev = n->prev;
  n->next = n->prev = NULL;
  h->root = meld(h->root, n);
}

static void pnode_free(pnode *n) {
  while (n) {
    pnode *next = n->next;
    pnode_free(n->child);
    free(n);
    n = next;
  }
}

enum { W = 12, H = 9 };
static int cost(int x, int y) { return 1 + (x * 7 + y * 13 + x * y) % 9; }

int main(void) {
  int dist[W * H];
  pnode *where[W * H];
  for (int i = 0; i < W * H; i++)
    dist[i] = INT_MAX, where[i] = NULL;
  pheap h = {0};
  dist[0] = 0;
  where[0] = pheap_push(&h, 0, 0);
  int popped = 0, d, v;
  while (pheap_pop(&h, &d, &v)) {
    where[v] = NULL;
    popped++;
    int x = v % W, y = v / W;
    static const int dx[] = {1, -1, 0, 0}, dy[] = {0, 0, 1, -1};
    for (int k = 0; k < 4; k++) {
      int nx = x + dx[k], ny = y + dy[k];
      if (nx < 0 || ny < 0 || nx >= W || ny >= H)
        continue;
      int u = ny * W + nx, nd = d + cost(nx, ny);
      if (nd >= dist[u])
        continue;
      bool had = dist[u] != INT_MAX;
      dist[u] = nd;
      if (had && where[u])
        pheap_decrease(&h, where[u], nd);
      else
        where[u] = pheap_push(&h, nd, u);
    }
  }
  printf("popped %d, far corner %d\n", popped, dist[W * H - 1]);
  for (int i = 0; i < 20; i++)
    pheap_push(&h, (i * 37) % 23, i);
  int prev = -1;
  bool ok = true;
  for (int i = 0; i < 10; i++) {
    pheap_pop(&h, &d, &v);
    ok = ok && d >= prev;
    prev = d;
  }
  printf("ordered %d, left %zu\n", ok, h.len);
  pnode_free(h.root);
  h.root = NULL;
  return 0;
}
