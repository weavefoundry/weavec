// RFC 0042 amendment 27: `&s->field` is an out parameter of a call of the
// program where the parameter says of the pointer what the field does, and
// neither names a count.
// RUN: not %weavec_cc -std=c17 -fweavec-safe -fsyntax-only %s 2>&1 | FileCheck %s --implicit-check-not=error:
// RUN: %weavec_cc -std=c17 -fweavec-safe -DGOOD %s -o %t && %t
#include <stdlib.h>
#include <weavec.h>

struct entry {
  const char *error;
  const char *WEAVEC_NULL_TERMINATED name;
  int *WEAVEC_COUNTED_BY(count) items;
  int count;
  int *WEAVEC_OWNED block;
  char *end;
  char text[8];
};

static int parse(int n, const char **error) {
  *error = n < 0 ? "negative" : NULL;
  return n;
}
static void title(const char *WEAVEC_NULL_TERMINATED *out) { *out = "title"; }

int fill(struct entry *e, int n) {
  title(&e->name);
  return parse(n, &(e->error));
}

#ifdef GOOD
int main(void) {
  struct entry e = {0};
  const int good = fill(&e, 3) == 3 && e.error == NULL && e.name[0] == 't' &&
                   fill(&e, -1) == -1 && e.error[0] == 'n';
  free(e.block);
  return !good;
}
#else
// What the callee stores there of another parameter is the caller's to answer
// for (RFC 0072).
static void inside(struct entry *e, const char **out) {
  *out = e->text;
}
void borrowed(struct entry *from, struct entry *to) {
  // CHECK: field-address.c:[[@LINE+1]]:{{[0-9]+}}: error: 'from' is borrowed for this call and cannot be passed to 'inside', which keeps it where it outlives this call [weavec-safe:escape]
  inside(from, &to->error);
}

static void any(int **out) { *out = NULL; }
void owned(int *WEAVEC_OWNED *out);
void refused(struct entry *e, const char *WEAVEC_NULL_TERMINATED text) {
  // A count, or a parameter that says less than the field. (An owner:
  // ownership-slots.c.)
  // CHECK: field-address.c:[[@LINE+1]]:{{[0-9]+}}: error: the address of a pointer field cannot leave a safe function [weavec-safe:field-address]
  any(&e->items);
  owned(&e->block);
  // CHECK: field-address.c:[[@LINE+1]]:{{[0-9]+}}: error: the address of a pointer field cannot leave a safe function [weavec-safe:field-address]
  any(&e->block);
  // CHECK: field-address.c:[[@LINE+1]]:{{[0-9]+}}: error: the address of a pointer field cannot leave a safe function [weavec-safe:field-address]
  parse(1, &e->name);
  // What the library stores is a borrow of the string it is given.
  // CHECK: field-address.c:[[@LINE+1]]:{{[0-9]+}}: error: 'text' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]
  strtol(text, &e->end, 10);
  // CHECK: field-address.c:[[@LINE-6]]:{{[0-9]+}}: error: '&e->block' points to owners and parameter 1 of 'any' does not say so: the callee could overwrite one [weavec-safe:owner-source]
}
#endif
