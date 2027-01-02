// RFC 0043 amendment 140: a struct whose union may own a block is released, and
// nothing in the function reads the tag that says whether it does.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %s -Xclang -verify
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

enum kind { NONE, TEXT, LIST };
struct value {
  enum kind kind;
  union {
    char *WEAVEC_OWNED WEAVEC_WHEN(TEXT) text;
    long number;
    struct value *WEAVEC_OWNED WEAVEC_WHEN(LIST) first;
  } WEAVEC_TAGGED_BY(kind) as;
  int line;
};
struct entry {
  struct value value;
  int key;
};

void entry_free(struct entry *WEAVEC_OWNED e) {
  if (!e)
    return;
  e->key = 0;
  e->value.line = 0;
  free(e); // expected-error {{'e->value.as.text' may own a block when 'e' is released, and 'e->value.kind', which says so, is not read [weavec-safe:owner-leak]}}
  // expected-note@-1 {{release what the union holds first: 'if (e->value.kind == TEXT) free(e->value.as.text);'}}
  // expected-note@-2 {{'weavec explain owner-leak' explains this rule}}
}
void value_free(struct value *WEAVEC_OWNED v) {
  if (v == NULL)
    return;
  free(v); // expected-error {{'v->as.text' may own a block when 'v' is released, and 'v->kind', which says so, is not read [weavec-safe:owner-leak]}}
  // expected-note@-1 {{release what the union holds first: 'if (v->kind == TEXT) free(v->as.text);'}}
}

static void clear(struct value *v) {
  if (v->kind == TEXT)
    free(v->as.text);
  else if (v->kind == LIST && v->as.first)
    abort();
  v->kind = NONE;
}
void cleared(struct entry *WEAVEC_OWNED e) {
  clear(&e->value);
  free(e);
}
void cleared_whole(struct value *WEAVEC_OWNED v) {
  clear(v);
  free(v);
}
struct value moved(struct entry *WEAVEC_OWNED e) {
  struct value v = e->value;
  free(e);
  return v;
}
struct value moved_whole(struct value *WEAVEC_OWNED p) {
  struct value v = *p;
  free(p);
  return v;
}
// What the function made itself holds what it put there.
struct value *WEAVEC_OWNED made(const char *text) {
  struct value *v = calloc(1, sizeof *v);
  if (!v)
    return NULL;
  char *copy = strdup(text);
  if (!copy) {
    free(v);
    return NULL;
  }
  v->kind = TEXT;
  v->as.text = copy;
  return v;
}
