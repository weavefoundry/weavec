// RFC 0064 amendment 1: a label of a `switch` on a tag says which members of
// the unions hold nothing, as a comparison does.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <stdlib.h>
#include <weavec.h>

enum kind { NUM, STR, PAIR, NIL };
struct str {
  int WEAVEC_REFCOUNT refs;
};
struct value {
  enum kind kind;
  union {
    double num WEAVEC_WHEN(NUM);
    struct str *WEAVEC_OWNED str WEAVEC_WHEN(STR);
    struct str *WEAVEC_OWNED pair WEAVEC_WHEN(PAIR);
  } as WEAVEC_TAGGED_BY(kind);
};

struct value each(struct value WEAVEC_BORROWED v) {
  switch (v.kind) {
  case STR:
    v.as.str->refs++;
    break;
  case PAIR:
    v.as.pair->refs++;
    break;
  case NUM:
  case NIL:
    break;
  }
  return v;
}
struct value others(struct value WEAVEC_BORROWED v) {
  switch (v.kind) {
  case STR:
    v.as.str->refs++;
    return v;
  case PAIR:
    v.as.pair->refs++;
    return v;
  default:
    return v;
  }
}
struct value range(struct value WEAVEC_BORROWED v) {
  switch (v.kind) {
  case STR ... PAIR:
    abort();
  default:
    return v;
  }
}

struct value forgotten(struct value WEAVEC_BORROWED v) {
  switch (v.kind) {
  case STR:
    v.as.str->refs++;
    break;
  default:
    break;
  }
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'v' is lent for this call, and 'v.as.pair' is returned as an owner [weavec-safe:owner-source]
  return v;
}
struct value wrong(struct value WEAVEC_BORROWED v) {
  switch (v.kind) {
  case PAIR:
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'v' is lent for this call, and 'v.as.pair' is returned as an owner [weavec-safe:owner-source]
    return v;
  case STR ... STR:
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'v' is lent for this call, and 'v.as.str' is returned as an owner [weavec-safe:owner-source]
    return v;
  default:
    abort();
  }
}
struct value past(struct value WEAVEC_BORROWED v) {
  switch (v.kind) {
  case STR:
    abort();
  }
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'v' is lent for this call, and 'v.as.pair' is returned as an owner [weavec-safe:owner-source]
  return v;
}
