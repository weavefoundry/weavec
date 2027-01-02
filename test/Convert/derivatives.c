// Expressions as trees: parsed, differentiated by copies, and simplified in
// place.
// RUN: %convert %s
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { NUM, VAR, ADD, MUL, POW } kind;
typedef struct expr {
  kind k;
  double n;
  char var;
  struct expr *l, *r;
} expr;

static expr *mk(kind k, expr *l, expr *r) {
  expr *e = calloc(1, sizeof *e);
  if (!e) {
    fputs("oom\n", stderr);
    exit(1);
  }
  e->k = k;
  e->l = l;
  e->r = r;
  return e;
}
static expr *num(double n) {
  expr *e = mk(NUM, NULL, NULL);
  e->n = n;
  return e;
}
static expr *var(char c) {
  expr *e = mk(VAR, NULL, NULL);
  e->var = c;
  return e;
}
static void drop(expr *e) {
  if (!e)
    return;
  drop(e->l);
  drop(e->r);
  free(e);
}
static expr *copy(const expr *e) {
  if (!e)
    return NULL;
  expr *c = mk(e->k, copy(e->l), copy(e->r));
  c->n = e->n;
  c->var = e->var;
  return c;
}

typedef struct {
  const char *p;
  const char *err;
} parser;

static void ws(parser *s) {
  while (isspace((unsigned char)*s->p))
    s->p++;
}
static expr *parse_sum(parser *s);

static expr *parse_atom(parser *s) {
  ws(s);
  if (isdigit((unsigned char)*s->p)) {
    char *end;
    double n = strtod(s->p, &end);
    s->p = end;
    return num(n);
  }
  if (isalpha((unsigned char)*s->p))
    return var(*s->p++);
  if (*s->p == '(') {
    s->p++;
    expr *e = parse_sum(s);
    ws(s);
    if (*s->p != ')') {
      s->err = "expected ')'";
      drop(e);
      return NULL;
    }
    s->p++;
    return e;
  }
  s->err = "unexpected character";
  return NULL;
}
static expr *parse_pow(parser *s) {
  expr *base = parse_atom(s);
  if (!base)
    return NULL;
  ws(s);
  if (*s->p == '^') {
    s->p++;
    expr *e = parse_atom(s);
    if (!e) {
      drop(base);
      return NULL;
    }
    base = mk(POW, base, e);
  }
  return base;
}
static expr *parse_product(parser *s) {
  expr *left = parse_pow(s);
  while (left) {
    ws(s);
    if (*s->p != '*')
      break;
    s->p++;
    expr *right = parse_pow(s);
    if (!right) {
      drop(left);
      return NULL;
    }
    left = mk(MUL, left, right);
  }
  return left;
}
static expr *parse_sum(parser *s) {
  expr *left = parse_product(s);
  while (left) {
    ws(s);
    if (*s->p != '+')
      break;
    s->p++;
    expr *right = parse_product(s);
    if (!right) {
      drop(left);
      return NULL;
    }
    left = mk(ADD, left, right);
  }
  return left;
}

static expr *diff(const expr *e, char x) {
  switch (e->k) {
  case NUM:
    return num(0);
  case VAR:
    return num(e->var == x);
  case ADD:
    return mk(ADD, diff(e->l, x), diff(e->r, x));
  case MUL:
    return mk(ADD, mk(MUL, diff(e->l, x), copy(e->r)),
              mk(MUL, copy(e->l), diff(e->r, x)));
  case POW:
    if (e->r->k == NUM)
      return mk(MUL,
                mk(MUL, num(e->r->n), mk(POW, copy(e->l), num(e->r->n - 1))),
                diff(e->l, x));
    return num(0);
  }
  return NULL;
}

static int is(const expr *e, double n) { return e->k == NUM && e->n == n; }

static expr *simplify(expr *e) {
  if (!e || e->k == NUM || e->k == VAR)
    return e;
  e->l = simplify(e->l);
  e->r = simplify(e->r);
  if (e->l->k == NUM && e->r->k == NUM && e->k != POW) {
    double n = e->k == ADD ? e->l->n + e->r->n : e->l->n * e->r->n;
    drop(e);
    return num(n);
  }
  if (e->k == MUL && (is(e->l, 0) || is(e->r, 0))) {
    drop(e);
    return num(0);
  }
  double unit = e->k == ADD ? 0 : 1;
  if (e->k != POW && is(e->l, unit)) {
    expr *keep = e->r;
    e->r = NULL;
    drop(e);
    return keep;
  }
  if (is(e->r, unit)) {
    expr *keep = e->l;
    e->l = NULL;
    drop(e);
    return keep;
  }
  return e;
}

static void show(const expr *e, FILE *out) {
  switch (e->k) {
  case NUM:
    fprintf(out, "%g", e->n);
    break;
  case VAR:
    fputc(e->var, out);
    break;
  default:
    fputc('(', out);
    show(e->l, out);
    fputs(e->k == ADD ? " + " : e->k == MUL ? " * " : "^", out);
    show(e->r, out);
    fputc(')', out);
  }
}

int main(void) {
  const char *inputs[] = {"x^3 + 2*x + 7", "(x+1)*(x+2)", "3*(y+4)", "2*(x",
                          "x*x*y + 0*x"};
  for (size_t i = 0; i < sizeof inputs / sizeof *inputs; i++) {
    parser s = {inputs[i], NULL};
    expr *e = parse_sum(&s);
    if (!e) {
      printf("%s: %s\n", inputs[i], s.err);
      continue;
    }
    expr *d = simplify(diff(e, 'x'));
    show(e, stdout);
    printf(" -> ");
    show(d, stdout);
    putchar('\n');
    drop(e);
    drop(d);
  }
  return 0;
}
