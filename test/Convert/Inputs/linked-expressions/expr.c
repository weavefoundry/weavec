#include "expr.h"

#include <stdlib.h>

struct expr *expr_number(int value) {
  struct expr *e = calloc(1, sizeof(*e));
  if (!e)
    return NULL;
  e->op = 'n';
  e->value = value;
  return e;
}

struct expr *expr_binary(char op, struct expr *left, struct expr *right) {
  struct expr *e = calloc(1, sizeof(*e));
  if (!e) {
    expr_free(left);
    expr_free(right);
    return NULL;
  }
  e->op = op;
  e->left = left;
  e->right = right;
  return e;
}

void expr_free(struct expr *e) {
  if (!e)
    return;
  expr_free(e->left);
  expr_free(e->right);
  free(e);
}

int expr_eval(const struct expr *e) {
  switch (e->op) {
  case '+':
    return expr_eval(e->left) + expr_eval(e->right);
  case '-':
    return expr_eval(e->left) - expr_eval(e->right);
  case '*':
    return expr_eval(e->left) * expr_eval(e->right);
  default:
    return e->value;
  }
}

int expr_depth(const struct expr *e) {
  int depth = 0;
  while (e->parent) {
    e = e->parent;
    depth++;
  }
  return depth;
}
