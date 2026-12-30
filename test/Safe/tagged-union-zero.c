// RFC 0054, amendment 55: an initializer that is zero clears a union, for
// each value of the tag.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <weavec.h>
typedef enum { V_NIL, V_BOOL, V_NUM, V_OBJ } vtag;
struct obj;
typedef struct value {
  vtag tag;
  union {
    bool b WEAVEC_WHEN(V_BOOL);
    double n WEAVEC_WHEN(V_NUM);
    struct obj *WEAVEC_BORROWED o WEAVEC_WHEN(V_OBJ);
  } as WEAVEC_TAGGED_BY(tag);
} value;
value num(double n) {
  value v = {V_NUM, {0}};
  v.as.n = n;
  return v;
} // one
value nil(void) {
  value v = {V_NIL, {0}};
  return v;
} // one
value yes(void) {
  value v = {V_BOOL, {1}};
  return v;
} // one
value bad(void) {
// expected-error@+1 {{'b' is initialized while 'tag' is 2 [weavec-safe:union-pointer]}}
  value v = {V_NUM, {1}};
  return v;
}
value zero(vtag t) {
  value v = {t, {0}};
  return v;
}                                                        // one
value lit(double n) { return (value){V_NUM, {.n = n}}; } // one
value lit0(void) { return (value){V_NUM, {0}}; }         // one
