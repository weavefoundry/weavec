// RFC 0056 amendment 49: a pointer to a number with no declared bound may be
// where its object's elements end. A cursor and its end are kept in members,
// passed, returned, stored through a pointer, in a global, in an array and
// passed to a function by its address, with nothing declared; an access
// through one is compared with the bound found where it is made, an access of
// its first element included. A cursor of any other type says
// WEAVEC_ENDED_BY.
// RUN: %weavec_cc -O2 %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe-checks=full %s -o %t.full
// RUN: %weavec_cc -O0 %s -o %t.plain
// RUN: %t.fast | FileCheck %s
// RUN: %t.full | FileCheck %s
// RUN: %t.plain | FileCheck %s
// RUN: not --crash %t.fast member 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.full member 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.plain member 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not --crash %t.fast write 2>&1 | FileCheck %s --check-prefix=WRITE
// RUN: not --crash %t.fast twice 2>&1 | FileCheck %s --check-prefix=FIRST
// RUN: not --crash %t.fast result 2>&1 | FileCheck %s --check-prefix=RESULT
// RUN: not --crash %t.fast stored 2>&1 | FileCheck %s --check-prefix=STORED
// RUN: not --crash %t.fast global 2>&1 | FileCheck %s --check-prefix=GLOBAL
// RUN: not --crash %t.fast element 2>&1 | FileCheck %s --check-prefix=ELEMENT
// RUN: not --crash %t.fast address 2>&1 | FileCheck %s --check-prefix=FIRST
// RUN: not --crash %t.fast library 2>&1 | FileCheck %s --check-prefix=LIBRARY
// RUN: not --crash %t.fast walk 2>&1 | FileCheck %s --check-prefix=WALK
// RUN: not --crash %t.fast joined 2>&1 | FileCheck %s --check-prefix=FIRST
// RUN: not --crash %t.fast record 2>&1 | FileCheck %s --check-prefix=RECORD
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
WEAVEC_SAFE_FILE

#define NOINLINE __attribute__((noinline))

struct reader {
  const char *cur;
  const char *end;
  int *count;
};

NOINLINE static int first(const int *p) {
  // FIRST: pointer-out-of-bounds at {{.*}}positions.c:[[@LINE+1]]:{{[0-9]+}}: read of 4 bytes
  return *p;
}
NOINLINE static int through(const int *p) { return first(p); }

NOINLINE static int peek(const struct reader *r) {
  // MEMBER: pointer-out-of-bounds at {{.*}}positions.c:[[@LINE+1]]:{{[0-9]+}}: read of 1 bytes
  return *r->cur;
}
NOINLINE static void bump(struct reader *r) {
  // WRITE: pointer-out-of-bounds at {{.*}}positions.c:[[@LINE+1]]:{{[0-9]+}}: {{read|write}} of 4 bytes
  *r->count += 1;
}
NOINLINE static int get(struct reader *r) {
  return r->cur < r->end ? *r->cur++ : -1;
}

NOINLINE static const int *find(const int *p, const int *end, int v) {
  while (p < end && *p != v)
    ++p;
  return p;
}
NOINLINE static int range(const int *p, const int *end) {
  int sum = 0;
  for (; p != end; ++p)
    sum += *p;
  return sum;
}

NOINLINE static void ends(const char *WEAVEC_ESCAPES s, size_t n,
                          const char **out) {
  *out = s + n;
}
static const char *kept;
NOINLINE static void keep(const char *WEAVEC_ESCAPES s, size_t n) {
  kept = s + n;
}

typedef int (*reads)(const int *);
NOINLINE static int call(reads f, const int *p, int n) { return f(p + n); }
NOINLINE static int text(const struct reader *r) {
  // LIBRARY: unterminated-string at {{.*}}positions.c:[[@LINE+1]]:
  return (int)strlen(r->cur);
}
NOINLINE static int walk(struct reader *r) {
  int n = 0;
  for (int i = 0; i < 100; ++i)
    // (The step is stored before the byte is read.)
    // WALK: bounds-conversion at {{.*}}positions.c:[[@LINE+1]]:{{[0-9]+}}: {{0x[0-9a-f]+}} is outside the object
    n += *r->cur++;
  return n;
}
/// One of two pointers, whose bounds go with them.
NOINLINE static int joined(const int *p, int n, const struct reader *r) {
  const int *at = n > 0 ? p + n : r->count;
  return first(at);
}

