// RFC 0043 amendment 307: a list that is passed by value, with its two ends in
// a struct; its last node is taken out through `prev`, and the only one by
// null in both ends.
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe %s -o %t.0
// RUN: %t.0 | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -DWRONG %s -o %t.wrong
// RUN: not --crash %t.wrong 2>&1 | FileCheck %s --check-prefix=WRONG
// CHECK: 3 0 c
// CHECK-NEXT: 3 c
// CHECK-NEXT: 2 c
// WRONG: weavec: owner-leak at {{.*}}: 'i' is taken out of 'b->first', which owns another block
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct inst {
  struct inst *WEAVEC_OWNED next;
  struct inst *prev;
  int op;
  char *WEAVEC_OWNED symbol;
};
typedef struct inst inst;
typedef struct {
  inst *WEAVEC_OWNED first;
  inst *last;
} block;
static inst *WEAVEC_OWNED inst_new(int op) {
  inst *i = calloc(1, sizeof(inst));
  if (i == NULL)
    abort();
  i->op = op;
  return i;
}
static void inst_free(struct inst *WEAVEC_OWNED i) {
  free(i->symbol);
  free(i);
}
static block inst_block(inst *WEAVEC_OWNED i) {
  block b = {i, i};
  return b;
}
int block_is_single(block WEAVEC_BORROWED b) {
  return b.first && b.first == b.last;
}
static void inst_join(inst *WEAVEC_ESCAPES a, inst *WEAVEC_OWNED b) {
  assert(a && b);
  assert(!a->next);
  assert(!b->prev);
  a->next = b;
  b->prev = a;
}
static inst *WEAVEC_OWNED block_take_last(block *b) {
  inst *i = b->last;
  if (i == 0)
    return 0;
  if (i->prev) {
    i->prev->next = i->next;
    i->next = NULL;
    b->last = i->prev;
    i->prev = 0;
  } else {
    b->first = 0;
    b->last = 0;
  }
  return i;
}
static inst *WEAVEC_OWNED block_take(block *b) {
  if (b->first == 0)
    return 0;
  inst *i = b->first;
  if (i->next) {
    i->next->prev = 0;
    b->first = i->next;
    i->next = 0;
  } else {
    b->first = 0;
    b->last = 0;
  }
  return i;
}
static void block_append(block *b, block b2) {
  if (b2.first) {
    if (b->last) {
      assert(b->first);
      inst_join(b->last, b2.first);
    } else {
      assert(!b->first);
      b->first = b2.first;
    }
    b->last = b2.last;
  }
}
block gen_noop(void) {
  block b = {0, 0};
  return b;
}
block gen_op(int op, const char *symbol) {
  block b = inst_block(inst_new(op));
  b.first->symbol = strdup(symbol);
  return b;
}
block block_join(block a, block b) {
  block c = a;
  block_append(&c, b);
  return c;
}
block gen_if(block a, block b, block c) {
  return block_join(a, block_join(b, c));
}
int count(block WEAVEC_BORROWED b) {
  int n = 0;
  for (inst *i = b.first; i; i = i->next)
    n++;
  return n;
}
void block_free(block b) {
  struct inst *next;
  for (struct inst *curr = b.first; curr; curr = next) {
    next = curr->next;
    inst_free(curr);
  }
}
block reverse(block b) {
  block out = gen_noop();
  for (inst *i; (i = block_take_last(&b));)
    out = block_join(out, inst_block(i));
  if (b.first)
    abort();
  return out;
}
block odd(block b) {
  block out = gen_noop();
  for (inst *i; (i = block_take(&b));)
    if (i->op % 2)
      out = block_join(out, inst_block(i));
    else
      inst_free(i);
  if (b.first)
    abort();
  return out;
}
int main(void) {
  block b = gen_if(gen_op(1, "a"), gen_op(2, "b"), gen_op(3, "c"));
  printf("%d %d %s\n", count(b), block_is_single(b), b.last->symbol);
#ifdef WRONG
  // (The last node is of another list.)
  block other = gen_op(4, "d");
  b.last = other.first;
  inst *taken = block_take_last(&b);
  if (taken)
    inst_free(taken);
  block_free(other);
#endif
  b = reverse(b);
  printf("%d %s\n", count(b), b.first->symbol);
  b = odd(b);
  printf("%d %s\n", count(b), b.first->symbol);
  block_free(b);
  return 0;
}
