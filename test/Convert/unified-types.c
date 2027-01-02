// Type inference for a small language, with types that refer to each other
// in a pool and scopes on the frame.
// RUN: %convert %s
#include <ctype.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct node node;
struct node {
  enum { N_INT, N_BOOL, N_NAME, N_FN, N_CALL, N_LET, N_IF } kind;
  char *name;
  node *kid[3];
};
typedef struct ty ty;
struct ty {
  enum { T_INT, T_BOOL, T_FN, T_VAR } kind;
  int id;
  ty *arg, *res; /* T_FN */
  ty *is;        /* T_VAR, when it is known */
  ty *all;       /* every type, to release them */
};
struct scope {
  const char *name;
  ty *type;
  const struct scope *up;
};
struct checker {
  ty *all;
  int vars;
  char error[80];
};
struct parser {
  const char *at;
  bool bad;
};

static node *node_new(int kind, char *name, node *a, node *b, node *c) {
  node *n = malloc(sizeof *n);
  if (!n)
    abort();
  *n = (node){.kind = kind, .name = name, .kid = {a, b, c}};
  return n;
}
static void node_free(node *n) {
  if (!n)
    return;
  for (int i = 0; i < 3; i++)
    node_free(n->kid[i]);
  free(n->name);
  free(n);
}
static char *ident(struct parser *p) {
  while (*p->at == ' ')
    p->at++;
  size_t n = 0;
  while (isalnum((unsigned char)p->at[n]))
    n++;
  if (!n)
    return NULL;
  char *s = strndup(p->at, n);
  p->at += n;
  return s;
}
static bool sign(struct parser *p, char c) {
  while (*p->at == ' ')
    p->at++;
  if (*p->at != c)
    return false;
  p->at++;
  return true;
}
static node *parse(struct parser *p) {
  if (sign(p, '(')) {
    node *f = parse(p);
    while (!p->bad && !sign(p, ')'))
      f = node_new(N_CALL, NULL, f, parse(p), NULL);
    return f;
  }
  char *word = ident(p);
  if (!word) {
    p->bad = true;
    return NULL;
  }
  if (isdigit((unsigned char)*word))
    return node_new(N_INT, word, NULL, NULL, NULL);
  if (strcmp(word, "yes") == 0 || strcmp(word, "no") == 0)
    return node_new(N_BOOL, word, NULL, NULL, NULL);
  if (strcmp(word, "fn") == 0) {
    free(word);
    char *name = ident(p);
    return node_new(N_FN, name, parse(p), NULL, NULL);
  }
  if (strcmp(word, "let") == 0) {
    free(word);
    char *name = ident(p);
    node *value = parse(p);
    return node_new(N_LET, name, value, parse(p), NULL);
  }
  if (strcmp(word, "if") == 0) {
    free(word);
    node *c = parse(p);
    node *a = parse(p);
    return node_new(N_IF, NULL, c, a, parse(p));
  }
  return node_new(N_NAME, word, NULL, NULL, NULL);
}
static ty *ty_new(struct checker *c, int kind, ty *arg, ty *res) {
  ty *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  t->kind = kind;
  t->arg = arg;
  t->res = res;
  if (kind == T_VAR)
    t->id = c->vars++;
  t->all = c->all;
  c->all = t;
  return t;
}
static ty *real(ty *t) {
  while (t->kind == T_VAR && t->is)
    t = t->is;
  return t;
}
static void show(const ty *t, char *out, size_t n) {
  while (t->kind == T_VAR && t->is)
    t = t->is;
  if (t->kind == T_FN) {
    char a[40], b[40];
    show(t->arg, a, sizeof a);
    show(t->res, b, sizeof b);
    snprintf(out, n, "(%s->%s)", a, b);
  } else if (t->kind == T_VAR) {
    snprintf(out, n, "'%c", 'a' + t->id % 26);
  } else {
    snprintf(out, n, "%s", t->kind == T_INT ? "int" : "bool");
  }
}
static bool inside(const ty *v, ty *t) {
  t = real(t);
  return t == v ||
         (t->kind == T_FN && (inside(v, t->arg) || inside(v, t->res)));
}
static bool unify(struct checker *c, ty *a, ty *b) {
  a = real(a);
  b = real(b);
  if (a == b)
    return true;
  if (a->kind == T_VAR && !inside(a, b)) {
    a->is = b;
    return true;
  }
  if (b->kind == T_VAR)
    return a->kind == T_VAR ? false : unify(c, b, a);
  if (a->kind == T_FN && b->kind == T_FN)
    return unify(c, a->arg, b->arg) && unify(c, a->res, b->res);
  if (a->kind == b->kind && a->kind != T_VAR)
    return true;
  if (!c->error[0]) {
    char x[30], y[30];
    show(a, x, sizeof x);
    show(b, y, sizeof y);
    snprintf(c->error, sizeof c->error, "%s is not %s", x, y);
  }
  return false;
}
static ty *infer(struct checker *c, const node *n, const struct scope *env) {
  if (!n)
    return NULL;
  switch (n->kind) {
  case N_INT:
    return ty_new(c, T_INT, NULL, NULL);
  case N_BOOL:
    return ty_new(c, T_BOOL, NULL, NULL);
  case N_NAME:
    for (; env; env = env->up)
      if (strcmp(env->name, n->name) == 0)
        return env->type;
    snprintf(c->error, sizeof c->error, "no '%s'", n->name);
    return NULL;
  case N_FN: {
    struct scope in = {n->name, ty_new(c, T_VAR, NULL, NULL), env};
    ty *res = infer(c, n->kid[0], &in);
    return res ? ty_new(c, T_FN, in.type, res) : NULL;
  }
  case N_LET: {
    ty *value = infer(c, n->kid[0], env);
    if (!value)
      return NULL;
    struct scope in = {n->name, value, env};
    return infer(c, n->kid[1], &in);
  }
  case N_IF: {
    ty *test = infer(c, n->kid[0], env);
    if (!test || !unify(c, test, ty_new(c, T_BOOL, NULL, NULL)))
      return NULL;
    ty *a = infer(c, n->kid[1], env), *b = infer(c, n->kid[2], env);
    return a && b && unify(c, a, b) ? a : NULL;
  }
  case N_CALL: {
    ty *f = infer(c, n->kid[0], env);
    ty *arg = f ? infer(c, n->kid[1], env) : NULL;
    if (!arg)
      return NULL;
    ty *res = ty_new(c, T_VAR, NULL, NULL);
    return unify(c, f, ty_new(c, T_FN, arg, res)) ? res : NULL;
  }
  }
  return NULL;
}
static void check(const char *text) {
  struct parser p = {text, false};
  node *n = parse(&p);
  if (p.bad || *p.at) {
    printf("%s: bad at %d\n", text, (int)(p.at - text));
    node_free(n);
    return;
  }
  struct checker c = {0};
  ty *plus = ty_new(&c, T_FN, ty_new(&c, T_INT, NULL, NULL),
                    ty_new(&c, T_FN, ty_new(&c, T_INT, NULL, NULL),
                           ty_new(&c, T_INT, NULL, NULL)));
  struct scope top = {"add", plus, NULL};
  const ty *t = infer(&c, n, &top);
  char out[80];
  if (t)
    show(t, out, sizeof out);
  printf("%s: %s\n", text, t ? out : c.error[0] ? c.error : "endless");
  while (c.all) {
    ty *dead = c.all;
    c.all = dead->all;
    free(dead);
  }
  node_free(n);
}

int main(void) {
  check("(add 1 2)");
  check("fn x x");
  check("fn f fn x (f (f x))");
  check("let twice fn f fn x (f (f x)) (twice (add 3))");
  check("if yes 1 no");
  check("(add 1 yes)");
  check("fn x (x x)");
  check("(add y)");
  check("(add 1");
  return 0;
}
