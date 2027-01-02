// A struct with no name as a member of a tagged union, whose 'WEAVEC_WHEN'
// follows its brace (RFC 0054, amendment 62).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
enum kind { NUM, CALL };
struct node {
  enum kind kind;
  union {
    double num WEAVEC_WHEN(NUM);
    struct {
      char *WEAVEC_OWNED name;
      int n;
    } WEAVEC_WHEN(CALL);
  } WEAVEC_TAGGED_BY(kind);
};
void a1(struct node *WEAVEC_OWNED n) {
  if (n->kind == CALL)
    free(n->name);
  free(n);
}
int a2(struct node *n) { return n->kind == CALL && n->name ? n->name[0] : 0; }
void a3(struct node *n, char *WEAVEC_OWNED s) {
  if (n->kind != NUM)
    abort();
  n->kind = CALL;
  n->name = s;
  n->n = 1;
}
struct node a4(char *WEAVEC_OWNED s) {
  return (struct node){.kind = CALL, .name = s, .n = 2};
}
struct node a5(char *WEAVEC_OWNED s) {
// expected-error@+1 {{'name' is initialized while 'kind' is 0 [weavec-safe:union-pointer]}}
  return (struct node){.kind = NUM, .name = s, .n = 2};
}
// expected-error@+1 {{'n->name' may own a block when 'n' is released, and 'n->kind', which says so, is not read [weavec-safe:owner-leak]}}
void a6(struct node *WEAVEC_OWNED n) { free(n); }
void a7(struct node *WEAVEC_OWNED n) {
  if (n->kind == NUM)
    free(n->name);
  free(n);
}
void a8(struct node *n, char *WEAVEC_OWNED s) {
// expected-error@+1 {{'name' is stored before 'kind' is set, and the store of 'kind' clears it [weavec-safe:union-pointer]}}
  n->name = s;
// expected-error@+1 {{'n->name' is cleared by the store of 'kind' while it may still own its block [weavec-safe:owner-leak]}}
  n->kind = CALL;
}
