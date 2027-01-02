// RFC 0043, amendments 290 and 292: structs that are passed by value and
// taken only with some results, in every mode.
// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe -Werror %s -o %t.fast
// RUN: env WEAVEC_RT_LEAKS=1 %t.fast | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: env WEAVEC_RT_LEAKS=1 %t.full | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 -g -fweavec-safe %s -o %t.zero
// RUN: env WEAVEC_RT_LEAKS=1 %t.zero | FileCheck %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct item {
  int id;
  char *WEAVEC_OWNED name;
};
struct tree {
  struct tree *WEAVEC_OWNED kid[2];
  struct item items[2];
  int count;
};
static bool insert(struct tree *t, struct item it) {
  if (it.id < 0)
    return false;
  if (t->count < 2) {
    free(t->items[t->count].name);
    t->items[t->count++] = it;
    return true;
  }
  const int at = it.id & 1;
  struct tree *kid = t->kid[at];
  if (kid) {
    it.id >>= 1;
    return insert(kid, it);
  }
  struct tree *made = calloc(1, sizeof *made);
  if (!made)
    return false;
  it.id >>= 1;
  if (!insert(made, it)) {
    free(made);
    return false;
  }
  t->kid[at] = made;
  return true;
}
static void drop(struct tree *WEAVEC_OWNED t) {
  if (!t)
    return;
  drop(t->kid[0]);
  t->kid[0] = NULL;
  drop(t->kid[1]);
  t->kid[1] = NULL;
  free(t->items[0].name);
  free(t->items[1].name);
  free(t);
}
// Moves what `from` holds itself to `to`, and leaves what that refuses.
static void move(struct tree *to, struct tree *from) {
  for (int i = 0; i < from->count; i++)
    if (insert(to, from->items[i]))
      from->items[i].name = NULL;
}
static int fold(struct tree *t) {
  int folded = 0;
  for (int i = 0; i < 2; i++) {
    struct tree *kid = t->kid[i];
    if (!kid || kid->kid[0] || kid->kid[1])
      continue;
    for (int k = 0; k < kid->count; k++)
      if (t->count > 2 && insert(kid, (struct item){0}))
        folded++;
    folded += kid->count;
    drop(kid);
    t->kid[i] = NULL;
  }
  return folded;
}
static bool add(struct tree *t, int id) {
  char text[16];
  snprintf(text, sizeof text, "n%d", id);
  struct item it = {id, strdup(text)};
  if (!it.name)
    return false;
  if (!insert(t, it)) {
    free(it.name);
    return false;
  }
  return true;
}
int main(void) {
  struct tree *a = calloc(1, sizeof *a), *b = calloc(1, sizeof *b);
  if (!a || !b)
    abort();
  int taken = 0;
  for (int i = 40; i > -4; i--)
    taken += add(a, i);
  add(b, 5);
  b->items[0].id = -1;
  add(b, 7);
  move(a, b);
  // CHECK: taken 41, left n5 (null)
  printf("taken %d, left %s %s\n", taken, b->items[0].name,
         b->items[1].name ? b->items[1].name : "(null)");
  // CHECK-NEXT: first n40 n39
  printf("first %s %s\n", a->items[0].name, a->items[1].name);
  // CHECK-NEXT: folded
  printf("folded %d\n", fold(a) >= 0);
  drop(a);
  drop(b);
  return 0;
}
