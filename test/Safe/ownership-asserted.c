// What realloc returns is stored over the pointer that it was given, and an
// assert says that it is not null: the program ends there, as it does with if
// (!p) abort() (RFC 0043, amendment 355).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -std=c17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <assert.h>
#include <stdlib.h>
#include <weavec.h>
struct tree {
  char *WEAVEC_OWNED name;
  struct tree * WEAVEC_OWNED * WEAVEC_OWNED kids;
  size_t n, cap;
};
void adds(struct tree *p, struct tree *WEAVEC_OWNED kid) {
  if (p->n == p->cap) {
    p->cap = p->cap ? 2 * p->cap : 2;
    p->kids = realloc(p->kids, p->cap * sizeof *p->kids);
    assert(p->kids);
  }
  p->kids[p->n++] = kid;
}
void compared(struct tree *p) {
  p->name = realloc(p->name, p->cap);
  assert(p->name != NULL);
}
void both(struct tree *p, int ready) {
  p->name = realloc(p->name, p->cap);
  assert(p->name && ready);
}
void another(struct tree *p) {
// expected-error@+1 {{'p->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  p->name = realloc(p->name, p->cap);
  assert(p->kids);
}
void either(struct tree *p, int ready) {
// expected-error@+1 {{'p->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  p->name = realloc(p->name, p->cap);
  assert(p->name || ready);
}
void returns(struct tree *p) {
// expected-error@+1 {{'p->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  p->name = realloc(p->name, p->cap);
  if (!p->name)
    return;
  p->name[0] = 0;
}
