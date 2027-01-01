// RFC 0043 amendment 305: a function that only reads an owner out of what it
// is given stands for the read.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct rc {
  int WEAVEC_REFCOUNT count;
} rc;
static int dec(rc *WEAVEC_OWNED_IF(return == 0) c) {
  c->count--;
  return c->count == 0;
}
enum kind { NUL, NUM, STR };
typedef struct {
  enum kind kind;
  union {
    rc *WEAVEC_OWNED WEAVEC_WHEN(STR) ptr;
    double WEAVEC_WHEN(NUM) number;
  } WEAVEC_TAGGED_BY(kind) u;
} jv;
typedef struct {
  rc refcnt;
  int len;
  char *WEAVEC_OWNED data;
} jstr;
static jstr *str_ptr(jv WEAVEC_BORROWED v) {
  assert(v.kind == STR);
  return (jstr *)v.u.ptr;
}
static void str_free(jv v) {
  jstr *s = str_ptr(v);
  if (dec(&s->refcnt)) {
    free(s->data);
    free(s);
  }
}
static int str_len(jv WEAVEC_BORROWED v) { return str_ptr(v)->len; }
void val_free(jv v) {
  if (v.kind == STR)
    str_free(v);
}
struct box {
  char *WEAVEC_OWNED p;
  int n;
};
static char *box_text(struct box *b) { return b->p; }
static char *box_const(const struct box *b) { return b->p; }
void clear(struct box *b) {
  char *p = box_text(b);
  free(p);
  b->p = NULL;
}
void clear2(struct box *b) {
  free(box_text(b));
  b->p = NULL;
}
void bad1(struct box *b) {
  char *p = box_text(b);
  free(p);
// expected-error@+1 {{'b->p' is left moved when 'bad1' returns [weavec-safe:owner-moved]}}
}
void bad2(struct box *b) {
  char *p = box_text(b);
  free(p);
// expected-error@+1 {{'b->p' is used after it was moved into 'p' [weavec-safe:owner-moved]}}
  free(b->p);
  b->p = NULL;
}
int bad3(struct box *b) {
  char *p = box_text(b);
  free(b->p);
  b->p = NULL;
// expected-error@+1 {{'p' points into what 'b->p' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return p[0];
}
void bad4(struct box *b) {
  char *p = box_text(b);
// expected-error@+1 {{'b->p' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  b->p = NULL;
}
char *WEAVEC_OWNED take(struct box *b) {
  char *p = box_const(b);
  b->p = NULL;
  return p;
}
int use(struct box *b) {
  char *p = box_text(b);
  return p != NULL ? p[0] : 0;
}
int users(struct box *b, jv WEAVEC_BORROWED v) { return use(b) + str_len(v); }
