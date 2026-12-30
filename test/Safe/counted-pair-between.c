// RFC 0042, amendments 44 and 45: numbers may be assigned between a pointer
// and its count, and a block is not used before its count is set.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct gap {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) buf;
  size_t cap, start, end;
  int line[4];
  double ratio;
};
void a(struct gap *g, char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  free(g->buf);
  g->buf = p;
  g->end = n;
  g->cap = n;
} // one
void b(struct gap *g, char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  free(g->buf);
  g->buf = p;
  g->end = n - 1;
  g->start++;
  g->line[1] = 0;
  g->ratio *= 2;
  g->cap = n;
} // one
void c(struct gap *g, char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  free(g->buf);
  g->cap = n;
  g->end = n - 1;
  g->buf = p;
} // one
void d(struct gap *g, char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  free(g->buf);
  g->buf = p;
  g->end = g->cap;
// expected-error@+1 {{'cap' bounds 'buf' and is assigned without it [weavec-safe:counted-pair]}}
  g->cap = n;
}
void e(struct gap *g, char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  free(g->buf);
  g->buf = p;
  g->line[0] = g->buf[0];
// expected-error@+1 {{'cap' bounds 'buf' and is assigned without it [weavec-safe:counted-pair]}}
  g->cap = n;
}
void f(struct gap *g, char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  free(g->buf);
  g->buf = p;
  if (n)
    g->end = 1;
// expected-error@+1 {{'cap' bounds 'buf' and is assigned without it [weavec-safe:counted-pair]}}
  g->cap = n;
}
void h(struct gap *g, char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  free(g->buf);
  g->buf = p;
  g->end = strlen("abc");
// expected-error@+1 {{'cap' bounds 'buf' and is assigned without it [weavec-safe:counted-pair]}}
  g->cap = n;
}
void i(struct gap *g, int *x, int k, char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p,
       size_t n) {
  free(g->buf);
  g->buf = p;
  x[k] = 1;
  g->line[k] = k ? 1 : 2;
  g->cap = n;
} // one
struct two {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) k;
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) v;
  int cap, n;
};
int j(struct two *t, int cap) {
  int *k = calloc((size_t)cap, sizeof *k), *v = calloc((size_t)cap, sizeof *v);
  if (!k || !v) {
    free(k);
    free(v);
    return 0;
  }
  free(t->k);
  free(t->v);
  t->k = k;
  t->v = v;
  t->n = 0;
  t->cap = cap;
  return 1;
} // one
struct outer {
  struct gap *WEAVEC_BORROWED g;
  int w;
};
void l(struct outer *o, char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  free(o->g->buf);
  o->g->buf = p;
  o->w = 1;
  o->g->cap = n;
} // one
struct arr {
  struct gap *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at;
  int n, i;
};
void m(struct arr *a, char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p, size_t n) {
  free(a->at[a->i].buf);
  a->at[a->i].buf = p;
  a->i = 1;
// expected-error@+1 {{'cap' bounds 'buf' and is assigned without it [weavec-safe:counted-pair]}}
  a->at[a->i].cap = n;
}
void o(struct arr *a, int *x, char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p,
       size_t n) {
  free(a->at[a->i].buf);
  a->at[a->i].buf = p;
  x[1] = 1;
// expected-error@+1 {{'cap' bounds 'buf' and is assigned without it [weavec-safe:counted-pair]}}
  a->at[a->i].cap = n;
}
void q(struct arr *a, int k, char *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) p,
       size_t n) {
  free(a->at[k].buf);
  a->at[k].buf = p;
  a->at[k].end = 1;
  a->at[k].cap = n;
} // one
void fill(char *WEAVEC_COUNTED_BY(n) at, size_t n);

struct edit {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) text;
  size_t len;
  struct edit *WEAVEC_OWNED next;
};
struct edit *WEAVEC_OWNED new_a(const char *WEAVEC_COUNTED_BY(n) t, size_t n) {
  struct edit *e = malloc(sizeof *e);
  if (!e)
    return NULL;
  e->text = malloc(n);
  if (!e->text) {
    free(e);
    return NULL;
  }
// expected-error@+1 {{'text' is used before its count 'len' is set [weavec-safe:counted-pair]}}
  memcpy(e->text, t, n);
  e->len = n;
  return e;
}
struct edit *WEAVEC_OWNED new_b(const char *WEAVEC_COUNTED_BY(n) t, size_t n) {
  struct edit *e = malloc(sizeof *e);
  if (!e)
    return NULL;
  e->text = malloc(n);
  if (!e->text) {
    free(e);
    return NULL;
  }
  e->len = n;
  memcpy(e->text, t, n); // one
  return e;
}
struct edit new_c(size_t n) {
  struct edit e = {0};
  e.text = malloc(n);
  if (!e.text)
    abort();
// expected-error@+1 {{'text' is used before its count 'len' is set [weavec-safe:counted-pair]}}
  e.text[0] = 0;
  e.len = n;
  return e;
}
struct edit new_d(size_t n) {
  struct edit e = {0};
  e.text = malloc(n);
  if (!e.text)
    abort();
// expected-error@+1 {{'text' is used before its count 'len' is set [weavec-safe:counted-pair]}}
  fill(e.text, n);
  e.len = n;
  return e;
}
struct edit new_f(size_t n) {
  struct edit e = {0};
  e.text = malloc(n);
  if (!e.text) {
    free(e.text);
    abort();
  }
  e.next = NULL;
  e.len = n;
  e.text[0] = 1;
  return e;
} // one
struct edit new_g(size_t n) {
  struct edit e = {0};
  e.len = n;
  e.text = malloc(n);
  if (!e.text)
    abort();
  fill(e.text, n);
  return e;
} // one
struct edit new_h(size_t n) {
  struct edit e = {0};
  e.text = malloc(n * sizeof *e.text);
  if (!e.text)
    abort();
  for (size_t i = 0; i < n; i++)
// expected-error@+1 {{'text' is used before its count 'len' is set [weavec-safe:counted-pair]}}
    e.text[i] = 0;
  e.len = n;
  return e;
}
void new_i(struct edit *e, size_t n) {
  *e = (struct edit){0};
  e->text = malloc(n);
  if (!e->text)
    return;
// expected-error@+1 {{'text' is used before its count 'len' is set [weavec-safe:counted-pair]}}
  e->text[0] = 0;
  e->len = n;
}
