// Types of small functional programs: unification, and generalization at
// let.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { T_VAR, T_INT, T_BOOL, T_FUN } kind;
typedef struct type {
  kind k;
  int id;
  struct type *link;
  struct type *from, *to;
  struct type *made;
} type;
typedef struct {
  type *all;
  int next;
} types;

typedef enum { E_NAME, E_NUM, E_LAM, E_APP, E_LET } form;
typedef struct expr {
  form f;
  char *name;
  int value;
  struct expr *a, *b;
} expr;
typedef struct env {
  const char *name;
  type *t;
  bool general;
  const struct env *up;
} env;
typedef struct {
  const char *at;
  bool bad;
} parser;

static type *make(types *ts, kind k, type *from, type *to) {
  type *t = calloc(1, sizeof *t);
  if (!t)
    exit(1);
  t->k = k;
  t->from = from;
  t->to = to;
  if (k == T_VAR)
    t->id = ts->next++;
  t->made = ts->all;
  ts->all = t;
  return t;
}
static type *find(type *t) {
  while (t->k == T_VAR && t->link)
    t = t->link;
  return t;
}
static bool occurs(type *v, type *t) {
  t = find(t);
  if (t == v)
    return true;
  return t->k == T_FUN && (occurs(v, t->from) || occurs(v, t->to));
}
static bool unify(type *a, type *b) {
  a = find(a);
  b = find(b);
  if (a == b)
    return true;
  if (a->k == T_VAR) {
    if (occurs(a, b))
      return false;
    a->link = b;
    return true;
  }
  if (b->k == T_VAR)
    return unify(b, a);
  if (a->k != b->k)
    return false;
  return a->k != T_FUN || (unify(a->from, b->from) && unify(a->to, b->to));
}
static bool free_in(const env *e, type *v) {
  for (; e; e = e->up)
    if (!e->general && occurs(v, e->t))
      return true;
  return false;
}
typedef struct copied {
  type *from, *to;
  struct copied *next;
} copied;
static type *instance(types *ts, type *t, const env *e, copied **seen) {
  t = find(t);
  if (t->k == T_FUN) {
    type *from = instance(ts, t->from, e, seen);
    return make(ts, T_FUN, from, instance(ts, t->to, e, seen));
  }
  if (t->k != T_VAR || free_in(e, t))
    return t;
  for (copied *c = *seen; c; c = c->next)
    if (c->from == t)
      return c->to;
  copied *c = malloc(sizeof *c);
  if (!c)
    exit(1);
  c->from = t;
  c->to = make(ts, T_VAR, NULL, NULL);
  c->next = *seen;
  *seen = c;
  return c->to;
}
static type *infer(types *ts, const expr *x, const env *e) {
  switch (x->f) {
  case E_NUM:
    return make(ts, T_INT, NULL, NULL);
  case E_NAME:
    for (const env *at = e; at; at = at->up)
      if (!strcmp(at->name, x->name)) {
        if (!at->general)
          return at->t;
        copied *seen = NULL;
        type *t = instance(ts, at->t, at->up, &seen);
        while (seen) {
          copied *next = seen->next;
          free(seen);
          seen = next;
        }
        return t;
      }
    return NULL;
  case E_LAM: {
    env inner = {x->name, make(ts, T_VAR, NULL, NULL), false, e};
    type *body = infer(ts, x->a, &inner);
    return body ? make(ts, T_FUN, inner.t, body) : NULL;
  }
  case E_APP: {
    type *f = infer(ts, x->a, e);
    type *arg = f ? infer(ts, x->b, e) : NULL;
    if (!arg)
      return NULL;
    type *result = make(ts, T_VAR, NULL, NULL);
    return unify(f, make(ts, T_FUN, arg, result)) ? result : NULL;
  }
  case E_LET: {
    type *t = infer(ts, x->a, e);
    if (!t)
      return NULL;
    env inner = {x->name, t, true, e};
    return infer(ts, x->b, &inner);
  }
  }
  return NULL;
}
static void show(type *t, bool left, const type **names, int *n) {
  t = find(t);
  switch (t->k) {
  case T_INT:
    printf("int");
    break;
  case T_BOOL:
    printf("bool");
    break;
  case T_FUN:
    if (left)
      printf("(");
    show(t->from, true, names, n);
    printf(" -> ");
    show(t->to, false, names, n);
    if (left)
      printf(")");
    break;
  case T_VAR: {
    int i = 0;
    while (i < *n && names[i] != t)
      i++;
    if (i == *n && *n < 26)
      names[(*n)++] = t;
    printf("%c", 'a' + i);
    break;
  }
  }
}
static void skip(parser *p) {
  while (isspace((unsigned char)*p->at))
    p->at++;
}
static char *word(parser *p) {
  skip(p);
  const char *start = p->at;
  while (isalpha((unsigned char)*p->at))
    p->at++;
  if (p->at == start) {
    p->bad = true;
    return strdup("?");
  }
  return strndup(start, (size_t)(p->at - start));
}
static bool accept(parser *p, const char *text) {
  skip(p);
  size_t n = strlen(text);
  if (strncmp(p->at, text, n))
    return false;
  if (isalpha((unsigned char)*text) && isalpha((unsigned char)p->at[n]))
    return false;
  p->at += n;
  return true;
}
static expr *node(form f, char *name, expr *a, expr *b) {
  expr *x = calloc(1, sizeof *x);
  if (!x)
    exit(1);
  x->f = f;
  x->name = name;
  x->a = a;
  x->b = b;
  return x;
}
static expr *parse(parser *p);
static expr *atom(parser *p) {
  skip(p);
  if (isdigit((unsigned char)*p->at)) {
    expr *x = node(E_NUM, NULL, NULL, NULL);
    while (isdigit((unsigned char)*p->at))
      x->value = 10 * x->value + *p->at++ - '0';
    return x;
  }
  if (accept(p, "(")) {
    expr *x = parse(p);
    if (!accept(p, ")"))
      p->bad = true;
    return x;
  }
  return node(E_NAME, word(p), NULL, NULL);
}
static expr *parse(parser *p) {
  if (accept(p, "fun")) {
    char *name = word(p);
    if (!accept(p, "=>"))
      p->bad = true;
    return node(E_LAM, name, parse(p), NULL);
  }
  if (accept(p, "let")) {
    char *name = word(p);
    if (!accept(p, "="))
      p->bad = true;
    expr *value = parse(p);
    if (!accept(p, "in"))
      p->bad = true;
    return node(E_LET, name, value, parse(p));
  }
  expr *x = atom(p);
  for (skip(p); isalnum((unsigned char)*p->at) || *p->at == '('; skip(p)) {
    if (!strncmp(p->at, "in", 2) && !isalpha((unsigned char)p->at[2]))
      break;
    x = node(E_APP, NULL, x, atom(p));
  }
  return x;
}
static void drop(expr *x) {
  if (!x)
    return;
  drop(x->a);
  drop(x->b);
  free(x->name);
  free(x);
}
static void clear(types *ts) {
  while (ts->all) {
    type *t = ts->all;
    ts->all = t->made;
    free(t);
  }
}
static void check(const char *text) {
  parser p = {text, false};
  expr *x = parse(&p);
  printf("%s : ", text);
  if (p.bad || *p.at) {
    printf("syntax error\n");
  } else {
    types ts = {0};
    type *i = make(&ts, T_INT, NULL, NULL);
    env plus = {"add", make(&ts, T_FUN, i, make(&ts, T_FUN, i, i)), false,
                NULL};
    type *t = infer(&ts, x, &plus);
    const type *names[26];
    int n = 0;
    if (t)
      show(t, false, names, &n);
    else
      printf("no type");
    printf("\n");
    clear(&ts);
  }
  drop(x);
}
int main(void) {
  check("fun x => x");
  check("fun f => fun g => fun x => f (g x)");
  check("let id = fun x => x in id id 3");
  check("(fun id => id id) (fun x => x)");
  check("fun x => add x (x 1)");
  check("let twice = fun f => fun x => f (f x) in twice (add 2)");
  check("fun x => let y = x in y");
  check("let in 3");
  check("fun x => x x");
  return 0;
}
