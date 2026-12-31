// A block that begins with a node of a list, released: the links of the node
// are compared with null when the program runs (RFC 0043, amendment 284).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct shape {
  int kind;
  struct shape *WEAVEC_OWNED next;
};
struct poly {
  struct shape base;
  char *WEAVEC_OWNED label;
};
struct deep {
  struct poly poly;
  int *WEAVEC_OWNED more;
};
struct wide {
  int a;
  struct shape base;
  char *WEAVEC_OWNED label;
};
struct pair {
  struct shape base;
  struct shape *WEAVEC_OWNED child;
};
struct ops {
  void (*destroy)(struct shape *WEAVEC_OWNED s);
};
static void d1(struct shape *WEAVEC_OWNED s) { free(s); }
static void d2(struct shape *WEAVEC_OWNED s) {
  struct poly *p = (struct poly *)s;
  free(p->label);
  free(p);
}
void d3(struct poly *WEAVEC_OWNED p) {
  free(p->label);
  free(p);
}
static void d4(struct shape *WEAVEC_OWNED s) {
  free(((struct poly *)s)->label);
  free(s);
}
void d5(struct wide *WEAVEC_OWNED p) {
  free(p->label);
// expected-error@+1 {{'p->base.next' may still own its block when 'p' is released [weavec-safe:owner-leak]}}
  free(p);
}
static void d6(struct shape *WEAVEC_OWNED s) {
  struct poly *p = (struct poly *)s;
  if (p)
    free(p->label);
  free(p);
}
static void d7(struct shape *WEAVEC_OWNED s) {
  struct poly *p = (struct poly *)s;
  free(p->label);
  free(s);
}
static void d8(struct shape *WEAVEC_OWNED s) {
  struct deep *p = (struct deep *)s;
  free(p->poly.label);
  free(p->more);
  free(p);
}
static void d9(struct shape *WEAVEC_OWNED s) {
  struct pair *p = (struct pair *)s;
// expected-error@+1 {{'p->child' may still own its block when 'p' is released [weavec-safe:owner-leak]}}
  free(p);
}
static void da(struct shape *WEAVEC_OWNED s) {
  struct poly *p = (struct poly *)s;
// expected-error@+1 {{'p->label' may still own its block when 'p' is released [weavec-safe:owner-leak]}}
  free(p);
}
static void db(struct shape *WEAVEC_OWNED s) {
  struct poly *p = (struct poly *)s;
  p->base.next = calloc(1, sizeof *p->base.next);
  free(p->label);
// expected-error@+1 {{'p->base.next' may still own its block when 'p' is released [weavec-safe:owner-leak]}}
  free(p);
}
static const struct ops table[] = {{d1}, {d2}, {d4}, {d6}, {d7},
                                   {d8}, {d9}, {da}, {db}};
void f(struct shape *WEAVEC_OWNED all) {
  while (all) {
    struct shape *next = all->next;
    all->next = NULL;
    table[all->kind].destroy(all);
    all = next;
  }
}
void g(struct shape *WEAVEC_OWNED all) {
  while (all) {
    struct shape *next = all->next;
    d2(all);
    all = next;
  }
}
