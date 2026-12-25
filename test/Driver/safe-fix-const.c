// RFC 0061 amendment 11: a call through a function pointer may change every
// owner below its argument; where every function the pointer is given only
// reads it, 'weavec fix' writes 'const' in the pointer's type and in theirs.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %t/f.c 2>&1 | FileCheck %s --check-prefix=LEFT
// FIX: 5 errors before, 3 after
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct entry {
  char *WEAVEC_OWNED name;
  struct entry *WEAVEC_OWNED next;
  int n;
  int marks[4];
};

// The functions of a table, one of which calls another, that only read.
// CHECK-LABEL: struct command {
struct command {
  const char *name;
  // CHECK: int (*run)(const struct entry *e);
  int (*run)(struct entry *e);
};
// CHECK: static int show(const struct entry *e);
static int show(struct entry *e);
// CHECK: static int show(const struct entry *e) {
static int show(struct entry *e) {
  return printf("%s %d\n", e->name ? e->name : "", e->marks[e->n & 3]);
}
// CHECK: static int length(const struct entry *e, int from) {
static int length(struct entry *e, int from) {
  for (; e; e = e->next)
    from++;
  return from;
}
// CHECK: static int count(const struct entry *e) {
static int count(struct entry *e) { return length(e, 0); }
// CHECK: static int depth(const struct entry *e) {
static int depth(struct entry *e) { return e ? depth(e->next) + 1 : 0; }
static const struct command table[] = {
    {"show", show}, {"count", count}, {"depth", depth}};
int run(struct entry *head, size_t i) {
  const char *n = head->name;
  if (i >= 3)
    return 0;
  int s = table[i].run(head);
  return s + (n ? n[0] : 0);
}

// A typedef, and a parameter given one of its functions.
// CHECK: typedef void (*visit)(const struct entry *, int *);
typedef void (*visit)(struct entry *, int *);
// CHECK: static void add(const struct entry *e, int *sum) {
static void add(struct entry *e, int *sum) { *sum += e->n; }
static int walk(struct entry *head, visit each) {
  const char *n = head->name;
  int sum = 0;
  each(head, &sum);
  return sum + (n ? n[0] : 0);
}
int total(struct entry *head) { return walk(head, add); }

// One of these writes: 'const' is not for it.
// CHECK: int (*change)(struct entry *e);
struct changes { int (*change)(struct entry *e); };
// CHECK: static int same(struct entry *e) {
static int same(struct entry *e) { return e->n; }
// CHECK: static int bump(struct entry *e) {
static int bump(struct entry *e) { return ++e->n; }
static const struct changes both[] = {{same}, {bump}};
int change(struct entry *head, size_t i) {
  const char *n = head->name;
  if (i >= 2)
    return 0;
  int s = both[i].change(head);
  // LEFT: error: 'n' was taken from 'head' before the call to 'both[i].change'
  return s + (n ? n[0] : 0);
}
// One gives a part of it to who may change it.
// CHECK: int (*drop)(struct entry *e);
struct drops { int (*drop)(struct entry *e); };
static int clear(struct entry *e) {
  char *at = e->name;
  if (at)
    at[0] = 0;
  return 0;
}
static const struct drops cleared = {clear};
int drop(struct entry *head) {
  const char *n = head->name;
  int s = cleared.drop(head);
  // LEFT: error: 'n' was taken from 'head' before the call to 'cleared.drop'
  return s + (n ? n[0] : 0);
}
// One is not in sight.
int elsewhere(struct entry *e);
// CHECK: int (*far)(struct entry *e);
struct fars { int (*far)(struct entry *e); };
static const struct fars other = {elsewhere};
int far(struct entry *head) {
  const char *n = head->name;
  int s = other.far(head);
  // LEFT: error: 'n' was taken from 'head' before the call to 'other.far'
  return s + (n ? n[0] : 0);
}
// LEFT: 3 errors generated
