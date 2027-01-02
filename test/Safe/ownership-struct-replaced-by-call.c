// RFC 0043, amendment 302: a struct that is copied and replaced with what a
// call makes, which reads nothing of ours.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct {
  int kind;
  char *WEAVEC_OWNED text;
} val;
struct node {
  int k;
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
  val v;
};
static inline val empty(void) { return (val){.kind = 1}; }
val fresh(void);
char *WEAVEC_OWNED make(void);
char *WEAVEC_OWNED made_of(const struct node *n);
val take1(val *p) {
  val v = *p;
  *p = empty();
  return v;
}
val take2(val *p) {
  val v = *p;
// expected-error@+1 {{'p->text' is moved out and still holds the pointer when 'fresh' runs [weavec-safe:owner-slot]}}
  *p = fresh();
  return v;
}
val take3(struct node *n) {
  val v = n->v;
// expected-error@+1 {{'n->v.text' is moved out and still holds the pointer when 'fresh' runs [weavec-safe:owner-slot]}}
  n->v = fresh();
  return v;
}
char *WEAVEC_OWNED take4(struct node *n) {
  char *t = n->name;
  n->name = make();
  return t;
}
char *WEAVEC_OWNED take5(struct node *n) {
  char *t = n->name;
  n->name = made_of(n);
  return t;
}
val take6(struct node *n) {
  val v = n->v;
// expected-error@+2 {{'n->v.text' is moved out and still holds the pointer when 'make' runs [weavec-safe:owner-slot]}}
// expected-error@+1 {{'n->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  n->name = make();
  n->v = empty();
  return v;
}
void rel1(struct node *n) {
  free(n->name);
  n->name = make();
}
void rel2(val *p) {
  free(p->text);
  *p = fresh();
}
void rel3(val *p) {
  free(p->text);
  p->text = make();
}
