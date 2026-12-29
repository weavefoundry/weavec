// RFC 0043 amendment 229: records that a table points to are taken out of it
// in the ways C does. Where the last one goes, no element is left with its
// released block, and no record is in two elements.
// RUN: %weavec_cc -std=gnu17 -g -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s --implicit-check-not=BAD
// RUN: %weavec_cc -std=gnu17 -g -O1 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s --implicit-check-not=BAD
// RUN: %weavec_cc -std=gnu17 -g -O0 -fweavec-safe %s -o %t.debug
// RUN: %t.debug | FileCheck %s --implicit-check-not=BAD
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct Rec {
  char *WEAVEC_OWNED name;
} Rec;
typedef struct {
  Rec * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap;
} Tab;
typedef struct {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap;
} Str;
Tab other;
Rec *WEAVEC_OWNED kept;
static void drop(Rec *WEAVEC_OWNED r) {
  if (!r)
    return;
  free(r->name);
  free(r);
}
void ext(Rec *WEAVEC_OWNED r);
void a(Tab *t, int i) {
  Rec *r = t->at[i];
  drop(r);
  t->at[i] = t->at[--t->n];
}
void b(Tab *t, int i) {
  drop(t->at[i]);
  t->n--;
  t->at[i] = t->at[t->n];
}
void c(Tab *t, int i) {
  Rec *r = t->at[i];
  ext(r);
  int last = --t->n;
  t->at[i] = t->at[last];
}
void d(Tab *t, int i) {
  Rec *r = t->at[i];
  other.at[other.n++] = r;
  t->at[i] = t->at[--t->n];
}
void e(Tab *t, int i) {
  Rec *r = t->at[i];
  drop(kept);
  kept = r;
  t->at[i] = t->at[--t->n];
}
void f(Tab *t, int i) {
  Rec **p = &t->at[i];
  drop(*p);
  *p = t->at[--t->n];
}
void g(Tab *t, int i) {
  Rec *r = t->at[i];
  if (r) {
    free(r->name);
    free(r);
  }
  t->at[i] = t->at[--t->n];
}
void h(Tab *t, int i) {
  Rec *r = t->at[i];
  if (r) {
    free(r->name);
    free(r);
    t->at[i] = t->at[--t->n];
  }
}
void k(Tab *t, int i) {
  drop(t->at[i]);
  Rec *last = t->at[--t->n];
  t->at[i] = last;
}
void l(Tab *t, int i) {
  Rec *r = t->at[i];
  drop(r);
  if (t->n > 1) {
    t->at[i] = t->at[--t->n];
  } else {
    t->at[i] = NULL;
    t->n = 0;
  }
}
void m(Tab *t, int i) {
  for (int q = 0; q < t->n; q++)
    if (q == i) {
      drop(t->at[q]);
      t->at[q] = t->at[--t->n];
      break;
    }
}
void n(Tab *t, int i) {
  for (int q = 0; q < t->n; q++)
    if (q == i) {
      Rec *r = t->at[q];
      drop(r);
      t->at[q] = t->at[t->n - 1];
      t->n--;
      break;
    }
}
void o(Tab *t, int i) {
  for (int q = t->n - 1; q >= 0; q--)
    if (q >= i) {
      Rec *r = t->at[q];
      drop(r);
      t->at[q] = t->at[--t->n];
    }
}
Rec *WEAVEC_OWNED p(Tab *t, int i) {
  Rec *r = t->at[i];
  t->at[i] = t->at[--t->n];
  return r;
}
void q(Tab *t, int i) {
  Rec *r = t->at[i];
  free(r->name);
  r->name = NULL;
  free(r);
  r = t->at[--t->n];
  t->at[i] = r;
}
static void rem(Tab *t, int i) {
  Rec *r = t->at[i];
  drop(r);
  t->at[i] = t->at[--t->n];
}
void r(Tab *t, int i) { rem(t, i); }
void s(Tab *t, int i) {
  Rec *r = t->at[i];
  drop(r);
  int z = t->n - 1;
  if (i != z)
    t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void u(Tab *t, int i) {
  Rec *r = t->at[i];
  drop(r);
  int z = t->n - 1;
  t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void pp(Tab *t, int i) { drop(p(t, i)); }
void v(Tab *t, int i) {
  Rec *r = t->at[i];
  drop(r);
  memmove(&t->at[i], &t->at[i + 1], (size_t)(t->n - i - 1) * sizeof *t->at);
  t->n--;
}
void w(Tab *t, int i) {
  int k = 1;
  Rec *r = t->at[i];
  drop(r);
  memmove(&t->at[i], &t->at[k], (size_t)(t->n - k) * sizeof *t->at);
  t->n = 1;
}
WEAVEC_UNSAFE void ext(Rec *r) { drop(r); }
WEAVEC_UNSAFE static void run(const char *what, void (*fn)(Tab *, int), int i) {
  Tab t = {calloc(4, sizeof(Rec *)), 3, 4};
  for (int k = 0; k < 3; k++) {
    t.at[k] = calloc(1, sizeof(Rec));
    t.at[k]->name = strdup("x");
  }
  Rec *old = t.at[i];
  fn(&t, i);
  int bad = 0;
  for (int k = 0; k < 4; k++) {
    bad += t.at[k] == old;
    for (int m = 0; m < k; m++)
      bad += t.at[k] && t.at[m] == t.at[k];
  }
  printf("%s %d: %s\n", what, i, bad ? "BAD" : "ok");
}
int main(void) {
  other.at = calloc(9, sizeof(Rec *));
  other.cap = 9;
  for (int i = 0; i < 3; i++) {
    other.n = 0;
    run("a", a, i);
    run("b", b, i);
    run("c", c, i);
    run("d", d, i);
    run("e", e, i);
    run("f", f, i);
    run("g", g, i);
    run("h", h, i);
    run("k", k, i);
    run("l", l, i);
    run("m", m, i);
    run("n", n, i);
    run("o", o, i);
    run("p", pp, i);
    run("q", q, i);
    run("r", r, i);
    run("s", s, i);
    run("u", u, i);
    run("v", v, i);
    run("w", w, i);
  }
  // CHECK: done
  puts("done");
}
