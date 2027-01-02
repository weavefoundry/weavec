// The link of the struct that an object begins with is compared with null
// where the object is released (RFC 0043, amendment 284).
// RUN: %weavec_cc -std=gnu17 -O2 %s -o %t
// RUN: %t | FileCheck %s --check-prefix=OK
// RUN: not --crash %t leak 2>&1 | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 %s -o %t0
// RUN: %t0 | FileCheck %s --check-prefix=OK
// RUN: not --crash %t0 leak 2>&1 | FileCheck %s
// OK: ok
// CHECK: weavec: owner-leak at {{.*}}derived-released.c:{{[0-9:]+}}: 'p' is released while 'p->base.next' owns a block
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
WEAVEC_SAFE_FILE
struct shape {
  int kind;
  struct shape *WEAVEC_OWNED next;
};
struct poly {
  struct shape base;
  char *WEAVEC_OWNED label;
};
struct ops {
  void (*destroy)(struct shape *WEAVEC_OWNED s);
};
static void plain(struct shape *WEAVEC_OWNED s) { free(s); }
static void poly(struct shape *WEAVEC_OWNED s) {
  struct poly *p = (struct poly *)s;
  free(p->label);
  free(p);
}
static const struct ops table[] = {{plain}, {poly}};
static struct shape *WEAVEC_OWNED make(int kind,
                                       struct shape *WEAVEC_OWNED next) {
  if (kind == 0) {
    struct shape *s = calloc(1, sizeof *s);
    if (!s)
      abort();
    s->next = next;
    return s;
  }
  struct poly *p = calloc(1, sizeof *p);
  if (!p)
    abort();
  p->base.kind = 1;
  p->base.next = next;
  p->label = strdup("x");
  return &p->base;
}
int main(int argc, char **argv) {
  struct shape *all = make(1, make(0, make(1, NULL)));
  if (argc > 1) {
    table[all->kind].destroy(all);
    return 0;
  }
  while (all) {
    struct shape *next = all->next;
    all->next = NULL;
    table[all->kind].destroy(all);
    all = next;
  }
  puts("ok");
  return 0;
}
