// RFC 0043 amendment 325: a function that fails before it stores anything
// through a cursor leaves the list as it was: its caller may release the
// object.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct E {
  struct E *WEAVEC_OWNED next;
  int n;
} E;
typedef struct F {
  E *WEAVEC_OWNED parts;
  int k;
} F;
typedef struct D {
  E *WEAVEC_OWNED first;
  int total;
} D;
static E *WEAVEC_OWNED mk(int n) {
  E *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->n = n;
  return e;
}
static int grow1(D *d, F *f, int len) {
  if (d->total < len)
    return -1;
  f->parts = mk(len);
  return 0;
}
static int grow2(D *d, F *f, int len) {
  if (d->total < len)
    return -1;
  E *WEAVEC_OWNED *tail = &f->parts;
  *tail = mk(len);
  return 0;
}
static int grow3(D *d, F *f, int len) {
  if (d->total < len)
    return -1;
  E *WEAVEC_OWNED *tail = &f->parts;
  while (*tail)
    tail = &(*tail)->next;
  *tail = mk(len);
  return 0;
}
static int grow4(D *d, F *f, int len) {
  if (d->total < len)
    return -1;
  E *e = mk(len);
  e->next = f->parts;
  f->parts = e;
  return 0;
}
F *WEAVEC_OWNED c1(D *d, int len) {
  F *f = calloc(1, sizeof *f);
  if (!f)
    return NULL;
  if (grow1(d, f, len) < 0) {
    free(f);
    return NULL;
  }
  return f;
}
F *WEAVEC_OWNED c2(D *d, int len) {
  F *f = calloc(1, sizeof *f);
  if (!f)
    return NULL;
  if (grow2(d, f, len) < 0) {
    free(f);
    return NULL;
  }
  return f;
}
F *WEAVEC_OWNED c3(D *d, int len) {
  F *f = calloc(1, sizeof *f);
  if (!f)
    return NULL;
  if (grow3(d, f, len) < 0) {
    free(f);
    return NULL;
  }
  return f;
}
F *WEAVEC_OWNED c4(D *d, int len) {
  F *f = calloc(1, sizeof *f);
  if (!f)
    return NULL;
  if (grow4(d, f, len) < 0) {
    free(f);
    return NULL;
  }
  return f;
}
static int init(D *d, F *f, int len) {
  f->k = len;
  return grow1(d, f, len);
}
F *WEAVEC_OWNED c5(D *d, int len) {
  F *f = calloc(1, sizeof *f);
  if (!f)
    return NULL;
  if (init(d, f, len) < 0) {
    free(f);
    return NULL;
  }
  return f;
}
F *WEAVEC_OWNED c6(D *d, int len) {
  F *f = calloc(1, sizeof *f);
  if (!f)
    return NULL;
  if (grow1(d, f, len) == 0) {
// expected-error@+1 {{'f->parts' may still own its block when 'f' is released [weavec-safe:owner-leak]}}
    free(f);
    return NULL;
  }
  return f;
}
static int grow5(D *d, F *f, int len) {
  E *WEAVEC_OWNED *tail = &f->parts;
  while (*tail)
    tail = &(*tail)->next;
  *tail = mk(len);
  if (d->total < len)
    return -1;
  return 0;
}
static int grow6(D *d, F *f, int len) {
  {
    E *WEAVEC_OWNED *tail = &f->parts;
    if (!*tail)
      *tail = mk(len);
  }
  if (d->total < len)
    return -1;
  return 0;
}
static int grow7(D *d, F *f, int len) {
  for (int i = 0; i < len; i++) {
    if (d->total < len)
      return -1;
    E *WEAVEC_OWNED *tail = &f->parts;
    while (*tail)
      tail = &(*tail)->next;
    *tail = mk(i);
  }
  return 0;
}
F *WEAVEC_OWNED i5(D *d, int len) {
  F *f = calloc(1, sizeof *f);
  if (!f)
    return NULL;
  if (grow5(d, f, len) < 0) {
// expected-error@+1 {{'f->parts' may still own its block when 'f' is released [weavec-safe:owner-leak]}}
    free(f);
    return NULL;
  }
  return f;
}
F *WEAVEC_OWNED i6(D *d, int len) {
  F *f = calloc(1, sizeof *f);
  if (!f)
    return NULL;
  if (grow6(d, f, len) < 0) {
// expected-error@+1 {{'f->parts' may still own its block when 'f' is released [weavec-safe:owner-leak]}}
    free(f);
    return NULL;
  }
  return f;
}
F *WEAVEC_OWNED i7(D *d, int len) {
  F *f = calloc(1, sizeof *f);
  if (!f)
    return NULL;
  if (grow7(d, f, len) < 0) {
// expected-error@+1 {{'f->parts' may still own its block when 'f' is released [weavec-safe:owner-leak]}}
    free(f);
    return NULL;
  }
  return f;
}
