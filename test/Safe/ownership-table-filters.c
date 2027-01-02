// RFC 0043 amendment 229: elements that leave a table while others move: the
// last one takes a place and is told where it is, or the elements that stay
// move up, one by one, over pointers and over structs.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

typedef struct Rec {
  char *WEAVEC_OWNED name;
  int pos;
} Rec;
typedef struct {
  Rec * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap, moves;
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) pos;
} Tab;
typedef struct {
  Rec *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap, moves;
} Val;
void drop(Rec *WEAVEC_OWNED r);
int is(const Rec *r);
int f(Tab *t);

void c1_a(Tab *t, int i) {
  drop(t->at[i]);
  int last = t->n - 1;
  if (i != last) {
    t->at[i] = t->at[last];
    t->at[i]->pos = i;
  }
  t->at[last] = NULL;
  t->n = last;
}
void c2_a(Tab *t, int i) {
  drop(t->at[i]);
  int last = t->n - 1;
  if (i != last) {
    t->moves++;
    t->at[i] = t->at[last];
  }
  t->at[last] = NULL;
  t->n = last;
}
void c3_a(Tab *t, int i) {
  drop(t->at[i]);
  int last = t->n - 1;
  if (i != last) {
    Rec *m = t->at[last];
    t->at[i] = m;
    m->pos = i;
  }
  t->at[last] = NULL;
  t->n = last;
}
void c4_a(Tab *t, int i) {
  drop(t->at[i]);
  int last = t->n - 1;
  if (i != last) {
    Rec *m = t->at[last];
    m->pos = i;
    t->at[i] = m;
  }
  t->at[last] = NULL;
  t->n = last;
}
void c5_a(Tab *t, Rec *r) {
  int i = r->pos;
  Rec *last = t->at[--t->n];
  t->at[i] = last;
  last->pos = i;
  t->at[t->n] = NULL;
// expected-error@+1 {{argument 1 of 'drop' is an owner and 'r' is borrowed for this call [weavec-safe:owner-source]}}
  drop(r);
}
void c6_a(Tab *t, int i) {
  Rec *r = t->at[i];
  Rec *last = t->at[t->n - 1];
  t->at[i] = last;
  last->pos = i;
  t->at[t->n - 1] = NULL;
  t->n--;
  drop(r);
}
void c7_a(Tab *t, int i) {
  Rec *r = t->at[i];
  t->n--;
  if (i < t->n) {
    t->at[i] = t->at[t->n];
    t->at[i]->pos = r->pos;
  }
  t->at[t->n] = NULL;
  drop(r);
}
void c8_a(Tab *t, int i) {
  drop(t->at[i]);
  int last = t->n - 1;
  if (i != last) {
    t->at[i] = t->at[last];
    t->pos[t->at[i]->pos] = i;
  }
  t->at[last] = NULL;
  t->n = last;
}
void d1_a(Val *t, int i) {
  free(t->at[i].name);
  int last = t->n - 1;
  if (i != last) {
    t->at[i] = t->at[last];
    t->at[i].pos = i;
  }
  t->at[last] = (Rec){0};
  t->n = last;
}
void d2_a(Val *t, int i) {
  free(t->at[i].name);
  if (i != t->n - 1)
    t->at[i] = t->at[t->n - 1];
  memset(&t->at[t->n - 1], 0, sizeof *t->at);
  t->n--;
}
void d3_a(Val *t, int i) {
  Rec *r = &t->at[i];
  free(r->name);
  int last = t->n - 1;
  if (i != last)
    *r = t->at[last];
  memset(&t->at[last], 0, sizeof *r);
  t->n--;
}
void d4_a(Val *t, int i) {
  Rec *r = &t->at[i];
  free(r->name);
  Rec *l = &t->at[t->n - 1];
  if (r != l)
    *r = *l;
  memset(l, 0, sizeof *l);
  t->n--;
}
void d5_a(Val *t, int i) {
  free(t->at[i].name);
  t->at[i].name = NULL;
  if (--t->n != i) {
    t->at[i] = t->at[t->n];
    t->at[t->n].name = NULL;
  }
}
void d6_a(Tab *t, int i) {
  drop(t->at[i]);
  t->at[i] = NULL;
  if (--t->n != i) {
    t->at[i] = t->at[t->n];
    t->at[t->n] = NULL;
  }
}
void d7_a(Tab *t, int i) {
  Rec *r = t->at[i];
  if (i < --t->n) {
    t->at[i] = t->at[t->n];
    t->at[i]->pos = i;
  }
  t->at[t->n] = NULL;
  free(r->name);
  free(r);
}
void d8_a(Tab *t, Rec *r) {
  for (int i = 0; i < t->n; i++)
    if (t->at[i] == r) {
      drop(t->at[i]);
      t->n--;
      t->at[i] = t->at[t->n];
      t->at[t->n] = NULL;
      return;
    }
}
void d9_a(Tab *t, const char *name) {
  for (int i = 0; i < t->n;) {
    if (strcmp(t->at[i]->name, name) == 0) {
      drop(t->at[i]);
      t->at[i] = t->at[--t->n];
      t->at[t->n] = NULL;
    } else
      i++;
  }
}
void e1_a(Tab *t, const char *name) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (strcmp(t->at[i]->name, name) == 0) {
      drop(t->at[i]);
      continue;
    }
    t->at[w++] = t->at[i];
  }
  for (int i = w; i < t->n; i++)
    t->at[i] = NULL;
  t->n = w;
}
void e2_a(Tab *t, const char *name) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (strcmp(t->at[i]->name, name) == 0)
      drop(t->at[i]);
    else
      t->at[w++] = t->at[i];
  }
  while (t->n > w)
    t->at[--t->n] = NULL;
}
void e1_b(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(t->at[i])) {
      drop(t->at[i]);
      continue;
    }
    t->at[w++] = t->at[i];
  }
  for (int i = w; i < t->n; i++)
    t->at[i] = NULL;
  t->n = w;
}
void e2_b(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(t->at[i]))
      drop(t->at[i]);
    else
      t->at[w++] = t->at[i];
  }
  while (t->n > w)
    t->at[--t->n] = NULL;
}
void e3_b(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(t->at[i]))
      drop(t->at[i]);
    else
      t->at[w++] = t->at[i];
  }
  t->n = w;
}
void e4_b(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(t->at[i])) {
      drop(t->at[i]);
      continue;
    }
    t->at[w++] = t->at[i];
  }
  t->n = w;
}
void e5_b(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(t->at[i])) {
      drop(t->at[i]);
      continue;
    }
    if (w != i)
      t->at[w] = t->at[i];
    w++;
  }
  t->n = w;
}
void e6_b(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = t->at[i];
    if (is(r)) {
      drop(r);
      continue;
    }
    t->at[w++] = r;
  }
  t->n = w;
}
void e7_b(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = t->at[i];
    if (is(r))
      drop(r);
    else
      t->at[w++] = r;
  }
  t->n = w;
}
void e8_b(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (!is(t->at[i])) {
      t->at[w++] = t->at[i];
    } else {
      drop(t->at[i]);
    }
  }
  t->n = w;
}
void e9_b(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(t->at[i]))
      drop(t->at[i]);
    else
      t->at[w++] = t->at[i];
  }
  memset(&t->at[w], 0, (size_t)(t->n - w) * sizeof *t->at);
  t->n = w;
}
void e10_b(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(&t->at[i]))
      free(t->at[i].name);
    else
      t->at[w++] = t->at[i];
  }
  t->n = w;
}
void e11_b(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = &t->at[i];
    if (is(r)) {
      free(r->name);
      continue;
    }
    t->at[w++] = *r;
  }
  t->n = w;
}
void e12_b(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(&t->at[i])) {
      free(t->at[i].name);
      continue;
    }
    if (w != i)
      t->at[w] = t->at[i];
    w++;
  }
  t->n = w;
}
void e13_b(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    if (is(&t->at[i]))
      free(t->at[i].name);
    else
      t->at[w++] = t->at[i];
  }
  for (int i = w; i < t->n; i++)
    t->at[i] = (Rec){0};
  t->n = w;
}
void e14_b(Tab *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = t->at[i];
    t->at[i] = NULL;
    if (is(r))
      drop(r);
    else
      t->at[w++] = r;
  }
  t->n = w;
}
void g1_c(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = &t->at[i];
    if (is(r)) {
      free(r->name);
      continue;
    }
    t->at[w++] = *r;
  }
  t->n = w;
}
void g2_c(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = &t->at[i];
    if (is(r))
      free(r->name);
    else
      t->at[w++] = *r;
  }
  t->n = w;
}
void g3_c(Val *t) {
  int w = 0;
  for (int i = 0; i < t->n; i++) {
    Rec *r = &t->at[i];
    if (is(r)) {
      free(r->name);
      continue;
    }
    if (w != i)
      t->at[w] = *r;
    w++;
  }
  t->n = w;
}
void g6_c(Val *t, int i) {
  Rec *r = &t->at[i];
  free(r->name);
  *r = t->at[--t->n];
}
void g7_c(Val *t, int i) {
  Rec *r = &t->at[i], *l = &t->at[t->n - 1];
  free(r->name);
  if (r != l)
    *r = *l;
  l->name = NULL;
  t->n--;
}
void g8_c(Val *t, int i) {
  Rec *r = &t->at[i];
  free(r->name);
  Rec *l = &t->at[--t->n];
  *r = *l;
}
void g9_c(Val *t, int i) {
  Rec *r = &t->at[i];
// expected-error@+1 {{'r->name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(r->name);
  puts(r->name);
  t->n--;
}
void h1_c(Val *t, int i) {
  Rec *r = &t->at[i];
// expected-error@+1 {{'r->name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(r->name);
  Rec x = *r;
  t->n--;
  puts(x.name);
// expected-error@+1 {{'x.name' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
void h2_c(Val *t, int i) {
  Rec *r = &t->at[i];
// expected-error@+1 {{'r->name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(r->name);
  is(r);
}
void h3_c(Val *t, int i) {
  Rec *r = &t->at[i];
  free(r->name);
  free(t->at[i].name);
  t->n--;
}
void h4_c(Val *t, int i) {
  Rec *r = &t->at[i];
// expected-error@+1 {{'r->name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(r->name);
  is(r);
  t->n--;
}
void h5_c(Val *t, int i) {
// expected-error@+1 {{'t->at[i].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->at[i].name);
  is(&t->at[i]);
  t->n--;
}
void k1_d(Tab *t, int i) {
  int last = t->n - 1;
  t->at[0] = NULL;
  if (i != last) {
    Rec *m = t->at[last];
    t->at[i] = m;
  }
  t->at[last] = NULL;
  t->n = last;
}
void k2_d(Tab *t, int i, Tab *u) {
  int last = t->n - 1;
  if (i != last) {
    Rec *m = t->at[last];
    u->at[i] = m;
  }
  t->at[last] = NULL;
  t->n = last;
}
void k3_d(Tab *t, int i, Tab *u) {
  int last = t->n - 1;
  if (i != last) {
    Rec *m = t->at[last];
    u->at[i] = m;
    t->at[last] = NULL;
  }
  t->n = last;
}
void k4_d(Tab *t, int i, Tab *u) {
  int last = t->n - 1;
  if (i != last) {
    Rec *m = t->at[last];
    u->at[i] = m;
  }
  t->n = last;
}
void k5_d(Tab *t, int i) {
  int last = t->n - 1;
  drop(t->at[i]);
  if (i != last) {
    Rec *m = t->at[last];
    t->at[i] = m;
  }
  t->n = last;
}
void k6_d(Tab *t, int i) {
  int last = t->n - 1;
  drop(t->at[i]);
  if (i != last) {
    Rec *m = t->at[last];
    t->at[i] = m;
  }
  t->at[last] = NULL;
  t->n = last;
}
void k7_d(Tab *t, int i) {
  int last = t->n - 1;
  drop(t->at[i]);
  Rec *m = t->at[last];
  if (i != last) {
    t->at[i] = m;
  }
  t->at[last] = NULL;
  t->n = last;
}
void p1_e(Tab *t) {
  int w = 0;
  for (int k = 0; k < t->n; k++) {
    Rec *r = t->at[k];
    t->at[w++] = r;
  }
  t->n = w;
}
void p2_e(Val *t) {
  int w = 0;
  for (int k = 0; k < t->n; k++) {
    Rec *r = &t->at[k];
    t->at[w++] = *r;
  }
  t->n = w;
}
void p3_e(Tab *t, int i) {
  int m = 0;
  Rec *s = NULL;
  drop(t->at[i]);
  m = t->n - 1;
  if (i != m) {
    s = t->at[m];
    t->at[i] = s;
  }
  t->at[m] = NULL;
  t->n = m;
}
void p4_e(Tab *t, int i) {
  int m = 0;
  Rec *s = NULL;
  drop(t->at[i]);
  m = t->n - 1;
  if (i != m) {
    s = t->at[m];
    s->pos = i;
    t->at[i] = s;
  }
  t->at[m] = NULL;
  t->n = m;
}
void p5_e(Tab *t, int i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  drop(t->at[i]);
  t->n--;
  if (i != t->n) {
    is(t->at[0]);
    t->at[i] = t->at[t->n];
  }
  t->at[t->n] = NULL;
}
void p6_e(Val *t, int i, Val *u) {
  int m = 0;
  free(t->at[i].name);
  m = t->n - 1;
  if (i < m) {
    u->moves++;
    u->at[0].pos = 1;
    t->at[i] = t->at[m];
  }
  t->at[m] = (Rec){0};
  t->n = m;
}
void p7_e(Tab *t) {
  int w = 0;
  for (int k = 0; k < t->n; k++) {
    if (t->at[k] == NULL)
      continue;
    if (w != k) {
      t->at[w] = t->at[k];
      t->at[k] = NULL;
    }
    w++;
  }
  t->n = w;
}
void p8_e(Tab *t) {
  int w = 0;
  for (int k = 0; k < t->n; k++)
    if (t->at[k])
      t->at[w++] = t->at[k];
  t->n = w;
}
void p9_e(Tab *t) {
  int w = 0;
  for (int k = 0; k < t->n; k++) {
    Rec *r = t->at[k];
    if (!r)
      continue;
    t->at[k] = NULL;
    t->at[w++] = r;
  }
  t->n = w;
}
void q1_e(Tab *t) {
  int w = 0;
  for (int k = 0; k < t->n; k++) {
    Rec *r = t->at[k];
    if (r)
      t->at[w++] = r;
  }
  while (w < t->n)
    t->at[w++] = NULL;
}
void h1_f(Tab *t, int i) {
  int last = t->n - 1;
  drop(t->at[i]);
  t->at[i] = NULL;
  if (i != last) {
// expected-error@+1 {{'t->at[last]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    t->at[i] = t->at[last];
    last = 0;
  }
  t->at[last] = NULL;
  t->n--;
}
void h2_f(Tab *t, int i) {
  int last = t->n - 1;
  drop(t->at[i]);
  t->at[i] = NULL;
  if (i != last) {
// expected-error@+1 {{'t->at[last]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    t->at[i] = t->at[last];
    t->pos[0] = f(t);
  }
  t->at[last] = NULL;
  t->n--;
}
void h3_f(Tab *t, int i) {
  drop(t->at[i]);
  t->at[i] = NULL;
  if (i != t->n - 1) {
// expected-error@+1 {{'t->at[t->n - 1]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    t->at[i] = t->at[t->n - 1];
    t->n = t->at[i]->pos;
  }
  t->at[t->n - 1] = NULL;
  t->n--;
}
void h4_f(Tab *t, int i) {
  drop(t->at[i]);
  t->at[i] = NULL;
  if (i != t->pos[3]) {
// expected-error@+1 {{'t->at[t->pos[3]]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    t->at[i] = t->at[t->pos[3]];
    t->pos[i] = 7;
  }
  t->at[t->pos[3]] = NULL;
}
void h5_f(Tab *t, int i) {
  drop(t->at[i]);
  t->at[i] = NULL;
  if (i != t->pos[3]) {
    t->at[i] = t->at[t->pos[3]];
    t->at[i]->pos = 7;
  }
  t->at[t->pos[3]] = NULL;
}
