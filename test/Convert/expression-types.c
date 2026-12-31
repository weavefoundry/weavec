// An expression language: a Pratt parser that recovers from errors, and a type
// checker with nested scopes over a tagged tree.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef enum { T_INT, T_BOOL, T_STR, T_ERR } Type;
typedef enum { E_NUM, E_STR, E_VAR, E_BIN, E_NOT, E_COND, E_CALL } Kind;
typedef struct Expr {
  Kind kind;
  int column;
  union {
    long number;
    char *text;
    struct {
      char op;
      struct Expr *left, *right;
    } bin;
    struct Expr *inner;
    struct {
      struct Expr *test, *yes, *no;
    } cond;
    struct {
      char *name;
      struct Expr **args;
      int count;
    } call;
  } u;
} Expr;
typedef struct Symbol {
  char *name;
  Type type;
  struct Symbol *next;
} Symbol;
typedef struct Scope {
  Symbol *symbols;
  const struct Scope *outer;
} Scope;
typedef struct {
  const char *source, *at;
  bool failed;
  char message[64];
} Parser;
static Expr *expression(Parser *p, int level);
static void skip(Parser *p) {
  while (isspace((unsigned char)*p->at))
    p->at++;
}
static bool take(Parser *p, char c) {
  skip(p);
  if (*p->at != c)
    return false;
  p->at++;
  return true;
}
static void fail(Parser *p, const char *what) {
  if (p->failed)
    return;
  p->failed = true;
  snprintf(p->message, sizeof p->message, "%d: %s", (int)(p->at - p->source),
           what);
}
static Expr *node(Parser *p, Kind kind) {
  Expr *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->kind = kind;
  e->column = (int)(p->at - p->source);
  return e;
}
static char *word(const char *from, const char *to) {
  size_t n = (size_t)(to - from);
  char *s = malloc(n + 1);
  if (!s)
    abort();
  memcpy(s, from, n);
  s[n] = '\0';
  return s;
}
static void expr_free(Expr *e) {
  if (!e)
    return;
  switch (e->kind) {
  case E_NUM:
    break;
  case E_STR:
  case E_VAR:
    free(e->u.text);
    break;
  case E_BIN:
    expr_free(e->u.bin.left);
    expr_free(e->u.bin.right);
    break;
  case E_NOT:
    expr_free(e->u.inner);
    break;
  case E_COND:
    expr_free(e->u.cond.test);
    expr_free(e->u.cond.yes);
    expr_free(e->u.cond.no);
    break;
  case E_CALL:
    free(e->u.call.name);
    for (int i = 0; i < e->u.call.count; i++)
      expr_free(e->u.call.args[i]);
    free(e->u.call.args);
    break;
  }
  free(e);
}
static Expr *primary(Parser *p) {
  skip(p);
  if (isdigit((unsigned char)*p->at)) {
    Expr *e = node(p, E_NUM);
    while (isdigit((unsigned char)*p->at))
      e->u.number = e->u.number * 10 + (*p->at++ - '0');
    return e;
  }
  if (*p->at == '"') {
    const char *from = ++p->at;
    while (*p->at && *p->at != '"')
      p->at++;
    Expr *e = node(p, E_STR);
    e->u.text = word(from, p->at);
    if (*p->at)
      p->at++;
    else
      fail(p, "open string");
    return e;
  }
  if (isalpha((unsigned char)*p->at)) {
    const char *from = p->at;
    Expr *e = node(p, E_VAR);
    while (isalnum((unsigned char)*p->at))
      p->at++;
    char *name = word(from, p->at);
    if (!take(p, '(')) {
      e->u.text = name;
      return e;
    }
    e->kind = E_CALL;
    e->u.call.name = name;
    e->u.call.args = NULL;
    e->u.call.count = 0;
    while (!take(p, ')')) {
      Expr **args =
          realloc(e->u.call.args, sizeof *args * (size_t)(e->u.call.count + 1));
      if (!args)
        abort();
      e->u.call.args = args;
      args[e->u.call.count++] = expression(p, 0);
      if (!take(p, ',') && *p->at != ')') {
        fail(p, "expected ')'");
        break;
      }
    }
    return e;
  }
  if (take(p, '!')) {
    Expr *e = node(p, E_NOT);
    e->u.inner = primary(p);
    return e;
  }
  if (take(p, '(')) {
    Expr *e = expression(p, 0);
    if (!take(p, ')'))
      fail(p, "expected ')'");
    return e;
  }
  fail(p, "expected a value");
  return node(p, E_NUM);
}
static int level_of(char c) {
  return c == '?'               ? 1
         : c == '=' || c == '<' ? 2
         : c == '+' || c == '-' ? 3
         : c == '*'             ? 4
                                : 0;
}
static Expr *expression(Parser *p, int level) {
  Expr *left = primary(p);
  for (;;) {
    skip(p);
    char op = *p->at;
    int mine = level_of(op);
    if (mine == 0 || mine <= level || p->failed)
      return left;
    p->at++;
    if (op == '?') {
      Expr *e = node(p, E_COND);
      e->u.cond.test = left;
      e->u.cond.yes = expression(p, 0);
      if (!take(p, ':'))
        fail(p, "expected ':'");
      e->u.cond.no = expression(p, 0);
      left = e;
      continue;
    }
    Expr *e = node(p, E_BIN);
    e->u.bin.op = op;
    e->u.bin.left = left;
    e->u.bin.right = expression(p, mine);
    left = e;
  }
}
static void define(Scope *s, const char *name, Type type) {
  Symbol *y = malloc(sizeof *y);
  if (!y)
    abort();
  *y = (Symbol){.name = strdup(name), .type = type, .next = s->symbols};
  s->symbols = y;
}
static const Symbol *lookup(const Scope *s, const char *name) {
  for (; s; s = s->outer)
    for (const Symbol *y = s->symbols; y; y = y->next)
      if (!strcmp(y->name, name))
        return y;
  return NULL;
}
static void leave(Scope *s) {
  while (s->symbols) {
    Symbol *y = s->symbols;
    s->symbols = y->next;
    free(y->name);
    free(y);
  }
}
static Type check(const Scope *s, const Expr *e) {
  switch (e->kind) {
  case E_NUM:
    return T_INT;
  case E_STR:
    return T_STR;
  case E_VAR: {
    const Symbol *y = lookup(s, e->u.text);
    if (!y)
      printf("  %d: '%s' is not declared\n", e->column, e->u.text);
    return y ? y->type : T_ERR;
  }
  case E_NOT:
    return check(s, e->u.inner) == T_BOOL ? T_BOOL : T_ERR;
  case E_BIN: {
    Type a = check(s, e->u.bin.left), b = check(s, e->u.bin.right);
    if (a == T_ERR || b == T_ERR)
      return T_ERR;
    if (a != b || (e->u.bin.op != '=' && e->u.bin.op != '+' && a != T_INT)) {
      printf("  %d: bad operands of '%c'\n", e->column, e->u.bin.op);
      return T_ERR;
    }
    return e->u.bin.op == '=' || e->u.bin.op == '<' ? T_BOOL : a;
  }
  case E_COND: {
    Type yes = check(s, e->u.cond.yes), no = check(s, e->u.cond.no);
    return check(s, e->u.cond.test) != T_BOOL || yes != no ? T_ERR : yes;
  }
  case E_CALL: {
    Scope inner = {.outer = s};
    for (int i = 0; i < e->u.call.count; i++)
      check(&inner, e->u.call.args[i]);
    leave(&inner);
    return T_INT;
  }
  }
  return T_ERR;
}
int main(void) {
  static const char *const names[] = {"int", "bool", "str", "error"};
  static const char *const sources[] = {"1 + 2 * x",
                                        "x < 3 ? \"yes\" : name",
                                        "len(name, 1+\"a\") + 1",
                                        "!(x = 1) = y",
                                        "(1 + ",
                                        "f(1 2)",
                                        "\"open",
                                        "a ? 1 : 2"};
  Scope globals = {0}, locals = {.outer = &globals};
  define(&globals, "x", T_INT);
  define(&globals, "name", T_STR);
  define(&locals, "y", T_BOOL);
  for (size_t i = 0; i < sizeof sources / sizeof *sources; i++) {
    Parser p = {.source = sources[i], .at = sources[i]};
    Expr *e = expression(&p, 0);
    printf("%s\n", sources[i]);
    if (p.failed)
      printf("  %s\n", p.message);
    else
      printf("  %s\n", names[check(&locals, e)]);
    expr_free(e);
  }
  leave(&locals);
  leave(&globals);
}
