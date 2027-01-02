// RFC 0054 amendment 53: the last answer of a checked conversion is kept while
// no block ended: not when the object's place is another's.
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t
// RUN: %t
// RUN: not --crash %t block 2>&1 | FileCheck %s --check-prefix=BLOCK
// RUN: not --crash %t local 2>&1 | FileCheck %s --check-prefix=LOCAL
// RUN: not --crash %t called 2>&1 | FileCheck %s --check-prefix=CALLED
// RUN: %weavec_cc -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct base {
  int kind;
};
struct wide {
  struct base base;
  unsigned char type[60];
};
struct other {
  struct base base;
  int n[15];
};

// A conversion for each turn of a loop asks once.
// IR-LABEL: define {{.*}}@scan.weavec.safe(
// IR: icmp ne ptr
// IR: call i64 @__weavec_rt_cast(
// IR-NOT: call i64 @__weavec_rt_cast(
// IR: {{^}$}}
int scan(const struct base *b, const char *WEAVEC_COUNTED_BY(n) p, size_t n);
int scan(const struct base *b, const char *WEAVEC_COUNTED_BY(n) p, size_t n) {
  int sum = 0;
  for (size_t i = 0; i < n; i++)
    sum += ((const struct wide *)b)->type[(unsigned char)p[i] & 31];
  return sum;
}

__attribute__((noinline)) static int first(const struct base *b) {
  return b->kind;
}

static int blocks(int turns) {
  int sum = 0;
  for (int i = 0; i < turns; i++) {
    struct base *WEAVEC_OWNED b;
    if (i < 2) {
      struct wide *w = calloc(1, sizeof *w);
      if (w == NULL)
        return 0;
      b = &w->base;
    } else {
      struct other *o = calloc(1, sizeof *o);
      if (o == NULL)
        return 0;
      b = &o->base;
    }
    // BLOCK: weavec: bad-cast at {{.*}}cast-kept.c:[[@LINE+1]]
    sum += ((const struct wide *)b)->type[3];
    free(b);
  }
  return sum;
}

static int locals(int turns) {
  int sum = 0;
  for (int i = 0; i < turns; i++) {
    const struct base *b;
    struct wide w = {{1}, {0}};
    struct other o = {{2}, {0}};
    b = i < 2 ? &w.base : &o.base;
    sum += first(b);
    // LOCAL: weavec: bad-cast at {{.*}}cast-kept.c:[[@LINE+1]]
    sum += ((const struct wide *)b)->type[3];
  }
  return sum;
}

__attribute__((noinline)) static int part(const struct base *b) {
  // CALLED: weavec: bad-cast at {{.*}}cast-kept.c:[[@LINE+1]]
  return ((const struct wide *)b)->type[3];
}
static int called(int turns) {
  int sum = 0;
  for (int i = 0; i < turns; i++) {
    if (i < 2) {
      struct wide w = {{1}, {0}};
      sum += part(&w.base);
    } else {
      struct other o = {{2}, {0}};
      sum += part(&o.base);
    }
  }
  return sum;
}

int main(int argc, char **argv) {
  static const struct wide all = {{1}, {1, 2, 3}};
  if (scan(&all.base, "\1\2\1", 3) != 7)
    return 1;
  const int turns = argc > 1 ? 4 : 2;
  const char *which = argc > 1 ? argv[1] : "";
  int sum = 0;
  if (argc == 1 || strcmp(which, "block") == 0)
    sum += blocks(turns);
  if (argc == 1 || strcmp(which, "local") == 0)
    sum += locals(turns);
  if (argc == 1 || strcmp(which, "called") == 0)
    sum += called(turns);
  return argc == 1 && sum == 2 ? 0 : 2;
}
