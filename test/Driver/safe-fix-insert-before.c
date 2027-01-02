// RFC 0061 amendments 79, 80, 81 and 83: what a fix writes leaves what the
// program does as it was. No null is written in the place that a node takes
// over, none in what a function leaves where it is, and no release of a
// local before it was given a block. A function that puts a node before
// another releases nothing below either, which the file that defines it
// shows: 'WEAVEC_PRESERVES' on both, so that its callers keep their
// pointers.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/main.c %t/tree.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/main.c --check-prefix=MAIN_C
// RUN: FileCheck %s --input-file=%t/tree.c --check-prefix=TREE_C
// RUN: FileCheck %s --input-file=%t/tree.h --check-prefix=TREE_H
// RUN: %weavec_cc -O1 -fno-weavec %t/main.c %t/tree.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/main.c %t/tree.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}root{{$}}
// OUT-NEXT: {{^}}  a{{$}}
// OUT-NEXT: {{^}}  b{{$}}
// OUT-NEXT: {{^}}    b1{{$}}
// OUT-NEXT: {{^}}  c{{$}}
// OUT-NEXT: {{^}}- text text -{{$}}
// OUT-NEXT: {{^}}-1 2 4 -2{{$}}
// TREE_H: struct node *parent, *prev, *WEAVEC_OWNED next, *WEAVEC_OWNED first, *last;
// TREE_H: void node_add(struct node *WEAVEC_PRESERVES WEAVEC_ESCAPES parent, struct node *WEAVEC_PRESERVES WEAVEC_ESCAPES at, struct node *WEAVEC_ESCAPES WEAVEC_OWNED n);
// TREE_C: void node_add(
// TREE_C-NOT: = NULL;
// TREE_C: void node_free(
// MAIN_C: static char *WEAVEC_OWNED take(struct slot *s, int want) {
// MAIN_C-NEXT: if (s->ready < want) return NULL;
// MAIN_C: char *tmp;
// MAIN_C-NOT: free(tmp)
// MAIN_C: { free(tmp); return -2; }
// MAIN_C: free(tmp);
// MAIN_C-NEXT: return size;
// MAIN_C: free(none);
// MAIN_C-NEXT: char *text = take(&s, 1);
//--- tree.h
struct node {
  struct node *parent, *prev, *next, *first, *last;
  char *text;
};
struct node *node_new(const char *text);
// Puts `n` before `at`, or at the end of `parent`.
void node_add(struct node *parent, struct node *at, struct node *n);
void node_free(struct node *n);
//--- main.c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tree.h"
struct slot { char *text; int ready; };
// Takes the text if it is ready; what is there stays where it is not.
static char *take(struct slot *s, int want) {
  if (s->ready < want) return NULL;
  char *t = s->text;
  s->text = NULL;
  return t;
}
static int measure(const char *line, int quote) {
  char *tmp;
  size_t n = strlen(line);
  if (n == 0) return -1;
  tmp = malloc(n + 3);
  if (!tmp) return -1;
  if (quote && line[0] == '"') return -2;
  snprintf(tmp, n + 3, quote ? "\"%s\"" : "%s", line);
  int size = (int)strlen(tmp);
  free(tmp);
  return size;
}
static void show(const struct node *n, int depth) {
  printf("%*s%s\n", depth * 2, "", n->text);
  for (const struct node *c = n->first; c; c = c->next) show(c, depth + 1);
}
int main(void) {
  struct node *root = node_new("root");
  struct node *b = node_new("b");
  node_add(root, NULL, b);
  node_add(root, b, node_new("a"));
  node_add(root, NULL, node_new("c"));
  node_add(b, NULL, node_new("b1"));
  show(root, 0);
  node_free(root);
  struct slot s = {strdup("text"), 1};
  if (!s.text) abort();
  char *none = take(&s, 2);
  printf("%s %s", none ? none : "-", s.text);
  free(none);
  char *text = take(&s, 1);
  printf(" %s %s\n", text, s.text ? s.text : "-");
  free(text);
  free(s.text);
  printf("%d %d %d %d\n", measure("", 0), measure("ab", 0), measure("ab", 1), measure("\"a", 1));
}
//--- tree.c
#include <stdlib.h>
#include <string.h>
#include "tree.h"
struct node *node_new(const char *text) {
  struct node *n = calloc(1, sizeof *n);
  if (!n) abort();
  n->text = strdup(text);
  return n;
}
void node_add(struct node *parent, struct node *at, struct node *n) {
  n->parent = parent;
  if (at) {
    n->next = at;
    n->prev = at->prev;
    if (at->prev)
      at->prev->next = n;
    else
      parent->first = n;
    at->prev = n;
    return;
  }
  n->prev = parent->last;
  if (parent->last)
    parent->last->next = n;
  else
    parent->first = n;
  parent->last = n;
}
void node_free(struct node *n) {
  struct node *next;
  for (struct node *c = n->first; c; c = next) {
    next = c->next;
    node_free(c);
  }
  free(n->text);
  free(n);
}
