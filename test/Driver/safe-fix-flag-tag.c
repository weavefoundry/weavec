// RFC 0061, amendment 93: a field that is tested alone, `if (n->leaf)`, says
// what a union holds, where nothing else does and each value goes with one
// member; an `int` only if it is given nothing but 0 and 1.
// RUN: rm -rf %t && mkdir %t && cp %s %t/t.c
// RUN: cd %t && %weavec fix t.c -- -std=gnu17 > fix.txt
// RUN: FileCheck %s < %t/t.c
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %t/t.c
#include <stdbool.h>
#include <stdlib.h>

// CHECK: char *WEAVEC_OWNED key WEAVEC_WHEN(true);
// CHECK: struct node *WEAVEC_OWNED kid WEAVEC_WHEN(false);
// CHECK: } u WEAVEC_TAGGED_BY(leaf);
struct node {
  bool leaf;
  union {
    char *key;
    struct node *kid;
  } u;
};

void node_free(struct node *n) {
  if (!n)
    return;
  if (n->leaf)
    free(n->u.key);
  else
    node_free(n->u.kid);
  free(n);
}

struct node *above(struct node *kid) {
  struct node *n = calloc(1, sizeof *n);
  if (n)
    n->u.kid = kid;
  return n;
}

// CHECK: char *WEAVEC_OWNED text WEAVEC_WHEN(1);
// CHECK: } u WEAVEC_TAGGED_BY(is_text);
struct value {
  int is_text;
  union {
    char *text;
    double number;
  } u;
};

void value_set(struct value *v, char *text) {
  v->is_text = 1;
  v->u.text = text;
}

void value_clear(struct value *v) {
  if (v->is_text)
    free(v->u.text);
  v->is_text = 0;
  v->u.number = 0;
}

double value_number(const struct value *v) {
  return v->is_text ? strtod(v->u.text, NULL) : v->u.number;
}
