// RFC 0043, amendment 293: members of the elements of an array that is in a
// block, released one after another before the block.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct item {
  int id;
  char *WEAVEC_OWNED name;
  char *WEAVEC_OWNED value;
};
struct node {
  struct item items[2];
  struct item one;
  int count;
};
void look(const struct node *n);
void a1(struct node *WEAVEC_OWNED t) {
  free(t->items[0].name);
  free(t->items[0].value);
  free(t->items[1].name);
  free(t->items[1].value);
  free(t->one.name);
  free(t->one.value);
  free(t);
}
void a2(struct node *WEAVEC_OWNED t) {
// expected-error@+1 {{'t->items[0].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->items[0].name);
// expected-error@+1 {{'t->items[0].value' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->items[0].value);
  look(t);
  free(t->items[1].name);
  free(t->items[1].value);
  free(t->one.name);
  free(t->one.value);
  free(t);
}
int a3(struct node *WEAVEC_OWNED t) {
// expected-error@+1 {{'t->items[0].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->items[0].name);
  free(t->items[0].value);
  int c = t->items[0].name[0];
  free(t->items[1].name);
  free(t->items[1].value);
  free(t->one.name);
  free(t->one.value);
  free(t);
  return c;
}
int a4(struct node *WEAVEC_OWNED t) {
  free(t->items[0].name);
  free(t->items[0].value);
  int c = t->items[0].id;
  free(t->items[1].name);
  free(t->items[1].value);
  free(t->one.name);
  free(t->one.value);
  free(t);
  return c;
}
void a5(struct node *WEAVEC_OWNED t, int i) {
// expected-error@+1 {{'t->items[0].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->items[0].name);
// expected-error@+1 {{'t->items[0].value' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->items[0].value);
// expected-error@+1 {{'t->items[i].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->items[i].name);
  free(t->items[1].value);
  free(t->one.name);
  free(t->one.value);
  free(t);
}
void a6(struct node *WEAVEC_OWNED t) {
// expected-error@+1 {{'t->items[0].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->items[0].name);
  free(t->items[0].value);
  free(t->items[0].name);
  free(t->items[1].value);
  free(t->one.name);
  free(t->one.value);
  free(t);
}
void a7(struct node *t) {
// expected-error@+1 {{'t->items[0].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->items[0].name);
// expected-error@+1 {{'t->items[0].value' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->items[0].value);
}
void a8(struct node *WEAVEC_OWNED t) {
// expected-error@+1 {{'t->items[0].name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->items[0].name);
// expected-error@+1 {{'t->items[0].value' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(t->items[0].value);
  struct item it = t->items[0];
  free(it.name);
  free(it.value);
  free(t->items[1].name);
  free(t->items[1].value);
  free(t->one.name);
  free(t->one.value);
  free(t);
}
