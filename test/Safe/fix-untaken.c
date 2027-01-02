// RFC 0061 amendment 62: a call that takes a block with some results, and whose
// result nobody reads; and a member that is released only where another is set.
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct queue {
  char *WEAVEC_OWNED at[4];
  int count;
};
static bool put(struct queue *q, char *WEAVEC_OWNED text) {
  if (q->count == 4)
    return false;
  q->at[q->count++] = text;
  return true;
}
static int store(struct queue *q, char *WEAVEC_OWNED text) {
  if (q->count == 4)
    return -1;
  q->at[q->count++] = text;
  return 0;
}
void both(struct queue *q) {
  char *text = strdup("a");
  if (!put(q, text))
    free(text);
  char *other = strdup("b");
  if (store(q, other) != 0)
    free(other);
}
void one(struct queue *q) {
  char *text = strdup("a");
  // CHECK: :[[#@LINE+1]]:3: note: fix (likely): release it where 'put' did not take it: 'if (!put(q, text)) free(text);'
  put(q, text);
}
void two(struct queue *q) {
  char *text = strdup("a");
  // CHECK: :[[#@LINE+1]]:3: note: fix (likely): release it where 'store' did not take it: 'if (store(q, text) != 0) free(text);'
  store(q, text);
}
struct task {
  void *WEAVEC_OWNED data;
  int started;
  void (*drop)(void *WEAVEC_OWNED);
};
void three(struct task *WEAVEC_OWNED t) {
  // CHECK: :[[#@LINE+2]]:{{[0-9]+}}: note: choice: if 't->data' is always null where 't->started' does not hold, say so after that 'if': 'else if (t->data) abort();'
  if (t->started)
    t->drop(t->data);
  free(t);
}
void four(struct task *WEAVEC_OWNED t) {
  if (t->started)
    t->drop(t->data);
  else if (t->data)
    abort();
  free(t);
}
// CHECK: 3 errors generated.
