// RFC 0043 amendment 271: a struct that is stored through what a call
// returns, '*slot(t, key) = value;', goes where the pointer that the call
// returned points, as '*s = value' after 's = slot(t, key)' does.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct V V;
typedef struct E {
  char *WEAVEC_OWNED key;
  V *WEAVEC_OWNED value;
  struct E *WEAVEC_OWNED next;
} E;
typedef struct {
  E *WEAVEC_OWNED first, *last;
  size_t count;
} Table;
struct V {
  int kind;
  Table table;
  long n;
  char *WEAVEC_OWNED text;
};
static void *WEAVEC_OWNED grow(void *WEAVEC_OWNED p, size_t size) {
  void *q = realloc(p, size);
  if (!q)
    exit(1);
  return q;
}
static E *find(Table *t, const char *WEAVEC_NULL_TERMINATED key) {
  for (E *e = t->first; e; e = e->next)
    if (strcmp(e->key, key) == 0)
      return e;
  return NULL;
}
static V *add(Table *t, const char *WEAVEC_NULL_TERMINATED key) {
  E *e = grow(NULL, sizeof *e);
  V *v = grow(NULL, sizeof *v);
  memset(v, 0, sizeof *v);
  e->key = strdup(key);
  if (!e->key)
    abort();
  e->value = v;
  e->next = NULL;
  if (t->last)
    t->last->next = e;
  else
    t->first = e;
  t->last = e;
  t->count++;
  return v;
}
static int make(V *v) {
  memset(v, 0, sizeof *v);
  v->text = strdup("x");
  return v->text != NULL;
}
void d1(Table *t) {
  V v;
  if (!make(&v))
    return;
  V *slot = add(t, "a");
  *slot = v;
}
void d2(Table *t) {
  V v;
  if (!make(&v))
    return;
  *add(t, "a") = v;
}
void d9(Table *t, int k) {
  V v;
  if (!make(&v))
    return;
  if (k)
    *add(t, "a") = v;
// expected-error@+1 {{'v.text' goes out of scope while it may still own its block, when 'k' is 0 [weavec-safe:owner-leak]}}
}
void d10(V *s, Table *t) {
  *add(t, "a") = *s;
  memset(s, 0, sizeof *s);
}
void d11(Table *t) { (*add(t, "a")).text = strdup("z"); }
void d12(Table *t) { *add(t, "a") = (V){.text = strdup("z")}; }
void d3(Table *t) {
  V v = {0};
  v.text = strdup("y");
  add(t, "a")->text = v.text;
}
void d4(Table *t) { add(t, "a")->text = strdup("k"); }
void d5(Table *t) {
  char *s = strdup("k");
  add(t, "a")->text = s;
}
void d6(Table *t) {
  char *s = strdup("k");
  add(t, "a")->text = s;
// expected-error@+1 {{'s' is given up again after it was moved into 'add(t, "a")->text' [weavec-safe:owner-moved]}}
  free(s);
}
void d7(Table *t) {
  V v;
  if (!make(&v))
    return;
  *add(t, "a") = v;
// expected-error@+1 {{'v.text' is used after it was moved into '*add(t, "a")' [weavec-safe:owner-moved]}}
  free(v.text);
}
void d8(Table *t) {
  V v;
  if (!make(&v))
    return;
  *add(t, "a") = v;
// expected-error@+1 {{'v' is copied while 'v.table.first' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  *add(t, "b") = v;
}
