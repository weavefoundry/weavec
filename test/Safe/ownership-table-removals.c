// RFC 0043 amendment 229: the ways C takes an element out of a table: the last
// one takes its place, whether the two are compared or not, or the rest move
// up. What is left in the table is never a released block.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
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
void drop(Rec *WEAVEC_OWNED r);
extern Rec *WEAVEC_OWNED kept;
void use(const Rec *r);
struct entry {
  char *WEAVEC_OWNED name;
  int v;
};
struct table {
  struct entry *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  size_t n, cap;
};
struct names {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  size_t n, cap;
};

void a1_a(Tab *t, Tab *o, int i) {
  Rec *r = t->at[i];
  o->at[o->n++] = r;
  t->at[i] = NULL;
}
void a2_a(Tab *t, Tab *o, int i) {
  Rec *r = t->at[i];
  o->at[o->n++] = r;
  t->at[i] = t->at[--t->n];
}
void a3_a(Tab *t, int i) {
  Rec *r = t->at[i];
  drop(kept);
  kept = r;
  t->at[i] = NULL;
}
void a4_a(Tab *t, int i) {
  Rec *r = t->at[i];
  drop(kept);
  kept = r;
  t->at[i] = t->at[--t->n];
}
void a5_a(Tab *t, int i, Rec * WEAVEC_OWNED * out) {
  Rec *r = t->at[i];
  *out = r;
  t->at[i] = t->at[--t->n];
}
void a6_a(Tab *t, int i) {
  Rec *r = t->at[i];
  drop(r);
  int z = t->n - 1;
  t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void a7_a(Tab *t, int i) {
  Rec *r = t->at[i];
  drop(r);
  int z = t->n - 1;
  if (i != z)
    t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void a8_a(Tab *t, int i) {
  drop(t->at[i]);
  int z = t->n - 1;
  if (i != z)
    t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void a9_a(Tab *t, int i) {
  drop(t->at[i]);
  int z = t->n - 1;
  if (i < z)
    t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void a10_a(Tab *t, int i) {
  int z = t->n - 1;
  drop(t->at[i]);
  if (i != z)
    t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void a11_a(Tab *t, int i) {
  int z = t->n - 1;
  drop(t->at[i]);
  t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void a12_a(Tab *t, int i) {
  drop(t->at[i]);
  t->n--;
  if (i != t->n)
    t->at[i] = t->at[t->n];
  t->at[t->n] = NULL;
}
void a13_a(Tab *t, int i) {
  drop(t->at[i]);
  if (t->n > 1) {
    t->at[i] = t->at[--t->n];
  } else {
    t->at[i] = NULL;
    t->n = 0;
  }
}
void a14_a(Tab *t, int i) {
  drop(t->at[i]);
  int z = t->n - 1;
  t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void a15_a(Tab *t, int i) {
  drop(t->at[i]);
  int z = --t->n;
  t->at[i] = t->at[z];
  t->at[z] = NULL;
}
void a16_a(Tab *t, int i) {
  drop(t->at[i]);
  t->at[i] = NULL;
  if (i != t->n - 1) {
    t->at[i] = t->at[t->n - 1];
    t->at[t->n - 1] = NULL;
  }
  t->n--;
}
void a17_a(Tab *t, int i) {
  drop(t->at[i]);
  if (i != t->n - 1) {
    t->at[i] = t->at[t->n - 1];
  }
  t->at[t->n - 1] = NULL;
  t->n--;
}
void a18_a(Tab *t, int i) {
  drop(t->at[i]);
  if (i < t->n - 1) {
    t->at[i] = t->at[t->n - 1];
    t->at[t->n - 1] = NULL;
  } else
    t->at[i] = NULL;
  t->n--;
}
Rec *WEAVEC_OWNED a19_a(Tab *t, int i) {
  Rec *r = t->at[i];
  t->at[i] = t->at[t->n - 1];
  t->at[t->n - 1] = NULL;
  t->n--;
  return r;
}
Rec *WEAVEC_OWNED a20_a(Tab *t, int i) {
  Rec *r = t->at[i];
  if (i != t->n - 1)
    t->at[i] = t->at[t->n - 1];
  t->at[t->n - 1] = NULL;
  t->n--;
  return r;
}
void a21_a(Tab *t, int i) {
  drop(t->at[i]);
  for (int k = i + 1; k < t->n; k++)
    t->at[k - 1] = t->at[k];
  t->at[--t->n] = NULL;
}
void a22_a(Tab *t, int i) {
  drop(t->at[i]);
  for (int k = i; k < t->n - 1; k++)
    t->at[k] = t->at[k + 1];
  t->n--;
  t->at[t->n] = NULL;
}
void a23_a(Tab *t, int i) {
  int last = t->n - 1;
  drop(t->at[i]);
  for (int k = i; k < last; k++)
    t->at[k] = t->at[k + 1];
  t->at[last] = NULL;
  t->n = last;
}
void a24_a(Tab *t, int i) {
  drop(t->at[i]);
  int k = i;
  while (k + 1 < t->n) {
    t->at[k] = t->at[k + 1];
    k++;
  }
  t->at[k] = NULL;
  t->n--;
}
void b1_b(Tab *t, Tab *o, int i) {
  Rec *r = t->at[i];
  o->at[o->n++] = r;
  t->at[i] = o->at[--o->n];
}
void b2_b(Tab *t, Tab *o, int i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  Rec *r = t->at[i];
  o->at[o->n++] = r;
  use(t->at[i]);
// expected-error@+1 {{'o->at[0]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  drop(o->at[0]);
  t->at[i] = t->at[--t->n];
}
void b3_b(Tab *t, int i, int j) {
  Rec *r = t->at[i];
  drop(kept);
  kept = r;
// expected-error@+1 {{'t->at[j]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  t->at[i] = t->at[j];
}
void b4_b(Tab *t, int i, int j) {
  Rec *r = t->at[i];
  drop(kept);
  kept = r;
  t->at[j] = t->at[--t->n];
}
void b5_b(Tab *t, int i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  drop(t->at[i]);
  int z = t->n - 1;
  if (i < z - 1)
    t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void b6_b(Tab *t, int i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  drop(t->at[i]);
  int z = t->n - 1;
  if (i == z)
    t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void b7_b(Tab *t, int i) {
  drop(t->at[i]);
  int z = t->n - 1;
  z--;
  if (i != z)
    t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void b8_b(Tab *t, int i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  drop(t->at[i]);
  int z = t->n - 1;
  i++;
  if (i != z)
    t->at[i] = t->at[z];
  t->at[z] = NULL;
  t->n = z;
}
void b9_b(Tab *t, int i) {
  drop(t->at[i]);
  if (t->n > 1) {
    t->at[i] = t->at[--t->n];
  } else {
    t->n = 0;
  }
}
void b10_b(Tab *t, int i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  drop(t->at[i]);
  if (t->n > 1) {
    use(t->at[i]);
    t->at[i] = t->at[--t->n];
  } else {
    t->at[i] = NULL;
  }
}
void b11_b(Tab *t, int i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  drop(t->at[i]);
  if (t->at[i] != NULL) {
    t->at[i] = t->at[--t->n];
  } else {
    t->at[i] = NULL;
  }
}
void b12_b(Tab *t, int i, int j) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  drop(t->at[i]);
  if (t->n > 1) {
    t->at[j] = NULL;
  } else {
    t->at[i] = NULL;
  }
}
void b13_b(Tab *t, int i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  drop(t->at[i]);
  if (t->n > 1) {
    i--;
    t->at[i] = NULL;
  } else {
    t->at[i] = NULL;
  }
}
int b14_b(Tab *t, int i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  drop(t->at[i]);
  if (t->n > 1) {
    if (t->cap)
      return 1;
    t->at[i] = NULL;
  } else {
    t->at[i] = NULL;
  }
  return 0;
}
void b15_b(Tab *t, int i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  drop(t->at[i]);
  Rec *q = t->at[t->n - 1];
  use(q);
  t->at[i] = NULL;
}
void b16_b(Tab *t, int i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  drop(t->at[i]);
  const Rec *q = *t->at;
  use(q);
  t->at[i] = NULL;
}
void b17_b(Tab *t, int i, int c) {
  while (c--) {
    drop(t->at[i]);
    if (c > 1) {
      t->at[i] = t->at[--t->n];
    } else {
      t->n = 0;
    }
  }
}
void b18_b(Tab *t, int i, int c) {
  while (c--) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    drop(t->at[i]);
    if (c > 1)
      continue;
    else
      t->at[i] = NULL;
  }
}
void b19_b(Tab *t, Rec * WEAVEC_OWNED * out, int i) {
  Rec *r = t->at[i];
  *out = r;
// expected-error@+1 {{'t->at[i + 1]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  t->at[i] = t->at[i + 1];
}
void c1_b(Tab *t, int i, int c) {
  while (c--) {
    drop(t->at[i]);
    if (c > 1) {
      t->at[i] = t->at[--t->n];
    } else {
      t->at[i] = NULL;
    }
  }
}
void c2_b(Tab *t, int i, int c) {
  drop(t->at[i]);
  if (c > 1) {
    t->at[i] = calloc(1, sizeof(Rec));
  } else if (c) {
    t->at[i] = NULL;
  } else {
    t->at[i] = kept;
    kept = NULL;
  }
}
void s1_c(struct table *t, size_t i) {
// expected-error@+1 {{'t->at[i].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->at[i].name);
  memmove(&t->at[i + 1], &t->at[i + 2], (t->n - i - 2) * sizeof t->at[i]);
  t->n--;
}
void s2_c(struct names *t, size_t i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->at[i]);
  memmove(&t->at[i + 1], &t->at[i + 2], (t->n - i - 2) * sizeof t->at[i]);
  t->n--;
}
void s3_c(struct names *t, size_t i) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->at[i]);
  for (size_t k = i + 1; k + 1 < t->n; k++)
    t->at[k] = t->at[k + 1];
  t->n--;
}
void s4_c(struct names *t, size_t i) {
  free(t->at[i]);
  memmove(&t->at[i], &t->at[i + 1], (t->n - i - 1) * sizeof t->at[i]);
  t->n--;
}
void s5_c(struct table *t, size_t i) {
  free(t->at[i].name);
  memmove(&t->at[i], &t->at[i + 1], (t->n - i - 1) * sizeof t->at[i]);
  t->n--;
}
void s6_c(struct table *t, size_t i) {
  free(t->at[i].name);
  t->n--;
  memmove(&t->at[i], &t->at[i + 1], (t->n - i) * sizeof t->at[i]);
}
