// A node whose other link is a member of a tagged union is released in a list
// and on its own (RFC 0043, amendment 361).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <stdlib.h>
#include <weavec.h>
struct t {
  struct t *WEAVEC_OWNED next;
  enum { A, B } kind;
  union {
    struct t *WEAVEC_OWNED item WEAVEC_WHEN(B);
    int n WEAVEC_WHEN(A);
  } WEAVEC_TAGGED_BY(kind);
  char *WEAVEC_OWNED name;
};
struct f {
  struct f *WEAVEC_OWNED next;
  struct t *WEAVEC_OWNED of;
};
struct m {
  struct t *WEAVEC_OWNED types;
  struct f *WEAVEC_OWNED fields;
};
static void tf(struct t *WEAVEC_OWNED t) {
  if (!t)
    return;
  if (t->kind == B)
    tf(t->item);
  free(t->name);
  free(t);
}
static void ff(struct f *WEAVEC_OWNED f) {
  while (f) {
    struct f *n = f->next;
    tf(f->of);
    free(f);
    f = n;
  }
}
void mf(struct m *m) {
  while (m->types) {
    struct t *t = m->types;
    m->types = t->next;
    tf(t);
  }
  ff(m->fields);
  m->fields = NULL;
}