struct token {
  int kind;
  const char *text;
};
struct tokens {
  struct token *WEAVEC_ENDED_BY(end) cur;
  struct token *WEAVEC_COUNTED_BY(0) end;
};
NOINLINE static int kind(const struct tokens *t) {
  // RECORD: pointer-out-of-bounds at {{.*}}positions.c:[[@LINE+1]]:{{[0-9]+}}: read of 4 bytes
  return t->cur->kind;
}
NOINLINE static int kinds(struct tokens *t) {
  int sum = 0;
  while (t->cur != t->end) {
    sum += kind(t);
    t->cur++;
  }
  return sum;
}

int main(int argc, char **argv) {
  static char bytes[4] = {1, 2, 3, 4};
  int numbers[3] = {1, 2, 3};
  int other[3] = {4, 5, 6};
  struct token list[2] = {{.kind = 10}, {.kind = 20}};
  struct reader r = {bytes, bytes + sizeof bytes, numbers};
  const char *which = argc > 1 ? argv[1] : "";
  const char *e = NULL;

  if (strcmp(which, "member") == 0) {
    r.cur = r.end;
    return peek(&r);
  }
  if (strcmp(which, "write") == 0) {
    r.count = numbers + 3;
    bump(&r);
    return 0;
  }
  if (strcmp(which, "twice") == 0)
    return through(numbers + 3);
  if (strcmp(which, "result") == 0)
    // RESULT: pointer-out-of-bounds at {{.*}}positions.c:[[@LINE+1]]:{{[0-9]+}}: read of 4 bytes
    return *find(numbers, numbers + 3, 9);
  if (strcmp(which, "stored") == 0) {
    ends(bytes, 4, &e);
    // STORED: pointer-out-of-bounds at {{.*}}positions.c:[[@LINE+1]]:{{[0-9]+}}: read of 1 bytes
    return *e;
  }
  if (strcmp(which, "global") == 0) {
    keep(bytes, 4);
    // GLOBAL: pointer-out-of-bounds at {{.*}}positions.c:[[@LINE+1]]:{{[0-9]+}}: read of 1 bytes
    return *kept;
  }
  if (strcmp(which, "element") == 0) {
    const char *both[2] = {bytes, bytes + 4};
    // ELEMENT: pointer-out-of-bounds at {{.*}}positions.c:[[@LINE+1]]:{{[0-9]+}}: read of 1 bytes
    return *both[argc - 1];
  }
  if (strcmp(which, "address") == 0)
    return call(first, numbers, 3);
  if (strcmp(which, "library") == 0)
    return text(&r);
  if (strcmp(which, "walk") == 0)
    return walk(&r);
  if (strcmp(which, "joined") == 0)
    return joined(numbers, 3, &r) + range(other, other + 3);
  struct tokens t = {list, list + 2};
  if (strcmp(which, "record") == 0) {
    t.cur = t.end;
    return kind(&t);
  }

  // CHECK: 10 -1
  int sum = 0;
  for (int c = get(&r); c != -1; c = get(&r))
    sum += c;
  printf("%d %d\n", sum, get(&r));
  // CHECK: 6 1 1
  printf("%d %d %d\n", range(numbers, numbers + 3),
         find(numbers, numbers + 3, 9) == numbers + 3,
         *find(numbers, numbers + 3, 1));
  // CHECK: 4 4 3
  ends(bytes, 4, &e);
  keep(bytes, 4);
  printf("%d %d %d\n", (int)(e - bytes), (int)(kept - bytes),
         call(first, numbers, 2));
  // CHECK: 30
  printf("%d\n", kinds(&t));
  bump(&r);
  // CHECK: 2
  printf("%d\n", numbers[0]);
  return 0;
}
