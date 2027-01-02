// Regular expressions, a machine of sets, and its minimal form: arrays of structs
// that grow, and a set that a function takes or releases.
// RUN: %convert %s
// Regular expressions to a DFA by subset construction, minimized, then matched.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct node {
  enum { LIT, ANY, CAT, ALT, STAR, EMPTY } kind;
  unsigned char c;
  struct node *a, *b;
} node;

static node *mk(int kind, unsigned char c, node *a, node *b) {
  node *n = malloc(sizeof *n);
  if (!n)
    abort();
  *n = (node){.kind = kind, .c = c, .a = a, .b = b};
  return n;
}
static void node_free(node *n) {
  if (!n)
    return;
  node_free(n->a);
  node_free(n->b);
  free(n);
}

typedef struct {
  const char *p;
  bool bad;
} reader;
static node *alt(reader *r);
static node *atom(reader *r) {
  if (*r->p == '(') {
    r->p++;
    node *n = alt(r);
    if (*r->p == ')')
      r->p++;
    else
      r->bad = true;
    return n;
  }
  if (*r->p == '.') {
    r->p++;
    return mk(ANY, 0, NULL, NULL);
  }
  if (*r->p == '\0' || *r->p == ')' || *r->p == '|')
    return mk(EMPTY, 0, NULL, NULL);
  if (*r->p == '*') {
    r->bad = true;
    r->p++;
    return mk(EMPTY, 0, NULL, NULL);
  }
  return mk(LIT, (unsigned char)*r->p++, NULL, NULL);
}
static node *cat(reader *r) {
  node *left = NULL;
  while (*r->p && *r->p != ')' && *r->p != '|') {
    node *n = atom(r);
    while (*r->p == '*') {
      r->p++;
      n = mk(STAR, 0, n, NULL);
    }
    left = left ? mk(CAT, 0, left, n) : n;
  }
  return left ? left : mk(EMPTY, 0, NULL, NULL);
}
static node *alt(reader *r) {
  node *left = cat(r);
  while (*r->p == '|') {
    r->p++;
    left = mk(ALT, 0, left, cat(r));
  }
  return left;
}

typedef struct {
  int out1, out2;
  int on;
} nstate; // on: -1 epsilon, 256 any
typedef struct {
  nstate *s;
  int n, cap;
} nfa;
static int state(nfa *m, int on, int out1, int out2) {
  if (m->n == m->cap) {
    int cap = m->cap ? m->cap * 2 : 8;
    nstate *s = realloc(m->s, (size_t)cap * sizeof *s);
    if (!s)
      abort();
    m->s = s;
    m->cap = cap;
  }
  m->s[m->n] = (nstate){.out1 = out1, .out2 = out2, .on = on};
  return m->n++;
}
// Builds the machine for `n` that goes on at `next`, and returns its start.
static int build(nfa *m, const node *n, int next) {
  switch (n->kind) {
  case LIT:
    return state(m, n->c, next, -1);
  case ANY:
    return state(m, 256, next, -1);
  case CAT:
    return build(m, n->a, build(m, n->b, next));
  case ALT: {
    int a = build(m, n->a, next), b = build(m, n->b, next);
    return state(m, -1, a, b);
  }
  case STAR: {
    int s = state(m, -1, next, -1);
    int body = build(m, n->a, s);
    m->s[s].out2 = body;
    return s;
  }
  case EMPTY:
    return state(m, -1, next, -1);
  }
  return -1;
}

typedef struct dset {
  uint64_t *bits;
  bool accept;
  int to[256];
} dset;
typedef struct {
  dset *d;
  int n, cap, words;
} dfa;

