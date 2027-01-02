// Expressions that are parsed, simplified in place and differentiated.
// RUN: %convert %s
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

enum kind { NUM, VAR, ADD, MUL, POW };
struct expr {
  enum kind kind;
  long value;
  char name;
  struct expr *left, *right;
};
static struct expr *make(enum kind kind, struct expr *left,
                         struct expr *right) {
  struct expr *e = malloc(sizeof *e);
  if (!e)
    exit(1);
  e->kind = kind;
  e->value = 0;
  e->name = 0;
  e->left = left;
  e->right = right;
  return e;
}
static struct expr *num(long v) {
  struct expr *e = make(NUM, NULL, NULL);
  e->value = v;
  return e;
}
static struct expr *var(char c) {
  struct expr *e = make(VAR, NULL, NULL);
  e->name = c;
  return e;
}
static void destroy(struct expr *e) {
  if (!e)
    return;
  destroy(e->left);
  destroy(e->right);
  free(e);
}
static struct expr *copy(const struct expr *e) {
  if (!e)
    return NULL;
  struct expr *c = make(e->kind, copy(e->left), copy(e->right));
  c->value = e->value;
  c->name = e->name;
  return c;
}
static const char *src;
static struct expr *sum(void);
static struct expr *atom(void) {
  while (*src == ' ')
    src++;
  if (*src == '(') {
    src++;
    struct expr *e = sum();
    if (*src == ')')
      src++;
    return e;
  }
  if (isdigit((unsigned char)*src)) {
    char *end;
    long v = strtol(src, &end, 10);
    src = end;
    return num(v);
  }
  return var(*src ? *src++ : '?');
}
static struct expr *power(void) {
  struct expr *e = atom();
  while (*src == ' ')
    src++;
  if (*src == '^') {
    src++;
    e = make(POW, e, power());
  }
  return e;
}
static struct expr *product(void) {
  struct expr *e = power();
  for (;;) {
    while (*src == ' ')
      src++;
    if (*src != '*')
      return e;
    src++;
    e = make(MUL, e, power());
  }
}
static struct expr *sum(void) {
  struct expr *e = product();
  for (;;) {
    while (*src == ' ')
      src++;
    if (*src != '+')
      return e;
    src++;
    e = make(ADD, e, product());
  }
}
static int is(const struct expr *e, long v) {
  return e->kind == NUM && e->value == v;
}
/* Puts one child in the place of its parent. */
static struct expr *keep_left(struct expr *e) {
  struct expr *l = e->left;
  e->left = NULL;
  destroy(e);
  return l;
}
static struct expr *keep_right(struct expr *e) {
  struct expr *r = e->right;
  destroy(e->left);
  free(e);
  return r;
}
static struct expr *simplify(struct expr *e) {
  if (e->kind == NUM || e->kind == VAR)
    return e;
  e->left = simplify(e->left);
  e->right = simplify(e->right);
  if (e->left->kind == NUM && e->right->kind != NUM && e->kind != POW) {
    struct expr *t = e->left;
    e->left = e->right;
    e->right = t;
  }
  if (e->left->kind == NUM && e->right->kind == NUM) {
    long a = e->left->value, b = e->right->value,
         v = e->kind == ADD ? a + b : a * b;
    if (e->kind == POW)
      for (v = 1; b > 0; b--)
        v *= a;
    destroy(e);
    return num(v);
  }
  switch (e->kind) {
  case ADD:
    if (is(e->right, 0))
      return keep_left(e);
    break;
  case MUL:
    if (is(e->right, 0))
      return keep_right(e);
    if (is(e->right, 1))
      return keep_left(e);
    break;
  case POW:
    if (is(e->right, 1))
      return keep_left(e);
    if (is(e->right, 0)) {
      destroy(e);
      return num(1);
    }
    break;
  default:
    break;
  }
  return e;
}
static struct expr *derive(const struct expr *e, char x) {
  switch (e->kind) {
  case NUM:
    return num(0);
  case VAR:
    return num(e->name == x);
  case ADD:
    return make(ADD, derive(e->left, x), derive(e->right, x));
  case MUL:
    return make(ADD, make(MUL, derive(e->left, x), copy(e->right)),
                make(MUL, copy(e->left), derive(e->right, x)));
  case POW:
    if (e->right->kind != NUM)
      return num(0);
    return make(MUL,
                make(MUL, num(e->right->value),
                     make(POW, copy(e->left), num(e->right->value - 1))),
                derive(e->left, x));
  }
  return NULL;
}
static void print(const struct expr *e) {
  switch (e->kind) {
  case NUM:
    printf("%ld", e->value);
    return;
  case VAR:
    putchar(e->name);
    return;
  default:
    break;
  }
  putchar('(');
  print(e->left);
  putchar(e->kind == ADD ? '+' : e->kind == MUL ? '*' : '^');
  print(e->right);
  putchar(')');
}
int main(void) {
  static const char *const tests[] = {"x^3 + 2*x^2 + 5", "(x + 1)*(x + 0)",
                                      "3*4 + 0*y", "x*1 + 2^5*x",
                                      "(x*y)^2 + y"};
  for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
    src = tests[i];
    struct expr *e = sum();
    print(e);
    e = simplify(e);
    printf(" = ");
    print(e);
    struct expr *d = simplify(derive(e, 'x'));
    printf("; d/dx ");
    print(d);
    printf("\n");
    destroy(d);
    destroy(e);
  }
  return 0;
}
