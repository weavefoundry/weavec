// Patterns that are parsed to trees and matched with continuations on the
// frame; named rules in a table.
// RUN: %convert %s
/* A tiny interpreter of patterns: compiled to a graph of states, plus a table
 * of named patterns. */
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef enum { K_CHAR, K_ANY, K_SET, K_SEQ, K_ALT, K_REP, K_REF } Kind;
typedef struct Pat Pat;
struct Pat {
  Kind kind;
  union {
    char ch;
    struct {
      char *chars;
      bool negated;
    } set;
    struct {
      Pat *left, *right;
    } pair;
    struct {
      Pat *of;
      int min, max;
    } rep;
    char *name;
  } u;
};
typedef struct {
  char *name;
  Pat *pat;
} Rule;
typedef struct {
  Rule *items;
  size_t count, cap;
} Rules;
typedef struct {
  const char *text;
  size_t at;
  char error[80];
} Reader;
static void *check(void *p) {
  if (!p) {
    perror("alloc");
    exit(1);
  }
  return p;
}
static char *copy(const char *s, size_t n) {
  char *c = check(malloc(n + 1));
  memcpy(c, s, n);
  c[n] = 0;
  return c;
}
static Pat *pat_new(Kind kind) {
  Pat *p = check(calloc(1, sizeof *p));
  p->kind = kind;
  return p;
}
static void pat_free(Pat *p) {
  if (!p)
    return;
  switch (p->kind) {
  case K_CHAR:
  case K_ANY:
    break;
  case K_SET:
    free(p->u.set.chars);
    break;
  case K_SEQ:
  case K_ALT:
    pat_free(p->u.pair.left);
    pat_free(p->u.pair.right);
    break;
  case K_REP:
    pat_free(p->u.rep.of);
    break;
  case K_REF:
    free(p->u.name);
    break;
  }
  free(p);
}
static Pat *pair(Kind kind, Pat *left, Pat *right) {
  Pat *p = pat_new(kind);
  p->u.pair.left = left;
  p->u.pair.right = right;
  return p;
}
static Pat *parse_alt(Reader *r);
static Pat *fail(Reader *r, const char *what) {
  if (!r->error[0])
    snprintf(r->error, sizeof r->error, "%zu: %s", r->at, what);
  return NULL;
}
static Pat *parse_atom(Reader *r) {
  char c = r->text[r->at];
  if (c == '(') {
    r->at++;
    Pat *in = parse_alt(r);
    if (!in)
      return NULL;
    if (r->text[r->at] != ')') {
      pat_free(in);
      return fail(r, "expected )");
    }
    r->at++;
    return in;
  }
  if (c == '[') {
    size_t from = ++r->at;
    bool negated = r->text[from] == '^';
    if (negated)
      from = ++r->at;
    while (r->text[r->at] && r->text[r->at] != ']')
      r->at++;
    if (!r->text[r->at])
      return fail(r, "expected ]");
    Pat *p = pat_new(K_SET);
    p->u.set.chars = copy(r->text + from, r->at - from);
    p->u.set.negated = negated;
    r->at++;
    return p;
  }
  if (c == '<') {
    size_t from = ++r->at;
    while (isalnum((unsigned char)r->text[r->at]))
      r->at++;
    if (r->text[r->at] != '>' || r->at == from)
      return fail(r, "expected a name");
    Pat *p = pat_new(K_REF);
    p->u.name = copy(r->text + from, r->at - from);
    r->at++;
    return p;
  }
  if (c == '.') {
    r->at++;
    return pat_new(K_ANY);
  }
  if (!c || strchr(")|*+?", c))
    return fail(r, "expected a pattern");
  Pat *p = pat_new(K_CHAR);
  p->u.ch = c;
  r->at++;
  return p;
}
static Pat *parse_rep(Reader *r) {
  Pat *p = parse_atom(r);
  while (p) {
    char c = r->text[r->at];
    int min = c == '+', max = c == '?' ? 1 : -1;
    if (c != '*' && c != '+' && c != '?')
      break;
    r->at++;
    Pat *rep = pat_new(K_REP);
    rep->u.rep.of = p;
    rep->u.rep.min = min;
    rep->u.rep.max = max;
    p = rep;
  }
  return p;
}
static Pat *parse_seq(Reader *r) {
  Pat *left = parse_rep(r);
  while (left && r->text[r->at] && r->text[r->at] != '|' &&
         r->text[r->at] != ')') {
    Pat *right = parse_rep(r);
    if (!right) {
      pat_free(left);
      return NULL;
    }
    left = pair(K_SEQ, left, right);
  }
  return left;
}
static Pat *parse_alt(Reader *r) {
  Pat *left = parse_seq(r);
  while (left && r->text[r->at] == '|') {
    r->at++;
    Pat *right = parse_seq(r);
    if (!right) {
      pat_free(left);
      return NULL;
    }
    left = pair(K_ALT, left, right);
  }
  return left;
}
static const Pat *rules_find(const Rules *rules, const char *name) {
  for (size_t i = 0; i < rules->count; i++)
    if (!strcmp(rules->items[i].name, name))
      return rules->items[i].pat;
  return NULL;
}
static bool rules_add(Rules *rules, const char *name, const char *text,
                      char *error, size_t size) {
  Reader r = {.text = text};
  Pat *p = parse_alt(&r);
  if (p && r.text[r.at]) {
    pat_free(p);
    p = fail(&r, "unexpected text");
  }
  if (!p) {
    snprintf(error, size, "%s: %s", name, r.error);
    return false;
  }
  for (size_t i = 0; i < rules->count; i++)
    if (!strcmp(rules->items[i].name, name)) {
      pat_free(rules->items[i].pat);
      rules->items[i].pat = p;
      return true;
    }
  if (rules->count == rules->cap) {
    size_t cap = rules->cap ? rules->cap * 2 : 2;
    rules->items = check(realloc(rules->items, cap * sizeof *rules->items));
    rules->cap = cap;
  }
  rules->items[rules->count++] = (Rule){copy(name, strlen(name)), p};
  return true;
}
static void rules_free(Rules *rules) {
  for (size_t i = 0; i < rules->count; i++) {
    free(rules->items[i].name);
    pat_free(rules->items[i].pat);
  }
  free(rules->items);
  *rules = (Rules){0};
}
/* continuation-passing matcher */
typedef struct Next {
  const Pat *pat;
  int left_min, left_max;
  const struct Next *then;
  const char *from;
} Next;
static bool go(const Rules *rules, const Next *k, const char *s);
static bool match(const Rules *rules, const Pat *p, const char *s,
                  const Next *k, int depth) {
  if (depth > 200)
    return false;
  switch (p->kind) {
  case K_CHAR:
    return *s == p->u.ch && go(rules, k, s + 1);
  case K_ANY:
    return *s && go(rules, k, s + 1);
  case K_SET:
    return *s && (strchr(p->u.set.chars, *s) != NULL) != p->u.set.negated &&
           go(rules, k, s + 1);
  case K_SEQ: {
    Next n = {.pat = p->u.pair.right, .then = k};
    return match(rules, p->u.pair.left, s, &n, depth + 1);
  }
  case K_ALT:
    return match(rules, p->u.pair.left, s, k, depth + 1) ||
           match(rules, p->u.pair.right, s, k, depth + 1);
  case K_REP: {
    Next n = {.pat = p,
              .left_min = p->u.rep.min - 1,
              .left_max = p->u.rep.max < 0 ? -1 : p->u.rep.max - 1,
              .then = k,
              .from = s};
    if (p->u.rep.max != 0 && match(rules, p->u.rep.of, s, &n, depth + 1))
      return true;
    return p->u.rep.min <= 0 && go(rules, k, s);
  }
  case K_REF: {
    const Pat *q = rules_find(rules, p->u.name);
    return q && match(rules, q, s, k, depth + 1);
  }
  }
  return false;
}
static bool go(const Rules *rules, const Next *k, const char *s) {
  if (!k)
    return *s == 0;
  if (k->pat->kind == K_REP && k->from) {
    if (s == k->from)
      return go(rules, k->then, s);
    if (k->left_max != 0) {
      Next n = {.pat = k->pat,
                .left_min = k->left_min - 1,
                .left_max = k->left_max < 0 ? -1 : k->left_max - 1,
                .then = k->then,
                .from = s};
      if (match(rules, k->pat->u.rep.of, s, &n, 0))
        return true;
    }
    return k->left_min <= 0 && go(rules, k->then, s);
  }
  return match(rules, k->pat, s, k->then, 0);
}
static void show(const Pat *p, FILE *out) {
  switch (p->kind) {
  case K_CHAR:
    fputc(p->u.ch, out);
    break;
  case K_ANY:
    fputc('.', out);
    break;
  case K_SET:
    fprintf(out, "[%s%s]", p->u.set.negated ? "^" : "", p->u.set.chars);
    break;
  case K_SEQ:
    show(p->u.pair.left, out);
    show(p->u.pair.right, out);
    break;
  case K_ALT:
    fputc('(', out);
    show(p->u.pair.left, out);
    fputc('|', out);
    show(p->u.pair.right, out);
    fputc(')', out);
    break;
  case K_REP:
    fputc('(', out);
    show(p->u.rep.of, out);
    fprintf(out, "){%d,%d}", p->u.rep.min, p->u.rep.max);
    break;
  case K_REF:
    fprintf(out, "<%s>", p->u.name);
    break;
  }
}
int main(void) {
  Rules rules = {0};
  static const char *const defs[][2] = {{"digit", "[0123456789]"},
                                        {"num", "<digit>+(.<digit>+)?"},
                                        {"word", "[^ 0123456789]+"},
                                        {"bad", "a(b"},
                                        {"list", "<num>(,<num>)*"},
                                        {"digit", "[0123456789x]"},
                                        {"worse", "*a"},
                                        {"ab", "(a|b)*abb"}};
  char error[120];
  for (size_t i = 0; i < sizeof defs / sizeof defs[0]; i++)
    if (!rules_add(&rules, defs[i][0], defs[i][1], error, sizeof error))
      printf("error: %s\n", error);
  static const char *const tests[][2] = {
      {"num", "12.5"}, {"num", "12."}, {"list", "1,2x,3.4"}, {"list", "1,,2"},
      {"ab", "ababb"}, {"ab", "abab"}, {"word", "hey"},      {"none", "x"}};
  for (size_t i = 0; i < sizeof tests / sizeof tests[0]; i++) {
    const Pat *p = rules_find(&rules, tests[i][0]);
    printf("%s '%s': %s\n", tests[i][0], tests[i][1],
           !p                                       ? "no rule"
           : match(&rules, p, tests[i][1], NULL, 0) ? "yes"
                                                    : "no");
  }
  for (size_t i = 0; i < rules.count; i++) {
    printf("%s = ", rules.items[i].name);
    show(rules.items[i].pat, stdout);
    putchar('\n');
  }
  rules_free(&rules);
  return 0;
}
