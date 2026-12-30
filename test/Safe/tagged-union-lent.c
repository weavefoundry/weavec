// RFC 0054 amendment 35: a call is lent a part of a tagged union's member,
// which the callee does not keep.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

enum kind { NIL, NUM, SMALL, PAIR, LIST };
struct value;
struct list {
  struct value *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) items;
  size_t n;
};
struct pair { int a, b; };
struct value {
  enum kind kind;
  union {
    double num WEAVEC_WHEN(NUM);
    char small[16] WEAVEC_WHEN(SMALL);
    struct pair pair WEAVEC_WHEN(PAIR);
    struct list list WEAVEC_WHEN(LIST);
  } as WEAVEC_TAGGED_BY(kind);
};

void clear(struct value *v);
void list_free(struct list *WEAVEC_DROPS l);
int parse(const char *WEAVEC_NULL_TERMINATED s, double *out);
void upper(char *s, size_t n);
void swap(int *a, int *b);
size_t length(const struct list *l);
struct value *at(struct list *l WEAVEC_LIFETIMEBOUND, size_t i);
int *second(struct pair *p WEAVEC_LIFETIMEBOUND);
int shown(const char *format, ...) __attribute__((format(printf, 1, 2)));
void keep(struct pair *WEAVEC_ESCAPES p);
void any(void *p);
void grow(struct list *l, struct value *v);

// A struct, a number, an array and a part of them.
int uses(struct value *v) {
  switch (v->kind) {
  case NUM:
    return parse("1", &v->as.num);
  case SMALL:
    snprintf(v->as.small, sizeof v->as.small, "%d", 3);
    upper(v->as.small, sizeof v->as.small);
    strcpy(v->as.small, "text");
    if (v->as.small[0] == 't')
      (void)strcpy(v->as.small, "more"), upper(v->as.small, 1);
    upper(&v->as.small[1], 2);
    shown("%s", v->as.small);
    return (int)strlen(v->as.small) + (int)strtol(v->as.small, NULL, 10);
  case PAIR:
    swap(&v->as.pair.a, &v->as.pair.b);
    return sscanf("7 8", "%d %d", &v->as.pair.a, &(v->as.pair.b));
  case LIST:
    return (int)length(&v->as.list);
  default:
    return 0;
  }
}
// Amendment 37: a result that is used points into the member.
size_t results(struct value *v) {
  if (v->kind != SMALL)
    return 0;
  const char *made = strcpy(v->as.small, "text"); // expected-error {{the address of 'small' would outlive the check of 'kind'}}
  return strlen(made) + strlen(({ strcpy(v->as.small, "text"); })); // expected-error {{the address of 'small' would outlive the check of 'kind'}}
}
void ends(struct value *v) {
  if (v->kind == LIST)
    list_free(&v->as.list);
  v->kind = NIL;
}
int through(int (*f)(struct list *l), struct value *v) {
  return f(&v->as.list);
}

// What the list owns is not in the union.
int item(struct value *v) {
  struct value *first = at(&v->as.list, 0);
  return first != NULL && first->kind == NUM;
}
int itemAfter(struct value *v) {
  struct value *first = at(&v->as.list, 0);
  clear(v);
  return first->kind; // expected-error {{'first' was taken from 'v' before the call to 'clear', which may release or replace what 'v' owns [weavec-safe:stale-borrow]}}
}

// The address goes elsewhere, or comes back.
int variable(struct value *v) {
  struct list *l = &v->as.list; // (tagged-union-named.c)
  return (int)l->n;
}
int chosen(struct value *v, struct list *other) {
  return (int)length(v->kind == LIST ? &v->as.list : other); // expected-error {{the address of 'list' would outlive the check of 'kind' [weavec-safe:union-pointer]}}
}
int result(struct value *v) {
  return *second(&v->as.pair); // expected-error {{the address of 'pair' would outlive the check of 'kind' [weavec-safe:union-pointer]}}
}
void kept(struct value *WEAVEC_ESCAPES v) {
  keep(&v->as.pair); // expected-error {{the address of 'pair' would outlive the check of 'kind' [weavec-safe:union-pointer]}}
}
// (Amendment 56: numbers are bytes to whoever reads them.)
void put(const void *WEAVEC_SIZED_BY(n) p, size_t n);
void numbers(struct value *v) {
  if (v->kind == SMALL)
    put(v->as.small, sizeof v->as.small);
  if (v->kind == NUM) {
    put(&v->as.num, sizeof v->as.num);
    any(&v->as.num);
  }
}
void untyped(struct value *v) {
  any(&v->as.pair); // expected-error {{the address of 'pair' would outlive the check of 'kind' [weavec-safe:union-pointer]}}
}
long scanned(struct value *v) {
  char *end;
  const char *x = strchr(v->as.small, 'x'); // expected-error {{the address of 'small' would outlive the check of 'kind' [weavec-safe:union-pointer]}}
  return strtol(v->as.small, &end, 10) + (x != NULL); // expected-error {{the address of 'small' would outlive the check of 'kind' [weavec-safe:union-pointer]}}
}
void twice(struct value *v) {
  grow(&v->as.list, v); // expected-error {{'v' and '&v->as.list' overlap, and 'grow' may change owners through argument 1 [weavec-safe:call-alias]}}
}
