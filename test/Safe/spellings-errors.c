// RFC 0041 amendment 50: what is wrong in the usual form is wrong in another
// one, and a 'continue' that skips the step of a loop is seen.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
};
struct list {
  struct node *WEAVEC_OWNED head;
};
struct table {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at;
  size_t n;
};

// A `while` that counts, and something reads an element afterwards.
size_t count_released(struct table *WEAVEC_OWNED t) {
  size_t i = 0, all = 0;
  while (i < t->n) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(t->at[i]);
    i++;
  }
  all = strlen(t->at[0]);
  free(t->at);
  free(t);
  return all;
}
// `continue` skips the step.
void skips(struct table *WEAVEC_OWNED t) {
  size_t i = 0;
  while (i < t->n) {
// expected-error@+1 {{'t->at[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(t->at[i]);
    if (t->n > 3)
      continue;
    i++;
  }
  free(t->at);
  free(t);
}
void twice(struct list *l) {
  struct node *n, *next;
  for (n = l->head; n; n = next)
// expected-error@+1 {{'n' is used after it was released by 'free' [weavec-safe:owner-moved]}}
    free(n->name), next = n->next, free(n), free(n->name);
  l->head = NULL;
}
void late(const char *s) {
  char *copy;
  copy = strdup(s);
  if (!copy)
    return;
// expected-error@+1 {{'copy' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
char *late_result(const char *s) {
  char *copy;
// expected-error@+1 {{the result of 'strdup' owns a block and 'late_result' does not return an owner [weavec-safe:owner-leak]}}
  copy = strdup(s);
  return copy;
}
void left(struct list *l) {
  struct node *n;
  n = l->head;
// expected-error@+1 {{'l->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  (void)(l->head = NULL);
  if (!n)
    ;
  else
// expected-error@+2 {{'n' points into what 'l->head' owned before it was replaced [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'n->name' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(n->name);
}
int kept_test(struct list *l) {
  struct node *n = calloc(1, sizeof *n);
  int ok = n ? 1 : 0;
  if (ok)
// expected-error@+1 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
    return 1;
  return l->head == NULL;
}
void stepped(struct node *WEAVEC_OWNED n) {
  do {
// expected-error@+1 {{'n->name' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    (*n).name = NULL;
  } while (0);
  free(n);
}
