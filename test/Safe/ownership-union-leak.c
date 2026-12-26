// RFC 0043 amendment 157: a local with a tagged union is left with what the
// union holds, unless a test of the tag, or a use of another member, says that
// it holds no block.
// RUN: %weavec_cc -std=gnu23 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// expected-note@* 0+ {{explains this rule}}
// expected-note@* 0+ {{carry a fix}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

enum kind { NIL, INT, STR, LIST };
struct value {
  enum kind kind;
  union {
    int n WEAVEC_WHEN(INT);
    char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED s WEAVEC_WHEN(STR);
    struct value *WEAVEC_OWNED list WEAVEC_WHEN(LIST);
  } as WEAVEC_TAGGED_BY(kind);
};
struct value parse(const char *s);
void value_free(struct value *WEAVEC_DROPS v);
struct value make_int(int n) {
  return (struct value){.kind = INT, .as.n = n};
}

// It leaks.
int read_int(const char *s) {
  struct value v = parse(s);
  if (v.kind == INT)
    return v.as.n;
  return 0; // expected-error {{returning while 'v.as.s' may still own its block [weavec-safe:owner-leak]}} expected-note {{fix (likely): write 'value_free(&v);' before the 'return'}}
}
void put(const char *s) {
  struct value v = {.kind = STR};
  v.as.s = strdup(s);
  if (!v.as.s)
    return;
  puts(v.as.s);
} // expected-error {{'v.as.s' may still own its block when it goes out of scope [weavec-safe:owner-leak]}} expected-note {{fix (likely): write 'value_free(&v);' at the end}}
void show(struct value v) { // expected-note {{fix (likely): declare it 'struct value WEAVEC_BORROWED v'; the function gives none of its owners away}}
  if (v.kind == INT)
    printf("%d\n", v.as.n);
} // expected-error {{returning while 'v.as.s' may still own its block [weavec-safe:owner-leak]}}

// It is released, given away, or the tag says that nothing is there.
void show_lent(struct value WEAVEC_BORROWED v) {
  if (v.kind == INT)
    printf("%d\n", v.as.n);
}
int released(const char *s) {
  struct value v = parse(s);
  int n = 0;
  if (v.kind == INT)
    n = v.as.n;
  value_free(&v);
  return n;
}
int released_by_tag(const char *s) {
  struct value v = parse(s);
  if (v.kind != STR && v.kind != LIST)
    return 1;
  value_free(&v);
  return 0;
}
int by_its_use(void) {
  struct value v = make_int(3);
  return v.as.n; // (Under another tag this stops.)
}
void stored(struct value *out) {
  struct value v;
  v.kind = INT;
  v.as.n = 4;
  *out = v;
}
struct value returned(const char *s, int k) {
  struct value v = parse(s);
  if (k)
    return v;
  value_free(&v);
  return make_int(1);
}

