// RFC 0061 amendments 23, 28, 29 and 30: a release before an owner is assigned
// in a condition or by a call, nothing after a call that closed what another one opens again
// (which the compiler clears: RFC 0043 amendment 169), and
// an owner taken out for a call that is given what holds it, too.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix . -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=MAIN < %t/main.c
// RUN: cd %t && %weavec check . -- -std=gnu11 | FileCheck %s --check-prefix=CHECK
// FIX: weavec: fix: nothing is left
// CHECK: weavec: no errors
//
// MAIN: puts(r->name);
// MAIN-NEXT: free(r->name); r->name = NULL;
// MAIN-NEXT: if (!*s || !(r->name = strdup(s)))
// MAIN: rename_record(r, "one");
// MAIN-NEXT: record_close(r);
// MAIN-NEXT: if (record_open(&r) == 0) {
// MAIN: free(r->name); r->name = NULL;
// MAIN-NEXT: if (name_record(r, "second") == 0)
// MAIN: struct node *root = p.tree->root;
// MAIN-NEXT: p.tree->root = NULL;
// MAIN-NEXT: parse(&p, root);
// MAIN-NEXT: if (p.tree->root) abort();
// MAIN-NEXT: p.tree->root = root;
//--- tree.h
#ifndef TREE_H
#define TREE_H
struct node {
  struct node *next;
  int value;
};
struct tree {
  struct node *root;
  char *label;
};
struct tree *tree_new(void);
void tree_free(struct tree *t);
int tree_label(struct tree *t, const char *label);
struct record {
  char *name;
};
int record_open(struct record **out);
void record_close(struct record *r);
int name_record(struct record *r, const char *s);
int rename_record(struct record *r, const char *s);
#endif
//--- tree.c
#include "tree.h"
#include <stdlib.h>
#include <string.h>
struct tree *tree_new(void) {
  struct tree *t = calloc(1, sizeof(*t));
  if (!t)
    return NULL;
  t->root = calloc(1, sizeof(struct node));
  if (!t->root) {
    free(t);
    return NULL;
  }
  return t;
}
void tree_free(struct tree *t) {
  if (!t)
    return;
  while (t->root) {
    struct node *next = t->root->next;
    free(t->root);
    t->root = next;
  }
  free(t->label);
  free(t);
}
int tree_label(struct tree *t, const char *label) {
  char *copy = strdup(label);
  if (!copy)
    return -1;
  free(t->label);
  t->label = copy;
  return 0;
}
int record_open(struct record **out) {
  *out = calloc(1, sizeof(struct record));
  return *out ? 0 : -1;
}
void record_close(struct record *r) {
  if (r) {
    free(r->name);
    free(r);
  }
}
//--- main.c
#include "tree.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct parser {
  struct tree *tree;
  int failed;
};
int name_record(struct record *r, const char *s) {
  if (!*s || !(r->name = strdup(s)))
    return -1;
  return 0;
}
int rename_record(struct record *r, const char *s) {
  if (r->name)
    puts(r->name);
  if (!*s || !(r->name = strdup(s)))
    return -1;
  return 0;
}
static void parse(struct parser *p, struct node *at) {
  if (tree_label(p->tree, "parsed") < 0)
    p->failed = 1;
  at->value = 4;
}
int main(void) {
  struct record *r = NULL;
  if (record_open(&r) < 0)
    return 1;
  if (name_record(r, "first") == 0)
    printf("%s\n", r->name);
  rename_record(r, "one");
  record_close(r);
  if (record_open(&r) == 0) {
    if (name_record(r, "second") == 0)
      printf("%s\n", r->name);
    record_close(r);
  }
  struct parser p = {0};
  p.tree = tree_new();
  if (!p.tree)
    return 1;
  parse(&p, p.tree->root);
  printf("%s %d\n", p.tree->label ? p.tree->label : "", p.failed);
  tree_free(p.tree);
  return 0;
}
