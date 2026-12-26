// RFC 0064 §5: which members the fixer takes for a count of owners. One starts
// with one, and leads to a release when it is zero. How many children a node
// has, or how many steps a task, is none.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: %weavec fix %t/f.c -- | FileCheck %s
// RUN: FileCheck %s --check-prefix=FIXED < %t/f.c
// CHECK: 0 after
#include <stdlib.h>
#include <weavec.h>

// FIXED: {{^}}struct shared { int id, users WEAVEC_REFCOUNT; char *WEAVEC_OWNED name; };
struct shared { int id, users; char *name; };
// FIXED: {{^}}struct shared *WEAVEC_OWNED shared_new(int id) {
struct shared *shared_new(int id) {
  struct shared *s = calloc(1, sizeof *s);
  if (!s)
    return NULL;
  *s = (struct shared){.id = id, .users = 1};
  s->name = calloc(4, 1);
  return s;
}
// FIXED: {{^}}void shared_hold(struct shared *WEAVEC_SHARES s) {
void shared_hold(struct shared *s) {
  s->users++;
}
// FIXED: {{^}}void shared_drop(struct shared *WEAVEC_OWNED s) {
void shared_drop(struct shared *s) {
  if (--s->users > 0)
    return;
  free(s->name);
  free(s);
}

// FIXED: {{^}}struct trie { struct trie *WEAVEC_OWNED child[4]; int count; int end; };
struct trie { struct trie *child[4]; int count; int end; };
int trie_add(struct trie *t, int at) {
  if (at < 0 || at > 3 || t->child[at])
    return 0;
  t->child[at] = calloc(1, sizeof *t);
  t->count++;
  return t->child[at] != NULL;
}
void trie_remove(struct trie *t, int at) {
  if (at < 0 || at > 3 || !t->child[at])
    return;
  struct trie *next = t->child[at];
  if (next->count == 0 && !next->end) {
    free(next);
    t->child[at] = NULL;
    if (--t->count == 0)
      t->end = 1;
  }
}

// FIXED: {{^}}struct task { int left; };
struct task { int left; };
// FIXED: {{^}}struct task *WEAVEC_OWNED task_new(int steps) {
struct task *task_new(int steps) {
  struct task *t = malloc(sizeof *t);
  if (t)
    t->left = steps;
  return t;
}
// FIXED: {{^}}struct task *WEAVEC_OWNED step(struct task *WEAVEC_OWNED t) {
struct task *step(struct task *t) {
  t->left--;
  if (t->left > 0)
    return t;
  free(t);
  return NULL;
}
