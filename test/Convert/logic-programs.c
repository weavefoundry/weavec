// Logic programs: terms and substitutions that branches share, by reference
// counts, and unification that extends a caller's.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum kind { VAR, NUM, PAIR, NIL };
struct term {
  enum kind kind;
  int refs;
  union {
    int var;
    long num;
    struct {
      struct term *car, *cdr;
    } pair;
  } u;
};
struct binding {
  int refs;
  int var;
  struct term *value;
  struct binding *rest;
};
static int live_terms, live_bindings;

static struct term *term_new(enum kind kind) {
  struct term *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  t->kind = kind;
  t->refs = 1;
  live_terms++;
  return t;
}
static struct term *term_ref(struct term *t) {
  t->refs++;
  return t;
}
static void term_drop(struct term *t) {
  if (--t->refs > 0)
    return;
  if (t->kind == PAIR) {
    term_drop(t->u.pair.car);
    term_drop(t->u.pair.cdr);
  }
  live_terms--;
  free(t);
}
static struct term *var(int n) {
  struct term *t = term_new(VAR);
  t->u.var = n;
  return t;
}
static struct term *num(long n) {
  struct term *t = term_new(NUM);
  t->u.num = n;
  return t;
}
static struct term *cons(struct term *a, struct term *b) {
  struct term *t = term_new(PAIR);
  t->u.pair.car = a;
  t->u.pair.cdr = b;
  return t;
}
static struct binding *bind(struct binding *rest, int v, struct term *value) {
  struct binding *b = calloc(1, sizeof *b);
  if (!b)
    abort();
  b->refs = 1;
  b->var = v;
  b->value = term_ref(value);
  b->rest = rest;
  live_bindings++;
  return b;
}
static struct binding *binding_ref(struct binding *b) {
  if (b)
    b->refs++;
  return b;
}
static void binding_drop(struct binding *b) {
  while (b && --b->refs == 0) {
    struct binding *rest = b->rest;
    term_drop(b->value);
    free(b);
    live_bindings--;
    b = rest;
  }
}
static struct term *walk(struct term *t, const struct binding *s) {
  while (t->kind == VAR) {
    const struct binding *b = s;
    while (b && b->var != t->u.var)
      b = b->rest;
    if (!b)
      return t;
    t = b->value;
  }
  return t;
}
static bool occurs(int v, struct term *t, const struct binding *s) {
  t = walk(t, s);
  if (t->kind == VAR)
    return t->u.var == v;
  return t->kind == PAIR &&
         (occurs(v, t->u.pair.car, s) || occurs(v, t->u.pair.cdr, s));
}
/* Extends *s, or leaves it with what it had learned so far. */
static bool unify(struct term *a, struct term *b, struct binding **s) {
  a = walk(a, *s);
  b = walk(b, *s);
  if (a->kind == VAR && b->kind == VAR && a->u.var == b->u.var)
    return true;
  if (a->kind == VAR) {
    if (occurs(a->u.var, b, *s))
      return false;
    *s = bind(*s, a->u.var, b);
    return true;
  }
  if (b->kind == VAR)
    return unify(b, a, s);
  if (a->kind != b->kind)
    return false;
  switch (a->kind) {
  case NUM:
    return a->u.num == b->u.num;
  case PAIR:
    return unify(a->u.pair.car, b->u.pair.car, s) &&
           unify(a->u.pair.cdr, b->u.pair.cdr, s);
  default:
    return true;
  }
}
static void print(struct term *t, const struct binding *s) {
  t = walk(t, s);
  switch (t->kind) {
  case VAR:
    printf("_%d", t->u.var);
    break;
  case NUM:
    printf("%ld", t->u.num);
    break;
  case NIL:
    printf("()");
    break;
  case PAIR:
    printf("(");
    for (;;) {
      print(t->u.pair.car, s);
      t = walk(t->u.pair.cdr, s);
      if (t->kind != PAIR)
        break;
      printf(" ");
    }
    if (t->kind != NIL) {
      printf(" . ");
      print(t, s);
    }
    printf(")");
  }
}
static int next_var = 100;
/* append(l, s, out): every way to split `out`. */
static int append(struct term *l, struct term *s, struct term *out,
                  struct binding *sub, struct term *show) {
  int answers = 0;
  struct binding *first = binding_ref(sub);
  struct term *nil = term_new(NIL);
  if (unify(l, nil, &first) && unify(s, out, &first)) {
    print(show, first);
    printf("\n");
    answers++;
  }
  term_drop(nil);
  binding_drop(first);

  struct binding *second = binding_ref(sub);
  struct term *a = var(next_var++), *d = var(next_var++),
              *res = var(next_var++);
  struct term *lp = cons(term_ref(a), term_ref(d)),
              *op = cons(term_ref(a), term_ref(res));
  if (unify(l, lp, &second) && unify(out, op, &second))
    answers += append(d, s, res, second, show);
  term_drop(lp);
  term_drop(op);
  term_drop(a);
  term_drop(d);
  term_drop(res);
  binding_drop(second);
  return answers;
}
static struct term *list(const long *v, int n) {
  struct term *t = term_new(NIL);
  while (n-- > 0)
    t = cons(num(v[n]), t);
  return t;
}
int main(void) {
  const long v[] = {1, 2, 3};
  struct term *out = list(v, 3), *x = var(0), *y = var(1);
  struct term *show = cons(term_ref(x), cons(term_ref(y), term_new(NIL)));
  int n = append(x, y, out, NULL, show);
  printf("%d answers\n", n);
  struct binding *s = NULL;
  struct term *loop = cons(num(1), term_ref(x));
  bool tied = unify(x, loop, &s);
  printf("circular: %s\n", tied ? "yes" : "no");
  binding_drop(s);
  term_drop(loop);
  term_drop(show);
  term_drop(out);
  term_drop(x);
  term_drop(y);
  printf("%d terms, %d bindings\n", live_terms, live_bindings);
  return 0;
}
