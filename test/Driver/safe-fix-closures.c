// A small language with functions, in several files: an expression tree and
// values, which are tagged unions, and counted environments (RFC 0054,
// amendment 62).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/ast.c %t/main.c %t/parse.c %t/value.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/value.h --check-prefix=VALUE_H
// RUN: %weavec_cc -O1 -fno-weavec %t/ast.c %t/main.c %t/parse.c %t/value.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/ast.c %t/main.c %t/parse.c %t/value.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}3{{$}}
// OUT-NEXT: {{^}}42{{$}}
// OUT-NEXT: {{^}}3.6288e+06{{$}}
// OUT-NEXT: {{^}}81{{$}}
// OUT-NEXT: {{^}}line 1: no such function{{$}}
// OUT-NEXT: {{^}}nothing{{$}}
// OUT-NEXT: {{^}}line 1: no such name{{$}}
// OUT-NEXT: {{^}}line 1: numbers are expected{{$}}
// OUT-NEXT: {{^}}nothing{{$}}
// OUT-NEXT: {{^}}error 1: ')' is expected near ''{{$}}
// OUT-NEXT: {{^}}error 1: a name is expected near '2) a'{{$}}
// OUT-NEXT: {{^}}error 1: ',' is expected near '3)'{{$}}
// OUT-NEXT: {{^}}error 1: 'else' is expected near ''{{$}}
// OUT-NEXT: {{^}}error 1: 'let' is not finished near 'a'{{$}}
// OUT-NEXT: {{^}}error 2: an expression is expected near '+ 2'{{$}}
// OUT-NEXT: {{^}}a function{{$}}
// OUT-NEXT: {{^}}error 1: the end is expected near '2'{{$}}
// OUT-NEXT: {{^}}0 left{{$}}
// VALUE_H: double num WEAVEC_WHEN(V_NUM);
// VALUE_H: } WEAVEC_WHEN(V_FN);
// VALUE_H-NEXT: } WEAVEC_TAGGED_BY(kind);
// VALUE_H: void value_drop(value *WEAVEC_DROPS v);
//--- ast.h
#ifndef AST_H
#define AST_H
#include <stdbool.h>
#include <stddef.h>
typedef enum { K_NUM, K_VAR, K_BIN, K_CALL, K_FN, K_IF, K_LET } kind;
typedef struct expr {
  kind kind;
  int line;
  union {
    double num;
    char *var;
    struct {
      char op;
      struct expr *left, *right;
    } bin;
    struct {
      struct expr *callee;
      struct expr **args;
      size_t n;
    } call;
    struct {
      char **params;
      size_t n;
      struct expr *body;
    } fn;
    struct {
      struct expr *cond, *then, *other;
    } iff;
    struct {
      char *name;
      struct expr *value, *body;
    } let;
  } as;
} expr;
expr *expr_num(int line, double v);
expr *expr_var(int line, const char *name, size_t n);
expr *expr_bin(int line, char op, expr *l, expr *r);
expr *expr_call(int line, expr *callee, expr **args, size_t n);
expr *expr_fn(int line, char **params, size_t n, expr *body);
expr *expr_if(int line, expr *c, expr *t, expr *e);
expr *expr_let(int line, char *name, expr *value, expr *body);
void expr_free(expr *e);
#endif
//--- parse.h
#ifndef PARSE_H
#define PARSE_H
#include "ast.h"
expr *parse(const char *text, char *why, size_t size);
#endif
//--- value.h
#ifndef VALUE_H
#define VALUE_H
#include "ast.h"
typedef struct env env;
typedef struct value {
  enum { V_NUM, V_FN, V_BAD } kind;
  union {
    double num;
    struct {
      const expr *fn;
      env *closure;
    };
  };
} value;
struct env {
  int refs;
  const char *name;
  value value;
  env *up;
};
env *env_bind(env *up, const char *name, value v);
env *env_keep(env *e);
void env_drop(env *e);
value value_copy(const value *v);
void value_drop(value *v);
value eval(const expr *e, env *in);
extern int envs_alive;
#endif
//--- ast.c
#include "ast.h"
#include <stdlib.h>
#include <string.h>
static expr *make(kind k, int line) {
  expr *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->kind = k;
  e->line = line;
  return e;
}
expr *expr_num(int line, double v) {
  expr *e = make(K_NUM, line);
  e->as.num = v;
  return e;
}
expr *expr_var(int line, const char *name, size_t n) {
  expr *e = make(K_VAR, line);
  e->as.var = strndup(name, n);
  return e;
}
expr *expr_bin(int line, char op, expr *l, expr *r) {
  expr *e = make(K_BIN, line);
  e->as.bin.op = op;
  e->as.bin.left = l;
  e->as.bin.right = r;
  return e;
}
expr *expr_call(int line, expr *callee, expr **args, size_t n) {
  expr *e = make(K_CALL, line);
  e->as.call.callee = callee;
  e->as.call.args = args;
  e->as.call.n = n;
  return e;
}
expr *expr_fn(int line, char **params, size_t n, expr *body) {
  expr *e = make(K_FN, line);
  e->as.fn.params = params;
  e->as.fn.n = n;
  e->as.fn.body = body;
  return e;
}
expr *expr_if(int line, expr *c, expr *t, expr *o) {
  expr *e = make(K_IF, line);
  e->as.iff.cond = c;
  e->as.iff.then = t;
  e->as.iff.other = o;
  return e;
}
expr *expr_let(int line, char *name, expr *value, expr *body) {
  expr *e = make(K_LET, line);
  e->as.let.name = name;
  e->as.let.value = value;
  e->as.let.body = body;
  return e;
}
void expr_free(expr *e) {
  if (!e)
    return;
  switch (e->kind) {
  case K_NUM:
    break;
  case K_VAR:
    free(e->as.var);
    break;
  case K_BIN:
    expr_free(e->as.bin.left);
    expr_free(e->as.bin.right);
    break;
  case K_CALL:
    expr_free(e->as.call.callee);
    for (size_t i = 0; i < e->as.call.n; i++)
      expr_free(e->as.call.args[i]);
    free(e->as.call.args);
    break;
  case K_FN:
    for (size_t i = 0; i < e->as.fn.n; i++)
      free(e->as.fn.params[i]);
    free(e->as.fn.params);
    expr_free(e->as.fn.body);
    break;
  case K_IF:
    expr_free(e->as.iff.cond);
    expr_free(e->as.iff.then);
    expr_free(e->as.iff.other);
    break;
  case K_LET:
    free(e->as.let.name);
    expr_free(e->as.let.value);
    expr_free(e->as.let.body);
    break;
  }
  free(e);
}
//--- main.c
#include "parse.h"
#include "value.h"
#include <stdio.h>
#include <stdlib.h>
int main(void) {
  static const char *programs[] = {
      "1 + 2 * 3 - 4",
      "let add = fn(a) fn(b) a + b in let inc = add(1) in inc(41)",
      "let fix = fn(self, n) if n < 2 then 1 else n * self(self, n - 1) in "
      "fix(fix, 10)",
      "let twice = fn(f, x) f(f(x)) in twice(fn(n) n * n, 3)",
      "let x = 1 in let x = x + 1 in x(2)",
      "let x = 1 in y + x",
      "(1 + 2",
      "fn(a, 2) a",
      "f(1, 2 3)",
      "if 1 then 2",
      "let a = in a",
      "1 + \n + 2",
      "fn(a) a",
      "1 2",
  };
  for (size_t i = 0; i < sizeof programs / sizeof *programs; i++) {
    char why[80] = "";
    expr *e = parse(programs[i], why, sizeof why);
    if (!e) {
      printf("error %s\n", why);
      continue;
    }
    value v = eval(e, NULL);
    if (v.kind == V_NUM)
      printf("%g\n", v.num);
    else
      puts(v.kind == V_FN ? "a function" : "nothing");
    value_drop(&v);
    expr_free(e);
  }
  printf("%d left\n", envs_alive);
  return 0;
}
//--- parse.c
#include "parse.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct parser {
  const char *at;
  int line;
  char *why;
  size_t size;
  bool failed;
} parser;
static void skip(parser *p) {
  while (isspace((unsigned char)*p->at)) {
    if (*p->at == '\n')
      p->line++;
    p->at++;
  }
}
static expr *fail(parser *p, const char *what) {
  if (!p->failed)
    snprintf(p->why, p->size, "%d: %s near '%.8s'", p->line, what, p->at);
  p->failed = true;
  return NULL;
}
static bool take(parser *p, const char *s) {
  skip(p);
  size_t n = strlen(s);
  if (strncmp(p->at, s, n) != 0 ||
      (isalpha((unsigned char)*s) && isalnum((unsigned char)p->at[n])))
    return false;
  p->at += n;
  return true;
}
static char *name(parser *p) {
  skip(p);
  size_t n = 0;
  while (isalnum((unsigned char)p->at[n]))
    n++;
  if (n == 0 || isdigit((unsigned char)*p->at)) {
    fail(p, "a name is expected");
    return NULL;
  }
  char *s = strndup(p->at, n);
  p->at += n;
  return s;
}
static expr *expression(parser *p, int level);
static expr *function(parser *p) {
  int line = p->line;
  char **params = NULL;
  size_t n = 0;
  if (!take(p, "("))
    return fail(p, "'(' is expected");
  while (!take(p, ")")) {
    if (n && !take(p, ",")) {
      fail(p, "',' is expected");
      goto bad;
    }
    char *each = name(p);
    if (!each)
      goto bad;
    char **more = realloc(params, (n + 1) * sizeof *more);
    if (!more) {
      free(each);
      goto bad;
    }
    params = more;
    params[n++] = each;
  }
  expr *body = expression(p, 0);
  if (body)
    return expr_fn(line, params, n, body);
bad:
  for (size_t i = 0; i < n; i++)
    free(params[i]);
  free(params);
  return NULL;
}
static expr *primary(parser *p) {
  skip(p);
  int line = p->line;
  if (isdigit((unsigned char)*p->at)) {
    char *end;
    double v = strtod(p->at, &end);
    p->at = end;
    return expr_num(line, v);
  }
  if (take(p, "(")) {
    expr *e = expression(p, 0);
    if (e && !take(p, ")")) {
      expr_free(e);
      return fail(p, "')' is expected");
    }
    return e;
  }
  if (take(p, "fn"))
    return function(p);
  if (take(p, "if")) {
    expr *c = expression(p, 0);
    if (!c)
      return NULL;
    if (!take(p, "then")) {
      expr_free(c);
      return fail(p, "'then' is expected");
    }
    expr *t = expression(p, 0);
    expr *e = t && take(p, "else") ? expression(p, 0) : NULL;
    if (!t || !e) {
      expr_free(c);
      expr_free(t);
      return fail(p, "'else' is expected");
    }
    return expr_if(line, c, t, e);
  }
  if (take(p, "let")) {
    char *n = name(p);
    if (!n)
      return NULL;
    expr *v = take(p, "=") ? expression(p, 0) : NULL;
    expr *b = v && take(p, "in") ? expression(p, 0) : NULL;
    if (!b) {
      free(n);
      expr_free(v);
      return fail(p, "'let' is not finished");
    }
    return expr_let(line, n, v, b);
  }
  const char *from = p->at;
  size_t n = 0;
  while (isalnum((unsigned char)from[n]))
    n++;
  if (n == 0)
    return fail(p, "an expression is expected");
  p->at += n;
  return expr_var(line, from, n);
}
static expr *calls(parser *p) {
  expr *e = primary(p);
  while (e && take(p, "(")) {
    expr **args = NULL;
    size_t n = 0;
    int line = p->line;
    while (!take(p, ")")) {
      expr *a =
          n && !take(p, ",") ? fail(p, "',' is expected") : expression(p, 0);
      expr **more = a ? realloc(args, (n + 1) * sizeof *more) : NULL;
      if (!more) {
        expr_free(a);
        for (size_t i = 0; i < n; i++)
          expr_free(args[i]);
        free(args);
        expr_free(e);
        return NULL;
      }
      args = more;
      args[n++] = a;
    }
    e = expr_call(line, e, args, n);
  }
  return e;
}
static int binds(char op) {
  switch (op) {
  case '<':
    return 1;
  case '+':
  case '-':
    return 2;
  case '*':
    return 3;
  default:
    return 0;
  }
}
static expr *expression(parser *p, int level) {
  expr *left = calls(p);
  while (left) {
    skip(p);
    char op = *p->at;
    int binding = binds(op);
    if (binding <= level)
      break;
    int line = p->line;
    p->at++;
    expr *right = expression(p, binding);
    if (!right) {
      expr_free(left);
      return NULL;
    }
    left = expr_bin(line, op, left, right);
  }
  return left;
}
expr *parse(const char *text, char *why, size_t size) {
  parser p = {.at = text, .line = 1, .why = why, .size = size};
  expr *e = expression(&p, 0);
  skip(&p);
  if (e && *p.at) {
    expr_free(e);
    return fail(&p, "the end is expected");
  }
  return e;
}
//--- value.c
#include "value.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int envs_alive;
env *env_bind(env *up, const char *name, value v) {
  env *e = malloc(sizeof *e);
  if (!e)
    abort();
  e->refs = 1;
  e->name = name;
  e->value = v;
  e->up = env_keep(up);
  envs_alive++;
  return e;
}
env *env_keep(env *e) {
  if (e)
    e->refs++;
  return e;
}
void env_drop(env *e) {
  if (!e || --e->refs > 0)
    return;
  value_drop(&e->value);
  env_drop(e->up);
  free(e);
  envs_alive--;
}
value value_copy(const value *v) {
  value c = *v;
  if (c.kind == V_FN)
    c.closure = env_keep(v->closure);
  return c;
}
void value_drop(value *v) {
  if (v->kind == V_FN)
    env_drop(v->closure);
  v->kind = V_BAD;
}
static value number(double d) {
  value v = {.kind = V_NUM, .num = d};
  return v;
}
static value bad(int line, const char *why) {
  printf("line %d: %s\n", line, why);
  return (value){.kind = V_BAD};
}
value eval(const expr *e, env *in) {
  switch (e->kind) {
  case K_NUM:
    return number(e->as.num);
  case K_VAR:
    for (const env *at = in; at; at = at->up)
      if (strcmp(at->name, e->as.var) == 0)
        return value_copy(&at->value);
    return bad(e->line, "no such name");
  case K_BIN: {
    value l = eval(e->as.bin.left, in);
    value r = eval(e->as.bin.right, in);
    if (l.kind != V_NUM || r.kind != V_NUM) {
      value_drop(&l);
      value_drop(&r);
      return bad(e->line, "numbers are expected");
    }
    switch (e->as.bin.op) {
    case '+':
      return number(l.num + r.num);
    case '-':
      return number(l.num - r.num);
    case '*':
      return number(l.num * r.num);
    default:
      return number(l.num < r.num);
    }
  }
  case K_FN:
    return (value){.kind = V_FN, .fn = e, .closure = env_keep(in)};
  case K_IF: {
    value c = eval(e->as.iff.cond, in);
    bool yes = c.kind == V_NUM && c.num != 0;
    value_drop(&c);
    return eval(yes ? e->as.iff.then : e->as.iff.other, in);
  }
  case K_LET: {
    env *inner = env_bind(in, e->as.let.name, eval(e->as.let.value, in));
    value v = eval(e->as.let.body, inner);
    env_drop(inner);
    return v;
  }
  case K_CALL: {
    value f = eval(e->as.call.callee, in);
    if (f.kind != V_FN || f.fn->as.fn.n != e->as.call.n) {
      value_drop(&f);
      return bad(e->line, "no such function");
    }
    env *inner = env_keep(f.closure);
    for (size_t i = 0; i < e->as.call.n; i++) {
      env *next =
          env_bind(inner, f.fn->as.fn.params[i], eval(e->as.call.args[i], in));
      env_drop(inner);
      inner = next;
    }
    value v = eval(f.fn->as.fn.body, inner);
    env_drop(inner);
    value_drop(&f);
    return v;
  }
  }
  return bad(e->line, "no such expression");
}
