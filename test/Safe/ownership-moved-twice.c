// A member of an element that was moved out, and that its function moves
// again before it is assigned (RFC 0043).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct {
  char *WEAVEC_OWNED name;
  char *WEAVEC_OWNED tag;
} Rec;
typedef struct {
  Rec * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at;
  int n;
} Tab;
void look(const char *s);
void a1(Tab *t, int i) {
  Rec *r = t->at[i];
  if (!r)
    return;
  free(r->name);
// expected-error@+1 {{'r->tag' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  r->name = r->tag;
  r->name = r->tag;
  r->tag = NULL;
}
void a2(Tab *t, int i) {
  Rec *r = t->at[i];
  if (!r)
    return;
  free(r->name);
// expected-error@+1 {{'r->tag' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  r->name = r->tag;
  look(r->tag);
  r->tag = NULL;
}
void a3(Tab *t, int i) {
  Rec *r = t->at[i];
  char *p;
  if (!r)
    return;
// expected-error@+1 {{'r->tag' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  r->name = r->tag;
  p = r->name;
  r->name = r->tag;
  r->tag = p;
}
void a4(Tab *t, int i) {
  Rec *r = t->at[i];
  char *p;
  if (!r)
    return;
  free(r->name);
// expected-error@+1 {{'r->tag' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  r->name = r->tag;
  p = r->name;
  r->name = r->tag;
  r->tag = p;
}
void a5(Tab *t, int i) {
  Rec *r = t->at[i];
  char *p;
  if (!r)
    return;
  free(r->name);
  r->name = r->tag;
// expected-error@+1 {{'r->name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  p = r->name;
  r->tag = p;
}
void a6(Tab *t, int i) {
  Rec *r = t->at[i];
  char *p;
  if (!r)
    return;
  free(r->name);
  r->name = r->tag;
  p = r->name;
  r->name = NULL;
  r->tag = p;
}
void a7(Tab *t, int i) {
  Rec *r = t->at[i];
  if (!r)
    return;
  free(r->name);
  r->name = r->tag;
  r->tag = r->name;
  r->name = NULL;
}
void a8(Tab *t, int i) {
  Rec *r = t->at[i];
  if (!r)
    return;
  free(r->name);
  r->name = r->tag;
// expected-error@+1 {{'r->name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  r->tag = r->name;
}
