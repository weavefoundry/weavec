// RFC 0043 amendment 136: what the compiler clears when an element leaves its
// array: every element past the count is null, and no other is, also where the
// element that leaves and the one that takes its place are one.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-checks=verify %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O1 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  int k;
};
struct list {
  int n;
  struct node *WEAVEC_OWNED a[6];
};
struct entry {
  char *WEAVEC_OWNED key;
  int value;
};
struct table {
  int n;
  struct entry a[6];
};

// IR-LABEL: define {{.*}}@pop(
// IR: [[TAKEN:%.*]] = load ptr, ptr [[AT:%.*]], align 8
// IR: store ptr null, ptr [[AT]], align 8
// IR: ret ptr
struct node *WEAVEC_OWNED pop(struct list *l) { return l->a[--l->n]; }
// The compiler clears nothing that the program assigns.
// IR-LABEL: define {{.*}}@pop_cleared(
// IR: store ptr null
// IR-NOT: store ptr null
// IR: ret ptr
struct node *WEAVEC_OWNED pop_cleared(struct list *l) {
  struct node *x = l->a[--l->n];
  l->a[l->n] = NULL;
  return x;
}

static void fill(struct list *l) {
  for (; l->n < 6; l->n++) {
    struct node *n = malloc(sizeof *n);
    if (!n)
      abort();
    n->k = l->n + 1;
    l->a[l->n] = n;
  }
}
static void show(const char *what, const struct list *l) {
  printf("%s:", what);
  for (int i = 0; i < 6; i++)
    printf(" %d", l->a[i] ? l->a[i]->k : -1);
  puts(".");
}
static void clear(struct list *l) {
  while (l->n > 0)
    free(l->a[--l->n]);
}
static void remove_swap(struct list *l, int i) {
  free(l->a[i]);
  l->a[i] = l->a[--l->n];
}
static void remove_swap_cleared(struct list *l, int i) {
  free(l->a[i]);
  l->a[i] = l->a[--l->n];
  l->a[l->n] = NULL;
}
static struct node *WEAVEC_OWNED take_swap(struct list *l, int i) {
  struct node *x = l->a[i];
  l->a[i] = l->a[--l->n];
  return x;
}
static struct node *WEAVEC_OWNED take_root(struct list *l) {
  struct node *root = l->a[0];
  struct node *last = l->a[l->n - 1];
  l->a[0] = last;
  l->n--;
  return root;
}
static struct node *WEAVEC_OWNED take_root_step(struct list *l) {
  struct node *root = l->a[0];
  struct node *last = l->a[--l->n];
  l->a[0] = last;
  return root;
}
static void remove_shift(struct list *l, int i) {
  free(l->a[i]);
  for (int j = i; j < l->n - 1; j++)
    l->a[j] = l->a[j + 1];
  l->n--;
}
static struct node *WEAVEC_OWNED take_shift(struct list *l, int i) {
  struct node *x = l->a[i];
  for (int j = i; j < l->n - 1; j++)
    l->a[j] = l->a[j + 1];
  l->n--;
  return x;
}
static void keep(struct list *l, int not) {
  int w = 0;
  for (int r = 0; r < l->n; r++) {
    if (l->a[r]->k % not)
      l->a[w++] = l->a[r];
    else
      free(l->a[r]);
  }
  l->n = w;
}
static void keep_local(struct list *l, int not) {
  int w = 0;
  for (int r = 0; r < l->n; r++) {
    struct node *x = l->a[r];
    if (x->k % not == 0) {
      free(x);
      continue;
    }
    l->a[w++] = x;
  }
  l->n = w;
}
static void sort(struct list *l) {
  for (int i = 1; i < l->n; i++) {
    struct node *x = l->a[i];
    int j = i - 1;
    while (j >= 0 && l->a[j]->k < x->k) {
      l->a[j + 1] = l->a[j];
      j--;
    }
    l->a[j + 1] = x;
  }
}

