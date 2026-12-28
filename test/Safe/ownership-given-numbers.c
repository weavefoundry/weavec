// RFC 0043 amendment 206: what a call cannot release, by what it is given: a
// number, or no block.

// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <ctype.h>
#include <stdlib.h>
#include <weavec.h>
struct macro { int body; struct macro *WEAVEC_OWNED next; };
struct assembler { struct macro *WEAVEC_OWNED macros; int depth; char last; };
static struct macro *find(struct macro *list WEAVEC_LIFETIMEBOUND, int n) {
  while (list && list->body != n)
    list = list->next;
  return list;
}
static void define(struct assembler *a, int n) {
  struct macro *m = calloc(1, sizeof *m);
  if (!m)
    return;
  m->body = n;
  m->next = a->macros;
  a->macros = m;
}
static void run(struct assembler *a, int n);
static void call(struct assembler *a, const struct macro *m) {
  a->last = (char)toupper(a->last);
  if (a->depth++ < 8)
    run(a, m->body);
  a->depth--;
}
static void run(struct assembler *a, int n) {
  const struct macro *m = find(a->macros, n);
  if (m)
    call(a, m);
  else
    define(a, n);
}
void start(struct assembler *a) { run(a, 1); }
struct item {
  int type;
  union {
    char *WEAVEC_OWNED text WEAVEC_WHEN(1, 2);
    int number WEAVEC_WHEN(3);
  } as WEAVEC_TAGGED_BY(type);
};
static void set(char *WEAVEC_OWNED *dst, const char *src) {
  char *copy = NULL;
  if (src) {
    copy = realloc(NULL, 2);
    if (!copy) abort();
    copy[0] = src[0];
    copy[1] = 0;
  }
  free(*dst);
  *dst = copy;
}
int set_text(struct item *node, const char *text) {
  switch (node->type) {
  case 1:
  case 2:
    set(&node->as.text, text);
    return 1;
  default:
    return 0;
  }
}
