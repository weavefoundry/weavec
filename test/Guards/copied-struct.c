// RFC 0043 amendment 330: structs that are copied, and then given owners of
// their own, in every mode.
// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe -Werror %s -o %t.fast
// RUN: env WEAVEC_RT_LEAKS=1 %t.fast | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: env WEAVEC_RT_LEAKS=1 %t.full | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O1 -g -fweavec-safe -fweavec-checks=verify %s -o %t.verify
// RUN: env WEAVEC_RT_LEAKS=1 %t.verify | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 -g -fweavec-safe %s -o %t.slow
// RUN: env WEAVEC_RT_LEAKS=1 %t.slow | FileCheck %s

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct Item {
  int a, b;
  char *WEAVEC_OWNED name;
  struct Item *WEAVEC_OWNED next;
} Item;
static void drop(Item *WEAVEC_OWNED r) {
  while (r) {
    Item *n = r->next;
    free(r->name);
    free(r);
    r = n;
  }
}
static Item *WEAVEC_OWNED copy_list(const Item *r) {
  if (!r)
    return NULL;
  Item *n = malloc(sizeof *n);
  if (!n)
    return NULL;
  *n = *r;
  n->name = strdup(r->name ? r->name : "");
  if (!n->name) {
    free(n);
    return NULL;
  }
  n->next = copy_list(r->next);
  return n;
}
static Item *WEAVEC_OWNED copy_one(Item *r) {
  Item *n = malloc(sizeof *n);
  if (!n)
    return NULL;
  *n = *r;
  n->next = NULL;
  if (n->name)
    n->name = strdup(n->name);
  return n;
}
static int sum(const Item *w) {
  Item c = *w;
  c.a++;
  c.b += c.a;
  return c.b;
}
static void copy_into(Item *to, const Item *from) {
  free(to->name);
  drop(to->next);
  *to = *from;
  to->name = from->name ? strdup(from->name) : NULL;
  to->next = copy_list(from->next);
}
int main(void) {
  Item *l = NULL;
  for (int i = 0; i < 4; i++) {
    Item *n = calloc(1, sizeof *n);
    char b[8];
    snprintf(b, 8, "n%d", i);
    n->name = strdup(b);
    n->a = i;
    n->b = i * i;
    n->next = l;
    l = n;
  }
  Item *m = copy_list(l), *k = copy_one(l);
  free(l->name);
  l->name = strdup("changed");
  printf("%s %s %d %s\n", l->name, m ? m->name : "", m ? m->b : 0,
         k ? k->name : "");
  if (m)
    copy_into(m, l);
  int t = 0;
  for (Item *r = m; r; r = r->next) {
    printf("%s ", r->name);
    t += sum(r);
  }
  printf("%d\n", t);
  drop(l);
  drop(m);
  drop(k);
}

// CHECK: changed n3 9 n3
// CHECK-NEXT: changed n2 n1 n0 24
