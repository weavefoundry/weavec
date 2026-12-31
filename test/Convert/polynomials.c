// Polynomials as sorted lists of terms: parse, add, multiply, derive,
// evaluate, print.
// RUN: %convert %s
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct Term {
  long coef;
  int exp;
  struct Term *next;
} Term;
static Term *term(long coef, int exp, Term *next) {
  Term *t = malloc(sizeof *t);
  if (!t)
    abort();
  t->coef = coef;
  t->exp = exp;
  t->next = next;
  return t;
}
static void poly_free(Term *p) {
  while (p) {
    Term *dead = p;
    p = p->next;
    free(dead);
  }
}
/* Adds coef*x^exp in place, dropping terms that vanish. */
static void add_term(Term **p, long coef, int exp) {
  if (coef == 0)
    return;
  while (*p && (*p)->exp > exp)
    p = &(*p)->next;
  if (*p && (*p)->exp == exp) {
    (*p)->coef += coef;
    if ((*p)->coef == 0) {
      Term *dead = *p;
      *p = dead->next;
      free(dead);
    }
  } else {
    *p = term(coef, exp, *p);
  }
}
static Term *add(const Term *a, const Term *b) {
  Term *head = NULL, **tail = &head;
  while (a || b) {
    if (!b || (a && a->exp > b->exp)) {
      *tail = term(a->coef, a->exp, NULL);
      a = a->next;
    } else if (!a || b->exp > a->exp) {
      *tail = term(b->coef, b->exp, NULL);
      b = b->next;
    } else {
      long c = a->coef + b->coef;
      int e = a->exp;
      a = a->next;
      b = b->next;
      if (!c)
        continue;
      *tail = term(c, e, NULL);
    }
    tail = &(*tail)->next;
  }
  return head;
}
static Term *mul(const Term *a, const Term *b) {
  Term *r = NULL;
  for (; a; a = a->next)
    for (const Term *t = b; t; t = t->next)
      add_term(&r, a->coef * t->coef, a->exp + t->exp);
  return r;
}
static Term *derive(const Term *p) {
  Term *head = NULL, *last = NULL;
  for (; p; p = p->next) {
    if (p->exp == 0)
      continue;
    Term *t = term(p->coef * p->exp, p->exp - 1, NULL);
    if (last)
      last->next = t;
    else
      head = t;
    last = t;
  }
  return head;
}
static Term *power(const Term *p, unsigned n) {
  Term *r = term(1, 0, NULL);
  while (n--) {
    Term *next = mul(r, p);
    poly_free(r);
    r = next;
  }
  return r;
}
static long eval(const Term *p, long x) {
  long r = 0;
  int at = p ? p->exp : 0;
  for (; p; p = p->next) {
    while (at > p->exp)
      r *= x, at--;
    r += p->coef;
  }
  while (at-- > 0)
    r *= x;
  return r;
}
static Term *parse(const char *s) {
  Term *p = NULL;
  int sign = 1;
  while (*s) {
    if (isspace((unsigned char)*s)) {
      s++;
      continue;
    }
    if (*s == '+' || *s == '-') {
      sign = *s == '-' ? -1 : 1;
      s++;
      continue;
    }
    long c = 1;
    int e = 0;
    if (isdigit((unsigned char)*s)) {
      char *end;
      c = strtol(s, &end, 10);
      s = end;
    }
    if (*s == 'x') {
      e = 1;
      if (*++s == '^') {
        char *end;
        e = (int)strtol(s + 1, &end, 10);
        s = end;
      }
    } else if (!isdigit((unsigned char)s[-1]))
      break;
    add_term(&p, sign * c, e);
  }
  return p;
}
static void print(const char *name, const Term *p) {
  printf("%s =", name);
  if (!p)
    printf(" 0");
  for (const Term *t = p; t; t = t->next) {
    long c = t->coef;
    printf(" %s", c < 0 ? "-" : t == p ? "" : "+ ");
    if (c < 0)
      c = -c;
    if (c != 1 || t->exp == 0)
      printf("%ld", c);
    if (t->exp)
      printf("x");
    if (t->exp > 1)
      printf("^%d", t->exp);
  }
  printf("\n");
}
int main(void) {
  Term *a = parse("3x^2 + 2x - 5"), *b = parse("-3x^2 + x + 7x^4 - 1");
  Term *s = add(a, b), *m = mul(a, b), *d = derive(m), *c = power(a, 3);
  print("a", a);
  print("b", b);
  print("a+b", s);
  print("a*b", m);
  print("(a*b)'", d);
  print("a^3", c);
  printf("%ld %ld %ld\n", eval(m, 2), eval(a, 2) * eval(b, 2), eval(c, 3));
  Term *z = parse("x - x");
  print("z", z);
  poly_free(a);
  poly_free(b);
  poly_free(s);
  poly_free(m);
  poly_free(d);
  poly_free(c);
  poly_free(z);
}
