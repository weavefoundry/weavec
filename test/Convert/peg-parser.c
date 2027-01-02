// A backtracking PEG parser: rules are trees that functions with a variable
// number of arguments build, and what matched is a tree of nodes.
// RUN: %convert %s
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum kind { LITERAL, RANGE, SEQUENCE, CHOICE, MANY, NOT, RULE, CAPTURE };

struct peg {
  enum kind kind;
  char *text;
  struct peg **kids;
  int count;
  int rule;
};

struct grammar {
  struct peg *rules[8];
  int count;
};

struct tree {
  char *name;
  char *text;
  struct tree **kids;
  int count, capacity;
};

static struct peg *peg(enum kind kind, const char *text) {
  struct peg *p = calloc(1, sizeof *p);
  if (!p)
    abort();
  p->kind = kind;
  if (text)
    p->text = strdup(text);
  return p;
}

static struct peg *with(struct peg *p, struct peg *kid) {
  struct peg **kids = realloc(p->kids, (size_t)(p->count + 1) * sizeof *kids);
  if (!kids)
    abort();
  p->kids = kids;
  p->kids[p->count++] = kid;
  return p;
}

static struct peg *lit(const char *text) { return peg(LITERAL, text); }
static struct peg *range(const char *two) { return peg(RANGE, two); }
static struct peg *many(struct peg *of) { return with(peg(MANY, NULL), of); }
static struct peg *seq(struct peg *a, struct peg *b) {
  return with(with(peg(SEQUENCE, NULL), a), b);
}
static struct peg *or(struct peg *a, struct peg *b) {
  return with(with(peg(CHOICE, NULL), a), b);
}
static struct peg *capture(const char *name, struct peg *of) {
  return with(peg(CAPTURE, name), of);
}
static struct peg *rule(int index) {
  struct peg *p = peg(RULE, NULL);
  p->rule = index;
  return p;
}

static void peg_free(struct peg *p) {
  if (!p)
    return;
  for (int i = 0; i < p->count; i++)
    peg_free(p->kids[i]);
  free(p->kids);
  free(p->text);
  free(p);
}

static struct tree *tree_new(const char *name) {
  struct tree *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  t->name = strdup(name);
  return t;
}

static void tree_free(struct tree *t) {
  if (!t)
    return;
  for (int i = 0; i < t->count; i++)
    tree_free(t->kids[i]);
  free(t->kids);
  free(t->name);
  free(t->text);
  free(t);
}

static void tree_add(struct tree *t, struct tree *kid) {
  if (t->count == t->capacity) {
    int capacity = t->capacity ? t->capacity * 2 : 2;
    struct tree **kids = realloc(t->kids, (size_t)capacity * sizeof *kids);
    if (!kids)
      abort();
    t->kids = kids;
    t->capacity = capacity;
  }
  t->kids[t->count++] = kid;
}

// Forgets what was captured after `count`.
static void tree_cut(struct tree *t, int count) {
  while (t->count > count)
    tree_free(t->kids[--t->count]);
}

static const char *match(const struct grammar *g, const struct peg *p,
                         const char *at, struct tree *into) {
  int before = into->count;
  switch (p->kind) {
  case LITERAL: {
    size_t length = strlen(p->text);
    return strncmp(at, p->text, length) == 0 ? at + length : NULL;
  }
  case RANGE:
    return *at >= p->text[0] && *at <= p->text[1] ? at + 1 : NULL;
  case SEQUENCE:
    for (int i = 0; i < p->count; i++) {
      at = match(g, p->kids[i], at, into);
      if (!at) {
        tree_cut(into, before);
        return NULL;
      }
    }
    return at;
  case CHOICE:
    for (int i = 0; i < p->count; i++) {
      const char *end = match(g, p->kids[i], at, into);
      if (end)
        return end;
      tree_cut(into, before);
    }
    return NULL;
  case MANY:
    for (;;) {
      const char *end = match(g, p->kids[0], at, into);
      if (!end || end == at)
        return at;
      at = end;
    }
  case NOT: {
    const char *end = match(g, p->kids[0], at, into);
    tree_cut(into, before);
    return end ? NULL : at;
  }
  case RULE:
    return match(g, g->rules[p->rule], at, into);
  case CAPTURE: {
    struct tree *t = tree_new(p->text);
    const char *end = match(g, p->kids[0], at, t);
    if (!end) {
      tree_free(t);
      return NULL;
    }
    if (t->count == 0)
      t->text = strndup(at, (size_t)(end - at));
    tree_add(into, t);
    return end;
  }
  }
  return NULL;
}

static void define(struct grammar *g, struct peg *p) {
  if (g->count < 8)
    g->rules[g->count++] = p;
  else
    peg_free(p);
}

static void grammar_free(struct grammar *g) {
  for (int i = 0; i < g->count; i++)
    peg_free(g->rules[i]);
  g->count = 0;
}

static int evaluate(const struct tree *t) {
  if (strcmp(t->name, "number") == 0)
    return t->text ? atoi(t->text) : 0;
  int value = 0;
  bool product = strcmp(t->name, "product") == 0;
  for (int i = 0; i < t->count; i++) {
    int kid = evaluate(t->kids[i]);
    value = i == 0 ? kid : product ? value * kid : value + kid;
  }
  return value;
}

static void print(const struct tree *t) {
  if (t->text) {
    printf("%s", t->text);
    return;
  }
  printf("(%s", t->name);
  for (int i = 0; i < t->count; i++) {
    printf(" ");
    print(t->kids[i]);
  }
  printf(")");
}

int main(void) {
  struct grammar g = {0};
  define(&g, capture("sum", seq(rule(1), many(seq(lit("+"), rule(1))))));
  define(&g, capture("product", seq(rule(2), many(seq(lit("*"), rule(2))))));
  define(&g, or(capture("number", seq(range("09"), many(range("09")))),
                seq(lit("("), seq(rule(0), lit(")")))));
  const char *inputs[] = {"1+2*3", "(1+2)*3", "12*(3+4)*2+1", "7+", "(4"};
  for (size_t i = 0; i < sizeof inputs / sizeof *inputs; i++) {
    struct tree *root = tree_new("root");
    const char *end = match(&g, g.rules[0], inputs[i], root);
    if (!end || root->count == 0) {
      printf("%s: no\n", inputs[i]);
    } else {
      printf("%s: ", inputs[i]);
      print(root->kids[0]);
      printf(" = %d%s%s\n", evaluate(root->kids[0]), *end ? ", left: " : "",
             end);
    }
    tree_free(root);
  }
  grammar_free(&g);
  return 0;
}
