// A block whose first owner a helper counted, which its caller may release
// (RFC 0064, amendment 16).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct v {
  int kind;
  int refs WEAVEC_REFCOUNT;
  char *WEAVEC_OWNED s;
};
static struct v *WEAVEC_OWNED make(int kind) {
  struct v *v = calloc(1, sizeof *v);
  if (v) {
    v->kind = kind;
    v->refs = 1;
  }
  return v;
}
static struct v *WEAVEC_OWNED make2(int kind) {
  struct v *v = calloc(1, sizeof *v);
  if (!v)
    return NULL;
  v->kind = kind;
  v->refs = 1;
  return v;
}
static struct v *WEAVEC_OWNED make3(int kind) {
  struct v *v = calloc(1, sizeof *v);
  if (!v)
    abort();
  v->kind = kind;
  v->refs = 1;
  return v;
}
struct v *WEAVEC_OWNED s1(const char *s) {
  struct v *v = make(1);
  if (v && !(v->s = strdup(s))) {
    free(v);
    return NULL;
  }
  return v;
}
struct v *WEAVEC_OWNED s2(const char *s) {
  struct v *v = make2(1);
  if (!v)
    return NULL;
  if (!(v->s = strdup(s))) {
    free(v);
    return NULL;
  }
  return v;
}
struct v *WEAVEC_OWNED s3(const char *s) {
  struct v *v = make3(1);
  if (!(v->s = strdup(s))) {
    free(v);
    return NULL;
  }
  return v;
}
struct v *WEAVEC_OWNED s4(const char *s) {
  struct v *v = calloc(1, sizeof *v);
  if (!v)
    return NULL;
  v->refs = 1;
  if (!(v->s = strdup(s))) {
    free(v);
    return NULL;
  }
  return v;
}
struct v *WEAVEC_OWNED s5(const char *s) {
  struct v *v = calloc(1, sizeof *v);
  if (v)
    v->refs = 1;
  if (v && !(v->s = strdup(s))) {
    free(v);
    return NULL;
  }
  return v;
}
struct list {
  struct v *WEAVEC_OWNED first;
};
static struct v *WEAVEC_OWNED kept(struct list *l) {
  struct v *v = make(1);
  if (v && !l->first) {
    v->refs++;
    l->first = v;
  }
  return v;
}
static struct v *WEAVEC_OWNED other(struct list *l) {
  struct v *v = l->first;
  if (v)
    v->refs++;
  return v;
}
static struct v *WEAVEC_OWNED either(struct list *l, int c) {
  if (c)
    return other(l);
  return make(1);
}
static struct v *WEAVEC_OWNED wraps(void) {
  struct v *v = make2(3);
  return v;
}
void b1(struct list *l) {
  struct v *v = kept(l);
  if (v) {
    free(v->s);
// expected-error@+1 {{'v' is released by 'free', and it is one share of its block: others may have one [weavec-safe:owner-count]}}
    free(v);
  }
}
void b2(struct list *l) {
  struct v *v = other(l);
  if (v) {
    free(v->s);
// expected-error@+1 {{'v' is released by 'free', and it is one share of its block: others may have one [weavec-safe:owner-count]}}
    free(v);
  }
}
void b3(struct list *l, int c) {
  struct v *v = either(l, c);
  if (v) {
    free(v->s);
// expected-error@+1 {{'v' is released by 'free', and it is one share of its block: others may have one [weavec-safe:owner-count]}}
    free(v);
  }
}
void g1(void) {
  struct v *v = wraps();
  if (v) {
    free(v->s);
    free(v);
  }
}
/* The program compares the count: others may have a share. */
void b4(struct list *l) {
  struct v *v = wraps();
  if (v && !l->first) {
    v->refs++;
    l->first = v;
  }
  if (v) {
    free(v->s);
    free(v);
  }
}
