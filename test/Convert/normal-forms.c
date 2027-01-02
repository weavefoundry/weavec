// Boolean formulas, taken apart into normal forms and solved by splitting.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum op { VAR, NOT, AND, OR, IMPLIES };
struct expr {
  enum op op;
  char name;
  struct expr *l, *r;
};
struct clause {
  struct clause *next;
  int n;
  int lits[]; /* +v or -v */
};
struct cnf {
  struct clause *first;
  int count;
};

static struct expr *mk(enum op op, char name, struct expr *l, struct expr *r) {
  struct expr *e = malloc(sizeof *e);
  if (!e) {
    perror("malloc");
    exit(1);
  }
  e->op = op;
  e->name = name;
  e->l = l;
  e->r = r;
  return e;
}
static void drop(struct expr *e) {
  if (!e)
    return;
  drop(e->l);
  drop(e->r);
  free(e);
}
static struct expr *copy(const struct expr *e) {
  return e ? mk(e->op, e->name, copy(e->l), copy(e->r)) : NULL;
}
static struct expr *implication(const char **s);
static void blank(const char **s) {
  while (isspace((unsigned char)**s))
    ++*s;
}
static struct expr *atom(const char **s) {
  blank(s);
  if (**s == '!') {
    ++*s;
    struct expr *e = atom(s);
    return e ? mk(NOT, 0, e, NULL) : NULL;
  }
  if (**s == '(') {
    ++*s;
    struct expr *e = implication(s);
    blank(s);
    if (e && **s == ')') {
      ++*s;
      return e;
    }
    drop(e);
    return NULL;
  }
  if (islower((unsigned char)**s))
    return mk(VAR, *(*s)++, NULL, NULL);
  return NULL;
}
static struct expr *chain(const char **s, char sign, enum op op,
                          struct expr *(*below)(const char **)) {
  struct expr *l = below(s);
  for (blank(s); l && **s == sign; blank(s)) {
    ++*s;
    struct expr *r = below(s);
    if (!r) {
      drop(l);
      return NULL;
    }
    l = mk(op, 0, l, r);
  }
  return l;
}
static struct expr *conjunction(const char **s) {
  return chain(s, '&', AND, atom);
}
static struct expr *disjunction(const char **s) {
  return chain(s, '|', OR, conjunction);
}
static struct expr *implication(const char **s) {
  struct expr *l = disjunction(s);
  blank(s);
  if (!l || **s != '>')
    return l;
  ++*s;
  struct expr *r = implication(s);
  if (!r) {
    drop(l);
    return NULL;
  }
  return mk(IMPLIES, 0, l, r);
}
/* Takes the formula apart and gives its negation normal form. */
static struct expr *nnf(struct expr *e, bool negate) {
  switch (e->op) {
  case VAR:
    return negate ? mk(NOT, 0, e, NULL) : e;
  case NOT: {
    struct expr *inner = e->l;
    e->l = NULL;
    drop(e);
    return nnf(inner, !negate);
  }
  case IMPLIES:
    e->l = nnf(e->l, !negate);
    e->r = nnf(e->r, negate);
    e->op = negate ? AND : OR;
    return e;
  default:
    e->l = nnf(e->l, negate);
    e->r = nnf(e->r, negate);
    if (negate)
      e->op = e->op == AND ? OR : AND;
    return e;
  }
}
/* a | (b & c) is (a | b) & (a | c). */
static struct expr *spread(struct expr *e) {
  if (e->op == AND || e->op == OR) {
    e->l = spread(e->l);
    e->r = spread(e->r);
  }
  if (e->op != OR)
    return e;
  if (e->l->op != AND && e->r->op == AND) {
    struct expr *t = e->l;
    e->l = e->r;
    e->r = t;
  }
  if (e->l->op != AND)
    return e;
  struct expr *both = e->l, *other = e->r;
  struct expr *one = mk(OR, 0, both->l, copy(other));
  struct expr *two = mk(OR, 0, both->r, other);
  both->l = spread(one);
  both->r = spread(two);
  free(e);
  return both;
}
static int literals(const struct expr *e, int *out, int n) {
  if (e->op == OR)
    return literals(e->r, out, literals(e->l, out, n));
  out[n++] = e->op == NOT ? -(e->l->name - 'a' + 1) : e->name - 'a' + 1;
  return n;
}
static void collect(const struct expr *e, struct cnf *into) {
  if (e->op == AND) {
    collect(e->l, into);
    collect(e->r, into);
    return;
  }
  int lits[64];
  int n = literals(e, lits, 0);
  struct clause *c = malloc(sizeof *c + (size_t)n * sizeof c->lits[0]);
  if (!c)
    exit(1);
  c->n = 0;
  for (int i = 0; i < n; i++) {
    bool seen = false;
    for (int k = 0; k < c->n; k++) {
      if (c->lits[k] == -lits[i]) { /* always true */
        free(c);
        return;
      }
      seen = seen || c->lits[k] == lits[i];
    }
    if (!seen)
      c->lits[c->n++] = lits[i];
  }
  c->next = into->first;
  into->first = c;
  into->count++;
}
static bool holds(const struct cnf *f, signed char *set) {
  int unit = 0, any = 0;
  for (const struct clause *c = f->first; c; c = c->next) {
    int open = 0, last = 0;
    bool done = false;
    for (int i = 0; i < c->n && !done; i++) {
      int v = abs(c->lits[i]);
      if (!set[v]) {
        open++;
        last = c->lits[i];
      } else {
        done = (set[v] > 0) == (c->lits[i] > 0);
      }
    }
    if (done)
      continue;
    if (open == 0)
      return false;
    if (open == 1)
      unit = last;
    any = last;
  }
  if (!any)
    return true;
  int pick = unit ? unit : any;
  for (int turn = 0; turn < (unit ? 1 : 2); turn++) {
    signed char next[27];
    memcpy(next, set, sizeof next);
    next[abs(pick)] = (pick > 0) == (turn == 0) ? 1 : -1;
    if (holds(f, next)) {
      memcpy(set, next, sizeof next);
      return true;
    }
  }
  return false;
}
static void cnf_free(struct cnf *f) {
  for (struct clause *c = f->first; c;) {
    struct clause *gone = c;
    c = c->next;
    free(gone);
  }
  *f = (struct cnf){0};
}
static void show(const struct cnf *f) {
  for (const struct clause *c = f->first; c; c = c->next) {
    putchar('(');
    for (int i = 0; i < c->n; i++)
      printf("%s%s%c", i ? " | " : "", c->lits[i] < 0 ? "!" : "",
             'a' + abs(c->lits[i]) - 1);
    printf(")%s", c->next ? " & " : "\n");
  }
}

int main(void) {
  const char *const texts[] = {
      "(a > b) & (b > c) & a", "a & !a", "(a & b) | (c & d)",
      "!(a | b) > (c & !d)",   "a & (b", "(a | b) & (!a | c) & !(b & c)"};
  for (size_t i = 0; i < sizeof texts / sizeof texts[0]; i++) {
    const char *s = texts[i];
    struct expr *e = implication(&s);
    if (!e || *s) {
      printf("%s: error at %d\n", texts[i], (int)(s - texts[i]));
      drop(e);
      continue;
    }
    e = spread(nnf(e, false));
    struct cnf f = {0};
    collect(e, &f);
    drop(e);
    printf("%s: %d clauses: ", texts[i], f.count);
    show(&f);
    signed char set[27] = {0};
    if (holds(&f, set)) {
      for (int v = 1; v < 27; v++)
        if (set[v])
          printf(" %c=%d", 'a' + v - 1, set[v] > 0);
      puts("");
    } else {
      puts(" no way");
    }
    cnf_free(&f);
  }
  return 0;
}
