// RFC 0043 amendment 25: a function that clears the struct it is given, or
// assigns each member, initializes it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// (RFC 0041 amendment 48.)
// RUN: %weavec_cc -fno-builtin -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct stack {
  int *WEAVEC_OWNED data;
  size_t len, cap;
  char tag[8];
};
struct person {
  char *WEAVEC_OWNED name;
  int age;
};

void members(struct stack *s) {
  s->data = NULL;
  s->len = s->cap = 0;
  s->tag[0] = '\0';
}
void literal(struct stack *s) { *s = (struct stack){.cap = 1}; }
void cleared(struct stack *s) { memset(s, 0, sizeof *s); }
int opened(struct stack *s, size_t n) {
  memset(s, 0, sizeof *s);
  s->data = calloc(n, sizeof *s->data);
  if (!s->data)
    return -1;
  s->cap = n;
  return 0;
}
void handed(struct stack *s) { members(s); }
void named(struct person *p, const char *WEAVEC_NULL_TERMINATED n, int age) {
  p->name = strdup(n);
  p->age = age;
}
void dropped(struct stack *WEAVEC_DROPS s) {
  free(s->data);
  members(s);
}

// Some members only, and one read before it is set.
void renamed(struct person *p, const char *WEAVEC_NULL_TERMINATED n) {
  p->name = strdup(n); // expected-error {{'p->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
void read_first(struct stack *s) {
  if (s->data)
    s->data[0] = 0;
  memset(s, 0, sizeof *s); // expected-error {{'s->data' is cleared while it may still own its block [weavec-safe:owner-leak]}}
}

// The caller knows what the struct holds.
void uses(void) {
  struct stack s;
  if (opened(&s, 4) != 0) {
    dropped(&s);
    return;
  }
  dropped(&s);
  members(&s);
  if (opened(&s, 8) == 0)
    literal(&s); // expected-error {{'s.data' is initialized again by 'literal' while it may still own its block [weavec-safe:owner-leak]}}
  if (opened(&s, 8) == 0)
    handed(&s); // expected-error {{'s.data' is initialized again by 'handed' while it may still own its block [weavec-safe:owner-leak]}}
}
