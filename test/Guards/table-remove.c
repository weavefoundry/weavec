// RFC 0043 amendments 136 and 226: where the last record of a table takes the
// place of one that was released, the two may be the same: the compiler clears
// what was moved, also where the place is written through a local.
// RUN: %weavec_cc -g -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cc -g -O1 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s
// RUN: %weavec_cc -g -O0 -fweavec-safe %s -o %t.debug
// RUN: %t.debug | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct {
  char *WEAVEC_OWNED name;
  char *WEAVEC_OWNED tag;
} Rec;
typedef struct {
  Rec *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  int n, cap;
} Val;
static void byElement(Val *v, int i) {
  free(v->at[i].name);
  free(v->at[i].tag);
  v->at[i] = v->at[--v->n];
}
static void byPointer(Val *v, int i) {
  Rec *r = &v->at[i];
  free(r->name);
  free(r->tag);
  *r = v->at[--v->n];
}
static void tested(Val *v, int i) {
  Rec *r = v->at + i;
  if (r->name) {
    free(r->name);
  }
  if (r->tag) {
    free(r->tag);
  }
  v->n--;
  *r = v->at[v->n];
}
static void closed(Val *v, int i) {
  Rec *r = &v->at[i];
  free(r->name);
  free(r->tag);
  memmove(&v->at[i], &v->at[i + 1], (size_t)(v->n - i - 1) * sizeof *v->at);
  v->n--;
  memset(&v->at[v->n], 0, sizeof *v->at);
}
static void run(const char *what, void (*removeAt)(Val *v, int i)) {
  for (int i = 0; i < 3; i++) {
    Val v = {.at = calloc(4, sizeof(Rec)), .n = 0, .cap = 4};
    if (!v.at)
      abort();
    for (; v.n < 3; v.n++) {
      char text[2] = {(char)('a' + v.n), 0};
      v.at[v.n].name = strdup(text);
      v.at[v.n].tag = strdup("t");
    }
    removeAt(&v, i);
    printf("%s %d:", what, i);
    for (int k = 0; k < v.cap; k++)
      printf(" %s", v.at[k].name ? v.at[k].name : "-");
    printf("\n");
    for (int k = 0; k < v.cap; k++) {
      free(v.at[k].name);
      free(v.at[k].tag);
    }
    free(v.at);
  }
}
int main(void) {
  // CHECK: element 0: c b - -
  // CHECK: element 1: a c - -
  // CHECK: element 2: a b - -
  run("element", byElement);
  // CHECK: pointer 0: c b - -
  // CHECK: pointer 1: a c - -
  // CHECK: pointer 2: a b - -
  run("pointer", byPointer);
  // CHECK: tested 0: c b - -
  // CHECK: tested 1: a c - -
  // CHECK: tested 2: a b - -
  run("tested", tested);
  // CHECK: closed 0: b c - -
  // CHECK: closed 1: a c - -
  // CHECK: closed 2: a b - -
  run("closed", closed);
  return 0;
}