static void add(const nfa *m, uint64_t *bits, int s) {
  if (s < 0 || (bits[s / 64] >> (s % 64) & 1))
    return;
  bits[s / 64] |= (uint64_t)1 << (s % 64);
  if (m->s[s].on == -1) {
    add(m, bits, m->s[s].out1);
    add(m, bits, m->s[s].out2);
  }
}
// The number of the state `bits`, which is taken: a new one, or one there is.
static int intern(dfa *d, uint64_t *bits, int accept) {
  for (int i = 0; i < d->n; i++)
    if (memcmp(d->d[i].bits, bits, (size_t)d->words * sizeof *bits) == 0) {
      free(bits);
      return i;
    }
  if (d->n == d->cap) {
    d->cap = d->cap ? d->cap * 2 : 4;
    d->d = realloc(d->d, (size_t)d->cap * sizeof *d->d);
    if (!d->d)
      abort();
  }
  dset *s = &d->d[d->n];
  memset(s, 0, sizeof *s);
  s->bits = bits;
  s->accept = bits[accept / 64] >> (accept % 64) & 1;
  return d->n++;
}
static dfa determinize(const nfa *m, int start, int accept) {
  dfa d = {.words = m->n / 64 + 1};
  uint64_t *first = calloc((size_t)d.words, sizeof *first);
  if (!first)
    abort();
  add(m, first, start);
  intern(&d, first, accept);
  for (int i = 0; i < d.n; i++)
    for (int c = 0; c < 256; c++) {
      uint64_t *next = calloc((size_t)d.words, sizeof *next);
      if (!next)
        abort();
      for (int s = 0; s < m->n; s++)
        if ((d.d[i].bits[s / 64] >> (s % 64) & 1) &&
            (m->s[s].on == c || (m->s[s].on == 256 && c != '\n')))
          add(m, next, m->s[s].out1);
      int to = intern(&d, next, accept);
      d.d[i].to[c] = to;
    }
  return d;
}
static int minimize(const dfa *d, int **classes) {
  int *of = malloc((size_t)d->n * sizeof *of),
      *now = malloc((size_t)d->n * sizeof *now);
  if (!of || !now)
    abort();
  for (int i = 0; i < d->n; i++)
    of[i] = d->d[i].accept;
  int count = 1;
  for (;;) {
    int n = 0;
    for (int i = 0; i < d->n; i++) {
      now[i] = -1;
      for (int j = 0; j < i && now[i] < 0; j++) {
        if (of[i] != of[j])
          continue;
        bool same = true;
        for (int c = 0; c < 256 && same; c++)
          same = of[d->d[i].to[c]] == of[d->d[j].to[c]];
        if (same)
          now[i] = now[j];
      }
      if (now[i] < 0)
        now[i] = n++;
    }
    int *t = of;
    of = now;
    now = t;
    if (n == count)
      break;
    count = n;
  }
  free(now);
  *classes = of;
  return count;
}
static void dfa_free(dfa *d) {
  for (int i = 0; i < d->n; i++)
    free(d->d[i].bits);
  free(d->d);
  *d = (dfa){0};
}
static bool match(const dfa *d, const char *s) {
  int at = 0;
  for (; *s; s++)
    at = d->d[at].to[(unsigned char)*s];
  return d->d[at].accept;
}

int main(void) {
  static const char *const res[] = {
      "a(b|c)*d", "(a|b)*abb", "x.*y", "(ab|a)(bc|c)*", "", "(a", "a**"};
  static const char *const texts[] = {"ad",  "abcbcd", "abb", "babb", "xqqy",
                                      "abc", "abbc",   "",    "aaa"};
  for (size_t i = 0; i < sizeof res / sizeof *res; i++) {
    reader r = {.p = res[i]};
    node *tree = alt(&r);
    if (r.bad || *r.p) {
      printf("/%s/: syntax error\n", res[i]);
      node_free(tree);
      continue;
    }
    nfa m = {0};
    int accept = state(&m, 257, -1, -1);
    int start = build(&m, tree, accept);
    node_free(tree);
    dfa d = determinize(&m, start, accept);
    int *classes = NULL;
    int count = minimize(&d, &classes);
    printf("/%s/: %d nfa, %d dfa, %d minimal:", res[i], m.n, d.n, count);
    for (size_t t = 0; t < sizeof texts / sizeof *texts; t++)
      if (match(&d, texts[t]))
        printf(" '%s'", texts[t]);
    putchar('\n');
    free(classes);
    dfa_free(&d);
    free(m.s);
  }
  return 0;
}
