// Counted objects that an array owns, each of which a loop gives up with a
// plain 'if (--o->refs == 0)' before the array is released (RFC 0043
// amendment 316).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct v {
  int refs WEAVEC_REFCOUNT;
  char *WEAVEC_OWNED s;
};
struct l {
  struct v * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(n) v;
  size_t n;
};
void v_free(struct v *WEAVEC_OWNED v) {
  free(v->s);
  free(v);
}
void a(struct l *WEAVEC_OWNED l) {
  for (size_t i = 0; i < l->n; i++)
    if (l->v[i] && --l->v[i]->refs == 0)
      v_free(l->v[i]);
  free(l->v);
  free(l);
}
void b(struct l *WEAVEC_OWNED l) {
  for (size_t i = 0; i < l->n; i++) {
    struct v *v = l->v[i];
    if (v && --v->refs == 0)
      v_free(v);
  }
  free(l->v);
  free(l);
}
void c(struct l *WEAVEC_OWNED l) {
  for (size_t i = 0; i < l->n; i++)
    if (--l->v[i]->refs == 0) {
      free(l->v[i]->s);
      free(l->v[i]);
    }
  free(l->v);
  free(l);
}
void d(struct l *WEAVEC_OWNED l) {
  for (size_t i = 0; i < l->n; i++)
    if (l->v[i])
      if (--l->v[i]->refs == 0) {
        free(l->v[i]->s);
        free(l->v[i]);
      }
  free(l->v);
  free(l);
}
// Afterwards none of them may be read, and each block goes with its members.
int e(struct l *WEAVEC_OWNED l) {
  for (size_t i = 0; i < l->n; i++)
// expected-error@+1 {{'l->v[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    if (--l->v[i]->refs == 0) {
      free(l->v[i]->s);
      free(l->v[i]);
    }
  int r = l->v[0]->refs;
  free(l->v);
  free(l);
  return r;
}
void f(struct l *WEAVEC_OWNED l) {
  for (size_t i = 0; i < l->n; i++) {
// expected-error@+1 {{'l->v[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    if (--l->v[i]->refs == 0) {
      free(l->v[i]->s);
      free(l->v[i]);
    }
// expected-error@+1 {{'l->v[i]->refs++' counts a share of 'l->v[i]' that no owner takes on some path before 'i' goes out of scope [weavec-safe:owner-count]}}
    l->v[i]->refs++;
  }
  free(l->v);
  free(l);
}
