// RFC 0061 amendments 4 and 5: an owner that a call emptied, or that every
// caller gives as null, is tested where the rules cannot see that it is.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: %weavec_cc -O2 -fweavec-safe %t/f.c -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// RUN: %weavec_cc -O2 %s -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// OUT: {{^}}1 2 dropped 1 left 1{{$}}
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct msg {
  int id;
  struct msg *WEAVEC_OWNED next;
};
struct queue {
  struct msg *WEAVEC_OWNED head;
  size_t count;
};

// (Of a static function, the calls are looked at: amendment 112 of RFC 0043.)
// CHECK-LABEL: void msg_free(
void msg_free(struct msg *WEAVEC_OWNED m) {
  // (The program compares `m->next` with null here: amendment 117.)
  // CHECK-NOT: {{^}}  if (m->next)
  // CHECK: {{^}}  free(m);
  free(m);
}
static struct msg *WEAVEC_OWNED msg_new(int id) {
  struct msg *WEAVEC_OWNED m = malloc(sizeof *m);
  if (!m)
    abort();
  m->id = id;
  m->next = NULL;
  return m;
}
static void push(struct queue *q, struct msg *WEAVEC_OWNED m) {
  if (m->next)
    abort();
  m->next = q->head;
  q->head = m;
  q->count++;
}
static struct msg *WEAVEC_OWNED pop(struct queue *q) {
  struct msg *WEAVEC_OWNED m = q->head;
  if (!m)
    return NULL;
  q->head = m->next;
  m->next = NULL;
  q->count--;
  return m;
}
static void clear(struct queue *q) {
  while (q->count > 0)
    msg_free(pop(q));
}
// CHECK-LABEL: static size_t drop(
static size_t drop(struct queue *q, int id) {
  size_t dropped = 0;
  struct queue keep = {0};
  while (q->count > 0) {
    struct msg *WEAVEC_OWNED m = pop(q);
    if (m && m->id == id) {
      msg_free(m);
      dropped++;
    } else if (m) {
      push(&keep, m);
    }
  }
  // CHECK: {{^}}  if (q->head) abort();
  // CHECK-NEXT: {{^}}  *q = keep;
  *q = keep;
  return dropped;
}
// CHECK-LABEL: static int first(
static int first(int count) {
  // CHECK: struct queue q = {0};
  struct queue q = {0};
  for (int i = 1; i <= count; i++)
    push(&q, msg_new(i));
  clear(&q);
  // CHECK: {{^}}  { if (q.head) abort(); return 1; }
  if (count)
    return 1;
  // CHECK: {{^}}  if (q.head) abort();
  // CHECK-NEXT: {{^}}  return 0;
  return 0;
}

// Nothing emptied it on these paths: a test would stop a program that leaked.
// RUN: not %weavec check --limit=0 %s -- -DLEAKS 2>&1 | FileCheck %s --check-prefix=LEAK
#ifdef LEAKS
int one(void) {
  struct queue q = {0};
  push(&q, msg_new(1));
  push(&q, msg_new(2));
  msg_free(pop(&q));
  // LEAK: [[@LINE+3]]:3: error: returning while 'q.head' may still own its block
  // LEAK-NOT: abort
  // LEAK: {{[0-9]+}} |
  return 0;
}
int inside(struct queue *WEAVEC_OWNED q) {
  while (q->count > 0) {
    msg_free(pop(q));
    if (q->count == 3) {
      // LEAK: [[@LINE+3]]:12: error: 'q->head' may still own its block when 'q' is released
      // LEAK-NOT: fix (likely): write 'if (q->head) abort();'
      // LEAK: {{[0-9]+}} |
      free(q);
      return -1;
    }
  }
  if (q->head)
    abort();
  free(q);
  return 0;
}
int filled(void) {
  struct queue q = {0};
  clear(&q);
  push(&q, msg_new(1));
  // LEAK: [[@LINE+3]]:3: error: returning while 'q.head' may still own its block
  // LEAK-NOT: fix (likely): write 'if (q.head) abort();'
  // LEAK: {{[0-9]+}} |
  return 0;
}
#endif

int main(void) {
  struct queue q = {0};
  push(&q, msg_new(1));
  push(&q, msg_new(2));
  for (struct msg *m = q.head; m; m = m->next)
    printf("%d ", 3 - m->id);
  printf("dropped %zu ", drop(&q, 1));
  printf("left %zu\n", q.count);
  clear(&q);
  return first(3) - 1;
}
