#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

#include "expr.h"

static struct expr *deepest;

static struct expr *join(char op, struct expr *left, struct expr *right) {
  if (!left || !right) {
    expr_free(left);
    expr_free(right);
    return NULL;
  }
  struct expr *e = expr_binary(op, left, right);
  if (!e)
    return NULL;
  left->parent = e;
  right->parent = e;
  return e;
}

static struct expr *parse_number(const char **s) {
  int value = 0;
  while (isdigit((unsigned char)**s))
    value = value * 10 + (*(*s)++ - '0');
  return expr_number(value);
}

static struct expr *parse_term(const char **s) {
  struct expr *e = parse_number(s);
  while (e && **s == '*') {
    ++*s;
    e = join('*', e, parse_number(s));
  }
  return e;
}

static struct expr *parse_sum(const char **s) {
  struct expr *e = parse_term(s);
  while (e && (**s == '+' || **s == '-')) {
    char op = *(*s)++;
    e = join(op, e, parse_term(s));
  }
  return e;
}

static void visit(struct expr *e) {
  if (!e)
    return;
  if (!deepest || expr_depth(e) > expr_depth(deepest))
    deepest = e;
  visit(e->left);
  visit(e->right);
}

int main(void) {
  static const char *const texts[] = {"1", "1+2*3", "2*3*4-5-6", "10-4-3-2"};
  for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
    const char *s = texts[i];
    struct expr *e = parse_sum(&s);
    if (!e)
      return 1;
    visit(e);
    printf("%s = %d, depth %d at %d\n", texts[i], expr_eval(e),
           expr_depth(deepest), deepest->value);
    deepest = NULL;
    expr_free(e);
  }
  return 0;
}
