// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe -DRUN %s -o %t0
// RUN: %t0 | FileCheck %s
// RUN: not --crash %t0 late 2>&1 | FileCheck --check-prefix=LATE %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -DRUN %s -o %t2
// RUN: %t2 | FileCheck %s
// RUN: not --crash %t2 late 2>&1 | FileCheck --check-prefix=LATE %s

// RFC 0054 amendment 50: a local may name a member of a tagged union. Each use
// of it compares the tag again.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

enum { LIST = 1, NUMBER };
struct list {
  int n;
  char *WEAVEC_OWNED text;
};
struct number {
  double d;
  long l;
};
struct value {
  int kind;
  union {
    struct list list WEAVEC_WHEN(LIST);
    struct number number WEAVEC_WHEN(NUMBER);
  } as WEAVEC_TAGGED_BY(kind);
};

static int length(const struct list *l) { return l->n; }

int count(struct value *v) {
  if (v->kind != LIST)
    return 0;
  struct list *l = &v->as.list;
  l->n++;
  l->n += 2;
  return l->n + length(l) + (int)(sizeof *l - sizeof(struct list));
}
int late(struct value *v) {
  struct list *l = &v->as.list;
  l->n = 3;
  v->kind = NUMBER;
  // LATE: weavec: union-member at {{.*}}tagged-union-named.c:[[@LINE+1]]{{(:[0-9]+)?}}: 'list' read while 'kind' is 2
  return l->n;
}
void rename_to(struct value *v, const char *text) {
  if (v->kind != LIST)
    return;
  struct list *l = &v->as.list;
  free(l->text);
  l->text = strdup(text);
}
void whole(struct value *v) {
  struct number *n = &v->as.number;
  struct number copy = *n;
  copy.d += 1;
  *n = copy;
  n->l = (long)n->d;
}

#ifdef RUN
int main(int argc, char **argv) {
  struct value v = {LIST, {{1, NULL}}};
  struct value w = {.kind = NUMBER, .as.number = {1, 2}};
  // CHECK: 8
  printf("%d\n", count(&v));
  rename_to(&v, "text");
  // CHECK: text
  if (v.kind == LIST && v.as.list.text)
    printf("%s\n", v.as.list.text);
  whole(&w);
  // CHECK: 2.0 2
  if (w.kind == NUMBER)
    printf("%.1f %ld\n", w.as.number.d, w.as.number.l);
  free(v.as.list.text);
  v.as.list.text = NULL;
  if (argc > 1 && argv[1] != NULL)
    printf("%d\n", late(&v));
  return 0;
}
#else
// What a name of a member is not: kept, returned, changed, or another's.
struct list *kept;
void keeps(struct value *v) {
  struct list *l = &v->as.list; // expected-error {{the address of 'list' would outlive the check of 'kind' [weavec-safe:union-pointer]}}
  kept = l; // expected-error {{'v' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
}
struct list *returns(struct value *v WEAVEC_LIFETIMEBOUND) {
  struct list *l = &v->as.list; // expected-error {{the address of 'list' would outlive the check of 'kind' [weavec-safe:union-pointer]}}
  return l;
}
void moves(struct value *v, struct value *w) {
  struct list *l = &v->as.list; // expected-error {{the address of 'list' would outlive the check of 'kind' [weavec-safe:union-pointer]}}
  v = w;
  l->n = v->kind;
}
void again(struct value *v, struct value *w) {
  struct list *l = &v->as.list; // expected-error {{the address of 'list' would outlive the check of 'kind' [weavec-safe:union-pointer]}}
  l->n = 1;
  l = &w->as.list; // expected-error {{the address of 'list' would outlive the check of 'kind' [weavec-safe:union-pointer]}}
  l->n = 2;
}
int part(struct value *v) {
  struct list *l = &v->as.list; // expected-error {{the address of 'list' would outlive the check of 'kind' [weavec-safe:union-pointer]}}
  int *n = &l->n;
  return *n;
}
void twice(struct value *v) {
  if (v->kind != LIST)
    return;
  struct list *l = &v->as.list;
  free(l->text);
  free(v->as.list.text); // expected-error {{'v->as.list.text' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  v->as.list.text = NULL;
}
#endif
