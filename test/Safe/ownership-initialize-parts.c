// RFC 0043 amendment 96: a function that starts a struct whose members are set
// by other functions, or are buffers that nothing sets.
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct array {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) values;
  int n;
};
void array_init(struct array *a);
void array_free(struct array *WEAVEC_DROPS a);

struct chunk {
  char *WEAVEC_OWNED code;
  int *WEAVEC_OWNED lines;
  struct array constants;
};
void chunk_init(struct chunk *c) {
  c->code = NULL;
  c->lines = NULL;
  array_init(&c->constants);
}
void chunk_free(struct chunk *WEAVEC_DROPS c) {
  free(c->code);
  free(c->lines);
  array_free(&c->constants);
  chunk_init(c);
}
void uses(void) {
  struct chunk c;
  chunk_init(&c);
  chunk_free(&c);
}

struct vm {
  int stack[256];
  int *WEAVEC_COUNTED_BY(0) top;
  char line[80];
  char *WEAVEC_OWNED source;
  int errors;
};
static void reset(struct vm *vm) { vm->errors = 0; }
void vm_init(struct vm *vm) {
  reset(vm);
  vm->top = vm->stack; // expected-error {{'vm' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  vm->source = NULL;
}

struct names {
  char *WEAVEC_OWNED name;
  char *WEAVEC_OWNED all[4];
};
void names_part(struct names *n) {
  n->name = NULL; // expected-error {{'n->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
struct pair {
  char *WEAVEC_OWNED a;
  int n;
};
static void sometimes(struct pair *p, int c) {
  if (c)
    p->n = 0;
}
void half(struct pair *p, int c) {
  sometimes(p, c);
  p->a = NULL; // expected-error {{'p->a' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
void twice(struct pair *p) {
  p->n = 0;
  p->a = NULL;
}
void lost(void) {
  struct pair p = {.a = strdup("x")};
  twice(&p); // expected-error {{'p.a' is initialized again by 'twice' while it may still own its block [weavec-safe:owner-leak]}}
}
