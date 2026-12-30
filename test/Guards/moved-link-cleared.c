// A node whose link went into a local is given to a function of the file that
// compares the link with null, or assigns it: the compiler clears the link
// before the call (RFC 0043, amendment 257).
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s --check-prefix=FINE
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -fweavec-checks=verify %s -o %t && %t 2>&1 | FileCheck %s --check-prefix=FINE
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s --check-prefix=FINE
// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe %s -o %t && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t chain 2>&1 | FileCheck %s --check-prefix=CHAIN
// RUN: not --crash %t root 2>&1 | FileCheck %s --check-prefix=ROOT
// FINE: 1 3 ; 0 2 4 ; tree
// CHAIN: weavec: owner-leak at {{.*}}moved-link-cleared.c:[[#]]{{(:[0-9]+)?}}: 'j' is released while 'j->next' owns a block
// ROOT: weavec: owner-leak at {{.*}}moved-link-cleared.c:[[#]]{{(:[0-9]+)?}}: 'n' is released while 'n->sibling' owns a block
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct job {
  struct job *WEAVEC_OWNED next;
  struct job *prev;
  int id;
};
struct jobs {
  struct job *WEAVEC_OWNED head;
  struct job *tail;
};
static void push(struct jobs *q, struct job *WEAVEC_OWNED j) {
  j->next = q->head;
  j->prev = NULL;
  if (q->head)
    q->head->prev = j;
  else
    q->tail = j;
  q->head = j;
}
static void add(struct jobs *q, int id) {
  struct job *j = calloc(1, sizeof *j);
  if (!j)
    abort();
  j->id = id;
  push(q, j);
}
// Each caller but one gives it a node of which the link was moved out; that one
// takes the last node, which has nothing behind it.
static void job_free(struct job *WEAVEC_OWNED j) {
  j->id = 0;
  free(j);
}
static void drop_last(struct jobs *q) {
  struct job *j = q->tail;
  if (!j)
    return;
  q->tail = j->prev;
  if (q->tail)
    q->tail->next = NULL;
  else
    q->head = NULL;
  job_free(j);
}
static void drop_all(struct jobs *q) {
  struct job *j = q->head;
  q->head = NULL;
  q->tail = NULL;
  while (j) {
    struct job *next = j->next;
    job_free(j);
    j = next;
  }
}
static void split(struct jobs *from, struct jobs *odd, struct jobs *even) {
  struct job *j = from->head;
  from->head = NULL;
  from->tail = NULL;
  while (j) {
    struct job *next = j->next;
    push(j->id % 2 ? odd : even, j);
    j = next;
  }
}
static void show(const struct jobs *q) {
  for (const struct job *j = q->head; j; j = j->next)
    printf("%d ", j->id);
  printf("; ");
}

struct node {
  struct node *WEAVEC_OWNED child;
  struct node *WEAVEC_OWNED sibling;
};
struct tree {
  struct node *WEAVEC_OWNED root;
};
static struct node *WEAVEC_OWNED node_new(void) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  return n;
}
static void node_free(struct node *WEAVEC_OWNED n) {
  struct node *c = n->child;
  while (c) {
    struct node *next = c->sibling;
    node_free(c);
    c = next;
  }
  free(n);
}
static void tree_free(struct tree *t) {
  node_free(t->root);
  t->root = NULL;
}
static void grow(struct node *n, int depth) {
  for (int i = 0; i < depth; ++i) {
    struct node *c = node_new();
    grow(c, depth - 1);
    c->sibling = n->child;
    n->child = c;
  }
}

int main(int argc, char **argv) {
  const char *what = argc > 1 ? argv[1] : "";
  struct jobs all = {0}, odd = {0}, even = {0};
  for (int i = 0; i < 6; ++i)
    add(&all, i);
  if (strcmp(what, "chain") == 0) {
    // (The list says that its second node is the last one.)
    all.tail = all.head->next;
    drop_last(&all);
  }
  split(&all, &odd, &even);
  drop_last(&odd);
  show(&odd);
  show(&even);
  drop_all(&odd);
  drop_all(&even);
  struct tree t = {node_new()};
  grow(t.root, 3);
  if (strcmp(what, "root") == 0)
    t.root->sibling = node_new();
  tree_free(&t);
  puts("tree");
  return 0;
}
