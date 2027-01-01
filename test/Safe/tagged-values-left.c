// RFC 0054 amendment 61: what several tests of a tag leave, together.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <assert.h>
#include <stdlib.h>
#include <weavec.h>
enum { NUM, STR, ARR, OBJ };
typedef struct {
  int kind;
  union {
    double n WEAVEC_WHEN(NUM);
    char *WEAVEC_OWNED p WEAVEC_WHEN(STR, ARR);
    char *WEAVEC_OWNED q WEAVEC_WHEN(OBJ);
  } u WEAVEC_TAGGED_BY(kind);
} V;
void a1(V v) {
  if (v.kind == STR)
    free(v.u.p);
  else if (v.kind == ARR)
    free(v.u.p);
  else if (v.kind == OBJ)
    free(v.u.q);
}
void a2(V v) {
  if (v.kind == STR) {
    free(v.u.p);
    return;
  }
  if (v.kind == ARR) {
    free(v.u.p);
    return;
  }
  if (v.kind != OBJ)
    return;
  free(v.u.q);
}
void a3(V v) {
  if (v.kind != STR && v.kind != ARR && v.kind != OBJ)
    return;
  if (v.kind == OBJ)
    free(v.u.q);
  else
    free(v.u.p);
}
void b1(V v) {
  if (v.kind == STR)
    free(v.u.p);
  else if (v.kind == OBJ)
    free(v.u.q);
// expected-error@+1 {{returning while 'v.u.p' may still own its block [weavec-safe:owner-leak]}}
}
typedef struct {
  unsigned char flags;
  union {
    double n WEAVEC_WHEN(1);
    char *WEAVEC_OWNED p WEAVEC_WHEN(128, 133, 134);
  } u WEAVEC_TAGGED_BY(flags);
} W;
void a4(W w) {
  assert((w.flags & 15) == 0);
  if (w.flags == 128)
    free(w.u.p);
}
void a5(W w) {
  if (w.flags == 128)
    free(w.u.p);
  else if ((w.flags & 7) >= 5)
    free(w.u.p);
}
void a6(W w) {
  if ((w.flags & 15) == 5)
    free(w.u.p);
  else if ((w.flags & 15) == 6)
    free(w.u.p);
  else if (w.flags & 128)
    free(w.u.p);
}
// expected-error@+1 {{returning while 'w.u.p' may still own its block [weavec-safe:owner-leak]}}
void b2(W w) { assert((w.flags & 15) == 0); }
void b3(W w, unsigned char f) {
  if (w.flags == 128) {
    free(w.u.p);
    return;
  }
  w.flags = f;
  if (w.flags == 133) {
    free(w.u.p);
    return;
  }
} // The store clears it.
void set(W *w);
void b4(W w) {
  if (w.flags == 128) {
    free(w.u.p);
    return;
  }
  if (w.flags == 133) {
    free(w.u.p);
    return;
  }
  set(&w);
  if (w.flags == 134)
    free(w.u.p);
// expected-error@+1 {{returning while 'w.u.p' may still own its block [weavec-safe:owner-leak]}}
}
void a7(V *v) {
  if (v->kind == STR)
    free(v->u.p);
  else if (v->kind == ARR)
    free(v->u.p);
  else if (v->kind == OBJ)
    free(v->u.q);
  v->kind = NUM;
}
void b5(V *v) {
  if (v->kind == STR)
    free(v->u.p);
  v->kind = NUM; // (What the union held then is lost: the specification, O3.)
}
void a8(V v) {
  if (v.kind >= OBJ)
    free(v.u.q);
  else if (v.kind > NUM)
    free(v.u.p);
}
void a9(V v) {
  if (v.kind <= NUM)
    return;
  if (v.kind < OBJ)
    free(v.u.p);
  else
    free(v.u.q);
}
void b6(V v) {
  if (v.kind >= ARR) {
    if (v.kind == OBJ)
      free(v.u.q);
    else
      free(v.u.p);
  }
// expected-error@+1 {{returning while 'v.u.p' may still own its block [weavec-safe:owner-leak]}}
}
void b7(V v) {
  if (v.kind <= STR) {
    if (v.kind == STR)
      free(v.u.p);
    return;
  }
  if (v.kind == ARR)
    free(v.u.p);
// expected-error@+1 {{returning while 'v.u.q' may still own its block [weavec-safe:owner-leak]}}
}
static int heavy(V *v) { return v->kind > NUM; }
void a10(V *v) {
  if (!heavy(v))
    return;
  if (v->kind == OBJ)
    free(v->u.q);
  else
    free(v->u.p);
  v->kind = NUM;
}
void a11(W w) {
  if (128 <= w.flags)
    free(w.u.p);
}
typedef struct {
  signed char kind;
  union {
    double n WEAVEC_WHEN(1);
    char *WEAVEC_OWNED p WEAVEC_WHEN(-1, 2);
  } u WEAVEC_TAGGED_BY(kind);
} X;
void b8(X x) {
  if (x.kind > 1)
    free(x.u.p);
// expected-error@+1 {{returning while 'x.u.p' may still own its block [weavec-safe:owner-leak]}}
}
void a12(X x) {
  if (x.kind != 1)
    free(x.u.p);
}
