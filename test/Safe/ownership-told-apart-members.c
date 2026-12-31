// Two elements are two objects where a test told their indexes apart that are
// members or elements (RFC 0043, amendment 294).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct set {
  char *WEAVEC_OWNED name;
  int n;
};
struct edge {
  size_t from, to;
};
static void merge(struct set *into, struct set *from) {
  free(into->name);
  into->name = from->name;
  from->name = NULL;
  into->n += from->n;
}
void other(void);
void a1(struct set *WEAVEC_COUNTED_BY(n) v, size_t n, const struct edge *e) {
  if (e->from != e->to && e->from < n && e->to < n)
    merge(&v[e->from], &v[e->to]);
}
void a2(struct set *WEAVEC_COUNTED_BY(n) v, size_t n, struct edge e) {
  if (e.from != e.to && e.from < n && e.to < n)
    merge(&v[e.from], &v[e.to]);
}
void a3(struct set *WEAVEC_COUNTED_BY(n) v, size_t n,
        const struct edge *WEAVEC_COUNTED_BY(m) es, size_t m) {
  for (size_t i = 0; i < m; i++)
    if (es[i].from != es[i].to)
      merge(&v[es[i].from], &v[es[i].to]);
}
void a4(struct set *WEAVEC_COUNTED_BY(n) v, size_t n,
        const size_t *WEAVEC_COUNTED_BY(m) at, size_t m, size_t i, size_t j) {
  if (at[i] != at[j])
    merge(&v[at[i]], &v[at[j]]);
}
void a5(struct set *WEAVEC_COUNTED_BY(n) v, size_t n,
        const struct edge *WEAVEC_COUNTED_BY(m) es, size_t m) {
  for (size_t i = 0; i < m; i++) {
    const struct edge *e = &es[i];
    if (e->from != e->to)
      merge(&v[e->from], &v[e->to]);
  }
}
void a6(struct set *WEAVEC_COUNTED_BY(n) v, size_t n,
        const struct edge *WEAVEC_COUNTED_BY(m) es, size_t m) {
  for (size_t i = 0; i < m; i++) {
    struct edge e = es[i];
    if (e.from == e.to)
      continue;
    merge(&v[e.from], &v[e.to]);
  }
}
void a7(struct set *WEAVEC_COUNTED_BY(n) v, size_t n,
        const struct edge *WEAVEC_COUNTED_BY(m) es, size_t m) {
  for (const struct edge *e = es; e < es + m; e++)
    if (e->from != e->to)
      merge(&v[e->from], &v[e->to]);
}
void b1(struct set *WEAVEC_COUNTED_BY(n) v, size_t n, const struct edge *e) {
  if (e->from != e->to) {
    other();
// expected-error@+1 {{'&v[e->to]' and '&v[e->from]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    merge(&v[e->from], &v[e->to]);
  }
}
void b2(struct set *WEAVEC_COUNTED_BY(n) v, size_t n, const struct edge *e,
        size_t *p) {
  if (e->from != e->to) {
    *p = 1;
// expected-error@+1 {{'&v[e->to]' and '&v[e->from]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    merge(&v[e->from], &v[e->to]);
  }
}
void b3(struct set *WEAVEC_COUNTED_BY(n) v, size_t n, const struct edge *e,
        struct edge *f) {
  if (e->from != e->to) {
    f->from = f->to;
// expected-error@+1 {{'&v[e->to]' and '&v[e->from]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    merge(&v[e->from], &v[e->to]);
  }
}
void b4(struct set *WEAVEC_COUNTED_BY(n) v, size_t n,
        const struct edge *WEAVEC_COUNTED_BY(m) es, size_t m, struct edge *f) {
  for (size_t i = 0; i < m; i++)
    if (es[i].from != es[i].to) {
      *f = es[0];
// expected-error@+1 {{'&v[es[i].to]' and '&v[es[i].from]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
      merge(&v[es[i].from], &v[es[i].to]);
    }
}
void b5(struct set *WEAVEC_COUNTED_BY(n) v, size_t n,
        size_t *WEAVEC_COUNTED_BY(m) at, size_t m, size_t i, size_t j) {
  if (at[i] != at[j]) {
    at[i] = 0;
// expected-error@+1 {{'&v[at[j]]' and '&v[at[i]]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    merge(&v[at[i]], &v[at[j]]);
  }
}
void b6(struct set *WEAVEC_COUNTED_BY(n) v, size_t n,
        size_t *WEAVEC_COUNTED_BY(m) at, size_t m, size_t i, size_t j) {
  if (at[i] != at[j]) {
    i = j;
// expected-error@+1 {{'&v[at[j]]' and '&v[at[i]]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    merge(&v[at[i]], &v[at[j]]);
  }
}
#include <stdio.h>
void b7(struct set *WEAVEC_COUNTED_BY(n) v, size_t n, struct edge *e) {
  if (e->from != e->to) {
    if (scanf("%zu", &e->from) != 1)
      return;
// expected-error@+1 {{'&v[e->to]' and '&v[e->from]' overlap, and 'merge' may change owners through argument 1 [weavec-safe:call-alias]}}
    merge(&v[e->from], &v[e->to]);
  }
}
void a8(struct set *WEAVEC_COUNTED_BY(n) v, size_t n, struct edge *e) {
  if (e->from != e->to) {
    printf("%zu\n", e->from);
    merge(&v[e->from], &v[e->to]);
  }
}
void a9(struct set *WEAVEC_COUNTED_BY(n) v, size_t n,
        const struct edge *WEAVEC_COUNTED_BY(m) es, size_t m) {
  for (size_t i = 0; i < m; i++)
    if (es[i].from != es[i].to) {
      printf("%zu\n", es[i].from);
      merge(&v[es[i].from], &v[es[i].to]);
    }
}