static void fill_table(struct table *t) {
  for (; t->n < 6; t->n++) {
    char name[2] = {(char)('a' + t->n), 0};
    t->a[t->n].key = strdup(name);
    t->a[t->n].value = t->n;
  }
}
static void show_table(const char *what, const struct table *t) {
  printf("%s:", what);
  for (int i = 0; i < 6; i++)
    printf(" %s", t->a[i].key ? t->a[i].key : "-");
  puts(".");
}
static struct entry pop_entry(struct table *t) { return t->a[--t->n]; }
static void remove_entry(struct table *t, int i) {
  free(t->a[i].key);
  t->a[i] = t->a[--t->n];
}
static void remove_shift_entry(struct table *t, int i) {
  free(t->a[i].key);
  for (int j = i; j < t->n - 1; j++)
    t->a[j] = t->a[j + 1];
  t->n--;
}
static void keep_entries(struct table *t, int not) {
  int w = 0;
  for (int r = 0; r < t->n; r++) {
    if (t->a[r].value != not)
      t->a[w++] = t->a[r];
    else
      free(t->a[r].key);
  }
  t->n = w;
}

int main(void) {
  static struct list l;
  static struct table t;
  fill(&l);
  free(pop(&l));
  free(pop_cleared(&l));
  // CHECK: pop: 1 2 3 4 -1 -1.
  show("pop", &l);
  remove_swap(&l, 1);
  // CHECK: swap: 1 4 3 -1 -1 -1.
  show("swap", &l);
  remove_swap(&l, 2);
  // CHECK: swap itself: 1 4 -1 -1 -1 -1.
  show("swap itself", &l);
  fill(&l);
  free(take_swap(&l, 0));
  // CHECK: take: 6 4 3 4 5 -1.
  show("take", &l);
  free(take_swap(&l, 4));
  // CHECK: take itself: 6 4 3 4 -1 -1.
  show("take itself", &l);
  free(take_root(&l));
  // CHECK: root: 4 4 3 -1 -1 -1.
  show("root", &l);
  free(take_root(&l));
  free(take_root(&l));
  // CHECK: one left: 4 -1 -1 -1 -1 -1.
  show("one left", &l);
  free(take_root(&l));
  // CHECK: root itself: -1 -1 -1 -1 -1 -1.
  show("root itself", &l);
  fill(&l);
  remove_swap_cleared(&l, 5);
  // CHECK: cleared itself: 1 2 3 4 5 -1.
  show("cleared itself", &l);
  fill(&l);
  while (l.n > 1)
    free(take_root_step(&l));
  // CHECK: step: 2 -1 -1 -1 -1 -1.
  show("step", &l);
  free(take_root_step(&l));
  // CHECK: step itself: -1 -1 -1 -1 -1 -1.
  show("step itself", &l);

  fill(&l);
  remove_shift(&l, 1);
  // CHECK: shift: 1 3 4 5 6 -1.
  show("shift", &l);
  remove_shift(&l, 4);
  // CHECK: shift none: 1 3 4 5 -1 -1.
  show("shift none", &l);
  free(take_shift(&l, 0));
  free(take_shift(&l, 2));
  // CHECK: take shift: 3 4 -1 -1 -1 -1.
  show("take shift", &l);

  clear(&l);
  // CHECK: clear: -1 -1 -1 -1 -1 -1.
  show("clear", &l);
  fill(&l);
  keep(&l, 3);
  // CHECK: keep: 1 2 4 5 -1 -1.
  show("keep", &l);
  keep(&l, 7);
  // CHECK: keep all: 1 2 4 5 -1 -1.
  show("keep all", &l);
  keep_local(&l, 4);
  // CHECK: keep local: 1 2 5 -1 -1 -1.
  show("keep local", &l);
  sort(&l);
  sort(&l);
  // CHECK: sort: 5 2 1 -1 -1 -1.
  show("sort", &l);
  clear(&l);

  fill_table(&t);
  struct entry last = pop_entry(&t);
  free(last.key);
  remove_entry(&t, 0);
  // CHECK: table: e b c d - -.
  show_table("table", &t);
  remove_entry(&t, 3);
  remove_shift_entry(&t, 0);
  // CHECK: table shift: b c - - - -.
  show_table("table shift", &t);
  keep_entries(&t, 9);
  // CHECK: table keeps: b c - - - -.
  show_table("table keeps", &t);
  keep_entries(&t, 1);
  // CHECK: table drops: c - - - - -.
  show_table("table drops", &t);
  remove_shift_entry(&t, 0);
  // CHECK: table empty: - - - - - -.
  show_table("table empty", &t);
  return 0;
}
