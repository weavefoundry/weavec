// RFC 0043: an expression tree whose nodes are a tagged union of owners, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

enum expr_kind { EXPR_NUM, EXPR_VAR, EXPR_BINARY, EXPR_CALL };
struct expr {
  enum expr_kind kind;
  union {
    double num WEAVEC_WHEN(EXPR_NUM);
    char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL var WEAVEC_WHEN(EXPR_VAR);
    struct {
      char op;
      struct expr *WEAVEC_OWNED lhs;
      struct expr *WEAVEC_OWNED rhs;
    } binary WEAVEC_WHEN(EXPR_BINARY);
    struct {
      char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL name;
      struct expr *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(argc) args;
      size_t argc;
    } call WEAVEC_WHEN(EXPR_CALL);
  } as WEAVEC_TAGGED_BY(kind);
};

void expr_free(struct expr *WEAVEC_OWNED e) {
  if (!e)
    return;
  switch (e->kind) {
  case EXPR_NUM:
    break;
  case EXPR_VAR:
    free(e->as.var);
    break;
  case EXPR_BINARY:
    expr_free(e->as.binary.lhs);
    expr_free(e->as.binary.rhs);
    break;
  case EXPR_CALL:
    free(e->as.call.name);
    for (size_t i = 0; i < e->as.call.argc; i++) {
      expr_free(e->as.call.args[i]);
      e->as.call.args[i] = NULL;
    }
    free(e->as.call.args);
    break;
  }
  free(e);
}

struct expr *WEAVEC_OWNED expr_num(double d) {
  struct expr *e = calloc(1, sizeof *e);
  if (!e)
    return NULL;
  e->kind = EXPR_NUM;
  e->as.num = d;
  return e;
}

struct expr *WEAVEC_OWNED expr_var(const char *WEAVEC_NULL_TERMINATED name) {
  struct expr *e = calloc(1, sizeof *e);
  if (!e)
    return NULL;
  e->kind = EXPR_VAR;
  e->as.var = strdup(name);
  if (!e->as.var) {
    free(e);
    return NULL;
  }
  return e;
}

struct expr *WEAVEC_OWNED expr_binary(char op, struct expr *WEAVEC_OWNED l,
                                      struct expr *WEAVEC_OWNED r) {
  struct expr *e = malloc(sizeof *e);
  if (!e || !l || !r) {
    free(e);
    expr_free(l);
    expr_free(r);
    return NULL;
  }
  e->kind = EXPR_BINARY;
  e->as.binary.op = op;
  e->as.binary.lhs = l;
  e->as.binary.rhs = r;
  return e;
}

struct expr *WEAVEC_OWNED expr_lit(double d) {
  struct expr *e = malloc(sizeof *e);
  if (!e)
    return NULL;
  *e = (struct expr){.kind = EXPR_NUM, .as.num = d};
  return e;
}

struct expr *WEAVEC_OWNED expr_neg(struct expr *WEAVEC_OWNED x) {
  struct expr *e = malloc(sizeof *e);
  if (!e) {
    expr_free(x);
    return NULL;
  }
  *e = (struct expr){.kind = EXPR_BINARY, .as.binary = {'-', expr_num(0), x}};
  return e;
}

double eval(const struct expr *e, double x) {
  if (!e)
    return 0;
  switch (e->kind) {
  case EXPR_NUM:
    return e->as.num;
  case EXPR_VAR:
    return x;
  case EXPR_BINARY: {
    double l = eval(e->as.binary.lhs, x), r = eval(e->as.binary.rhs, x);
    switch (e->as.binary.op) {
    case '+': return l + r;
    case '-': return l - r;
    case '*': return l * r;
    default: return l / r;
    }
  }
  case EXPR_CALL: {
    double s = 0;
    for (size_t i = 0; i < e->as.call.argc; i++)
      s += eval(e->as.call.args[i], x);
    return s;
  }
  }
  return 0;
}

/* Constant folding, in place. */
void fold(struct expr *e) {
  if (!e || e->kind != EXPR_BINARY)
    return;
  fold(e->as.binary.lhs);
  fold(e->as.binary.rhs);
  if (!e->as.binary.lhs || e->as.binary.lhs->kind != EXPR_NUM ||
      !e->as.binary.rhs || e->as.binary.rhs->kind != EXPR_NUM)
    return;
  double v = eval(e, 0);
  expr_free(e->as.binary.lhs);
  expr_free(e->as.binary.rhs);
  e->kind = EXPR_NUM;
  e->as.num = v;
}

int main(void) {
  struct expr *e = expr_binary('+', expr_num(1), expr_binary('*', expr_num(2), expr_var("x")));
  if (!e)
    return 1;
  fold(e);
  printf("%g\n", eval(e, 21));
  e = expr_neg(e);
  printf("%g\n", eval(e, 21));
  expr_free(e);
  return 0;
}
