// RFC 0043, amendment 302: a tag that is read through functions of the file.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
enum kind { NONE, ERR, TXT, NUM };
typedef struct {
  enum kind kind;
  union {
    char *WEAVEC_OWNED text WEAVEC_WHEN(ERR, TXT);
    double number WEAVEC_WHEN(NUM);
  } u WEAVEC_TAGGED_BY(kind);
} val;
static inline enum kind kind_of(val WEAVEC_BORROWED v) { return v.kind; }
static inline enum kind kind_at(const val *v) { return v->kind; }
static inline bool is_number(val WEAVEC_BORROWED v) {
  return kind_of(v) == NUM;
}
static inline bool is_error(const val *v) { return v->kind == ERR; }
enum kind hidden(val WEAVEC_BORROWED v);
val get(int n);
val by_value(int n) {
  val e = get(n);
  if (kind_of(e) == NUM)
    return (val){NUM, {.number = 1}};
  return e;
}
val by_pointer(int n) {
  val e = get(n);
  if (kind_at(&e) == NUM)
    return (val){NUM, {.number = 1}};
  return e;
}
val by_predicate(int n) {
  val e = get(n);
  if (is_number(e))
    return (val){NUM, {.number = 1}};
  return e;
}
void released(val *v) {
  if (is_error(v)) {
    free(v->u.text);
    *v = (val){NONE};
  }
}
val other_way(int n) {
  val e = get(n);
  if (kind_of(e) == ERR)
// expected-error@+1 {{returning while 'e.u.text' may still own its block [weavec-safe:owner-leak]}}
    return (val){NUM, {.number = 1}};
  return e;
}
val not_seen(int n) {
  val e = get(n);
  if (hidden(e) == NUM)
// expected-error@+1 {{returning while 'e.u.text' may still own its block [weavec-safe:owner-leak]}}
    return (val){NUM, {.number = 1}};
  return e;
}
val of_another(int n) {
  val e = get(n), f = get(n + 1);
  if (kind_of(f) == NUM)
// expected-error@+1 {{returning while 'e.u.text' may still own its block [weavec-safe:owner-leak]}}
    return f;
// expected-error@+1 {{returning while 'f.u.text' may still own its block [weavec-safe:owner-leak]}}
  return e;
}
