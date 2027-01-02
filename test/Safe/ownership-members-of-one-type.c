// RFC 0043 amendment 239: an element of one member is no other member.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct nn {
  char *WEAVEC_OWNED kids[2];
  char *WEAVEC_OWNED s;
  union {
    char *WEAVEC_OWNED u1;
    char *WEAVEC_OWNED u2;
  };
  struct {
    char *WEAVEC_OWNED s;
    char *WEAVEC_OWNED k[2];
  } in;
} nn;
void a1(nn *WEAVEC_OWNED n, int i) {
  free(n->s);
  free(n->kids[i]);
  n->kids[i] = NULL;
  n->s = NULL;
// expected-error@+1 {{'n->in.s' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
  free(n);
}
void a2(nn *n, int i) {
  free(n->s);
  free(n->kids[i]);
  n->kids[i] = NULL;
  n->s = NULL;
}
void a3(nn *n, int i) {
  free(n->in.s);
  free(n->in.k[i]);
  n->in.k[i] = NULL;
  n->in.s = NULL;
}
void a4(nn *n, int i) {
  free(n->in.s);
  free(n->kids[i]);
  n->kids[i] = NULL;
  n->in.s = NULL;
}
void a5(nn *n, int i) {
// expected-error@+1 {{'n->kids[0]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(n->kids[0]);
  free(n->kids[i]);
  n->kids[i] = NULL;
  n->kids[0] = NULL;
}
void a6(nn *n, nn *m, int i) {
  free(n->s);
  if (m->kids[i])
    m->kids[i][0] = 1;
  n->s = NULL;
}
void a7(nn * WEAVEC_OWNED * WEAVEC_DROPS p, int i, int j) {
// expected-error@+1 {{'p[i]->s' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(p[i]->s);
  free(p[j]->kids[i]);
  p[j]->kids[i] = NULL;
  p[i]->s = NULL;
// expected-error@+1 {{returning while '*p' may still own its block, and 'p' is WEAVEC_DROPS [weavec-safe:owner-leak]}}
}
