// RFC 0043 amendment 93: a function of the file that only returns null, for
// `return fail(p, …);`, may be called for what else it does.
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct parser {
  const char *error;
};
static void *WEAVEC_OWNED fail(struct parser *p) {
  p->error = "bad";
  return NULL;
}
static void *WEAVEC_OWNED maybe(struct parser *p) {
  return p->error ? NULL : malloc(4);
}
int *WEAVEC_OWNED parse(struct parser *p, int kind) {
  if (kind == 0)
    return fail(p);
  if (kind == 1)
    fail(p);
  if (kind == 2)
    maybe(p); // expected-error {{the result of 'maybe' owns a block and is not kept in an owner [weavec-safe:owner-leak]}}
  return NULL;
}
