// A binomial heap of jobs: union, decrease-key and deletion.
// RUN: %convert %s
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct node {
  int key;
  char name[12];
  int degree;
  struct node *parent, *child, *sibling;
};
struct heap {
  struct node *head;
  int count;
};

static struct node *node_new(int key, const char *name) {
  struct node *n = calloc(1, sizeof *n);
  if (!n) {
    fprintf(stderr, "out of memory\n");
    exit(1);
  }
  n->key = key;
  snprintf(n->name, sizeof n->name, "%s", name);
  return n;
}
/* Merges two root lists by degree. */
static struct node *merge_roots(struct node *a, struct node *b) {
  struct node *head = NULL, **tail = &head;
  while (a && b) {
    if (a->degree <= b->degree) {
      *tail = a;
      a = a->sibling;
    } else {
      *tail = b;
      b = b->sibling;
    }
    tail = &(*tail)->sibling;
  }
  *tail = a ? a : b;
  return head;
}
/* Makes `child` a child of `parent`. */
static void link_trees(struct node *child, struct node *parent) {
  child->parent = parent;
  child->sibling = parent->child;
  parent->child = child;
  parent->degree++;
}
static struct node *consolidate(struct node *head) {
  struct node *prev = NULL, *cur = head;
  if (!head)
    return NULL;
  struct node *next = cur->sibling;
  while (next) {
    if (cur->degree != next->degree ||
        (next->sibling && next->sibling->degree == cur->degree)) {
      prev = cur;
      cur = next;
    } else if (cur->key <= next->key) {
      cur->sibling = next->sibling;
      link_trees(next, cur);
    } else {
      if (prev)
        prev->sibling = next;
      else
        head = next;
      link_trees(cur, next);
      cur = next;
    }
    next = cur->sibling;
  }
  return head;
}
static void heap_insert(struct heap *h, struct node *n) {
  h->head = consolidate(merge_roots(h->head, n));
  h->count++;
}
static void heap_union(struct heap *to, struct heap *from) {
  to->head = consolidate(merge_roots(to->head, from->head));
  to->count += from->count;
  from->head = NULL;
  from->count = 0;
}
static struct node *heap_pop(struct heap *h) {
  if (!h->head)
    return NULL;
  struct node *best = h->head, *before = NULL;
  for (struct node *p = h->head; p->sibling; p = p->sibling)
    if (p->sibling->key < best->key) {
      best = p->sibling;
      before = p;
    }
  if (before)
    before->sibling = best->sibling;
  else
    h->head = best->sibling;
  struct node *list = NULL, *c = best->child;
  while (c) {
    struct node *next = c->sibling;
    c->sibling = list;
    c->parent = NULL;
    list = c;
    c = next;
  }
  best->child = NULL;
  best->sibling = NULL;
  best->degree = 0;
  h->head = consolidate(merge_roots(h->head, list));
  h->count--;
  return best;
}
static struct node *find(struct node *n, const char *name) {
  for (; n; n = n->sibling) {
    if (!strcmp(n->name, name))
      return n;
    struct node *below = find(n->child, name);
    if (below)
      return below;
  }
  return NULL;
}
static void decrease(struct node *n, int key) {
  if (key > n->key)
    return;
  n->key = key;
  while (n->parent && n->parent->key > n->key) {
    struct node *p = n->parent;
    int k = p->key;
    char name[12];
    memcpy(name, p->name, sizeof name);
    p->key = n->key;
    memcpy(p->name, n->name, sizeof name);
    n->key = k;
    memcpy(n->name, name, sizeof name);
    n = p;
  }
}
static int heap_remove(struct heap *h, const char *name) {
  struct node *n = find(h->head, name);
  if (!n)
    return 0;
  decrease(n, INT_MIN);
  free(heap_pop(h));
  return 1;
}
static void print_tree(const struct node *n, int depth) {
  for (; n; n = n->sibling) {
    printf("%*s%d:%s\n", depth * 2, "", n->key, n->name);
    print_tree(n->child, depth + 1);
  }
}
static void free_nodes(struct node *n) {
  while (n) {
    struct node *next = n->sibling;
    free_nodes(n->child);
    free(n);
    n = next;
  }
}
int main(void) {
  struct heap a = {0}, b = {0};
  static const char *const names[] = {"wash", "cook", "read", "walk",
                                      "nap",  "code", "test", "ship",
                                      "plan", "mail", "call"};
  unsigned x = 11;
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
    x = x * 1103515245u + 12345u;
    heap_insert(i % 3 ? &a : &b, node_new((int)(x >> 16) % 50, names[i]));
  }
  print_tree(a.head, 0);
  printf("-- %d and %d\n", a.count, b.count);
  heap_union(&a, &b);
  print_tree(a.head, 0);
  printf("-- %d and %d\n", a.count, b.count);
  struct node *n = find(a.head, "ship");
  if (n)
    decrease(n, 1);
  int gone = heap_remove(&a, "nap"), none = heap_remove(&a, "nap");
  printf("removed %d %d\n", gone, none);
  for (int i = 0; i < 6; i++) {
    struct node *first = heap_pop(&a);
    if (!first)
      break;
    printf("%d %s\n", first->key, first->name);
    free(first);
  }
  free_nodes(a.head);
  free_nodes(b.head);
  return 0;
}
