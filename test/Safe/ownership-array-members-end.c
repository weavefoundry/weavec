// RFC 0043 amendment 239: elements of an array that is a member, released one
// at a time, or by a loop, before the block that they are in.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct nn {
  char *WEAVEC_OWNED kids[2];
  char *WEAVEC_OWNED s;
  struct nn *WEAVEC_OWNED child;
} nn;
typedef struct {
  nn *WEAVEC_OWNED c;
} edge;
void a1(nn *WEAVEC_OWNED n) {
  free(n->kids[0]);
  free(n->kids[1]);
  free(n->s);
// expected-error@+2 {{'n->child->s' may still own its block when 'n->child' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'n->child->child' may still own its block when 'n->child' is released [weavec-safe:owner-leak]}}
  free(n->child);
  free(n);
}
void a2(nn *WEAVEC_OWNED n) {
  if (n->child)
// expected-error@+1 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
    return;
  free(n->kids[0]);
  free(n->kids[1]);
  free(n->s);
  free(n);
}
void a3(edge *e) {
  nn *n = e->c;
  if (!n)
    return;
  e->c = n->child;
  free(n->kids[0]);
  free(n->kids[1]);
  free(n->s);
  free(n);
}
void a4(edge *e) {
  nn *n = e->c;
  if (!n)
    return;
  free(n->kids[0]);
  free(n->kids[1]);
  free(n->s);
  e->c = n->child;
  free(n);
}
void a5(edge *e) {
  nn *n = e->c;
  if (!n)
    return;
  e->c = NULL;
  if (n->child) {
    e->c = n->child;
  }
  free(n->kids[0]);
  free(n->kids[1]);
  free(n->s);
  free(n);
}
void a6(edge *e) {
  nn *n = e->c;
  if (!n)
    return;
  e->c = n->child;
  free(n->s);
  for (int i = 0; i < 2; i++)
    free(n->kids[i]);
  free(n);
}
void w1(edge *e) {
  nn *n = e->c;
  if (!n)
    return;
  e->c = n->child;
// expected-error@+1 {{'n->kids[0]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(n->kids[0]);
  free(n->kids[0]);
  free(n->s);
  free(n);
}
void w2(edge *e) {
  nn *n = e->c;
  if (!n)
    return;
  e->c = n->child;
// expected-error@+1 {{'n->kids[0]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(n->kids[0]);
  if (n->kids[0])
    free(n->kids[1]);
  free(n->s);
  free(n);
}
void w3(edge *e, int i) {
  nn *n = e->c;
  if (!n)
    return;
  e->c = n->child;
// expected-error@+1 {{'n->kids[0]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(n->kids[0]);
  free(n->kids[i]);
  free(n->s);
  free(n);
}
void w4(edge *e, int i) {
  nn *n = e->c;
  if (!n)
    return;
  e->c = n->child;
  free(n->kids[0]);
  char **k = n->kids;
// expected-error@+1 {{'k[1]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(k[1]);
  free(n->s);
  free(n);
}
void w5(edge *e, int i) {
  nn *n = e->c;
  if (!n)
    return;
// expected-error@+1 {{'n->kids[0]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(n->kids[0]);
  free(n->s);
  n->s = NULL;
}
int w6(edge *e, int i) {
  nn *n = e->c;
  if (!n)
    return 0;
// expected-error@+1 {{'n->kids[0]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(n->kids[0]);
  if (i)
    return 1;
  e->c = n->child;
  free(n->s);
  free(n->kids[1]);
  free(n);
  return 0;
}
void v1(edge *e) {
  nn *n = e->c;
  if (!n)
    return;
  e->c = n->child;
  free(n->s);
  for (int i = 0; i < 2; i++)
// expected-error@+1 {{'n->kids[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(n->kids[i]);
  if (n->kids[0])
    puts(n->kids[0]);
  free(n);
}
void v2(edge *e) {
  nn *n = e->c;
  if (!n)
    return;
  e->c = n->child;
// expected-error@+1 {{'n->kids[1]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  free(n->kids[1]);
  for (int i = 0; i < 2; i++)
    free(n->kids[i]);
  free(n->s);
  free(n);
}
void v3(edge *e) {
  nn *n = e->c;
  if (!n)
    return;
  e->c = n->child;
  for (int i = 0; i < 2; i++)
    free(n->kids[i]);
  free(n->s);
  free(n);
}
void v4(edge *e) {
  nn *n = e->c;
  if (!n)
    return;
  e->c = n->child;
  for (int i = 0; i < 2; i++)
// expected-error@+1 {{'n->kids[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(n->kids[i]);
  free(n->kids[1]);
  free(n->s);
  free(n);
}
