// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %s 2>&1 | FileCheck %s
// A struct that is given away, or copied, and then used: no fix clears its
// member, which would lose the block that the program goes on to use.
// (RFC 0061 amendment 71)
#include <stdlib.h>
#include <weavec.h>

typedef struct {
  int n;
  char *WEAVEC_OWNED p;
} text;
struct slot {
  text name;
  int hash;
};
unsigned hash(text t);
void drop(text t);
struct slot *at(text t, int i);

void add(struct slot *s, text key) {
  drop(s->name);
  s->name = (text){0};
  s->hash = hash(key);
  s->name = key;
}
// CHECK: [[@LINE-2]]:13: error: 'key' is copied while 'key.p' was moved out of it and not assigned
// CHECK-NOT: key.p = NULL
// CHECK: note: choice: declare it 'text WEAVEC_BORROWED t', if the function only looks at it

int product(text a, text b, int k) {
  text first = a;
  text second = b;
  if (k) {
    free(first.p);
    first = b;
  }
  int n = first.n * second.n;
  free(first.p);
  free(second.p);
  return n;
}
// CHECK: [[@LINE-7]]:13: error: 'b' is copied while 'b.p' was moved out of it and not assigned
// CHECK-NOT: b.p = NULL
// CHECK: note: 'b' was copied here, and its block went with it: 'b' owns nothing from here on

struct slot *find(text t, int h) {
  for (struct slot *s = at(t, 0); s; s = at(t, s->hash))
    if (s->hash == h)
      return s;
  return 0;
}
// CHECK: [[@LINE-5]]:45: error: 't' is copied while 't.p' was moved out of it and not assigned
// CHECK-NOT: t.p = NULL

// A released member dangles: null is what the copy should have.
text reset(text v) {
  free(v.p);
  v.n = 0;
  return v;
}
// CHECK: [[@LINE-2]]:10: error: 'v' is copied while 'v.p' was moved out of it and not assigned
// CHECK: note: fix (certain): write 'v.p = NULL;' next

// The slot keeps its value where a copy of it is made instead: whether it is
// moved out is the program's to say (amendment 73).
struct stack {
  int top;
  int kept;
  text items[16];
};
text copy(text WEAVEC_BORROWED t);
static text *slot(struct stack *s) { return &s->items[s->top]; }
text pop(struct stack *s) {
  text *at = slot(s);
  text v = *at;
  if (s->top < s->kept)
    v = copy(v);
  s->top--;
  return v;
}
// CHECK: note: choice: write '*at = (text){0};' next, or another of its elements to swap them, if nothing reads it
text take(struct stack *s) {
  text *at = slot(s);
  text v = *at;
  s->top--;
  return v;
}
// CHECK: note: fix (certain): write '*at = (text){0};' next
