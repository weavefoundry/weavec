// RFC 0043 amendment 306: the address of a block's first member, in an
// initializer, and of what a function just made.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct rc {
  int WEAVEC_REFCOUNT count;
} rc;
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
  char data[];
} jstr;
static jstr *WEAVEC_OWNED jstr_alloc(int n) {
  jstr *s = malloc(sizeof *s + (size_t)n);
  if (!s)
    abort();
  s->refcnt.count = 1;
  s->len = n;
  return s;
}
jv mk1(int n) {
  jstr *s = jstr_alloc(n);
  jv r = {STR, {&s->refcnt}};
  return r;
}
jv mk2(int n) {
  jstr *s = jstr_alloc(n);
  jv r = {.kind = STR, .u.ptr = &s->refcnt};
  return r;
}
jv mk3(int n) {
  jstr *s = jstr_alloc(n);
  jv r = {NUL, {0}};
  r.kind = STR;
  r.u.ptr = &s->refcnt;
  return r;
}
jv mk4(int n) {
  jstr *s = jstr_alloc(n);
  return (jv){STR, {&s->refcnt}};
}
jv mk5(int n) {
  jv r = {STR, {&jstr_alloc(n)->refcnt}};
  return r;
}
struct holder {
  rc *WEAVEC_OWNED p;
};
struct holder mh(int n) {
  jstr *s = jstr_alloc(n);
  struct holder h = {&s->refcnt};
  return h;
}
struct holder mh2(int n) {
  jstr *s = jstr_alloc(n);
  struct holder h = {(rc *)s};
  return h;
}
struct holder mh3(int n) {
  struct holder h = {&jstr_alloc(n)->refcnt};
  return h;
}
struct holder mh4(int n) {
  struct holder h;
  h.p = &jstr_alloc(n)->refcnt;
  return h;
}
