// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %s 2>&1 | FileCheck %s
// What the notes of a leak advise: the function that takes such a struct, what
// the declaration of one that is given an owner's address has to say, and for a
// place that was last set to null, that the block is one from before.
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

enum kind { NONE, TEXT, BOX };
struct box {
  int WEAVEC_REFCOUNT refs;
  int v;
};
typedef struct {
  enum kind kind;
  union {
    char *WEAVEC_OWNED text WEAVEC_WHEN(TEXT);
    struct box *WEAVEC_OWNED box WEAVEC_WHEN(BOX);
  } u WEAVEC_TAGGED_BY(kind);
} value;
void value_free(value v);
value next(void);
void only_text(void) {
  value v = next();
  if (v.kind != TEXT)
    return;
  value_free(v);
}
// CHECK: [[@LINE-3]]:5: error: returning while 'v.u.box' may still own its block
// CHECK: note: give 'v' to 'value_free' before this: 'value_free(v);'

struct engine {
  int n;
};
struct engine *WEAVEC_OWNED engine_new(void);
void engine_stop(struct engine *WEAVEC_OWNED *e);
int run(void) {
  struct engine *e = engine_new();
  if (e == NULL)
    return 1;
  engine_stop(&e);
  return 0;
}
// CHECK: [[@LINE-2]]:3: error: returning while 'e' may still own its block
// CHECK: note: fix (likely): declare it 'struct engine *WEAVEC_OWNED *WEAVEC_DROPS e'; it releases the block

struct state {
  FILE *WEAVEC_OWNED in;
};
void reopen(struct state *s, int n) {
  while (n-- > 0) {
    if (s->in != NULL && feof(s->in)) {
      fclose(s->in);
      s->in = NULL;
    }
    if (s->in == NULL || n == 3)
      s->in = fopen("x", "r");
  }
}
// CHECK: [[@LINE-3]]:10: error: 's->in' is assigned over while it may still own its block
// CHECK-NEXT: s->in = fopen
// CHECK: [[@LINE-5]]:10: note: 's->in' may have a block from before; release it first ('fclose(s->in);')
