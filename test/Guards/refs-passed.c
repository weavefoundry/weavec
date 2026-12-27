// RFC 0058 amendment 26: a structure with a pointer that comes in registers was
// marked where it was made: a function that a slice only goes through marks
// nothing. What keeps it elsewhere marks as before, so that a stale slice still
// reads its own dead block.
// RUN: %weavec_cc -std=gnu17 -O2 -fno-inline -w -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O2 -fno-inline -w -fweavec-safe -mllvm -weavec-print-marks -c %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=MARKS
// MARKS-NOT: weavec-mark: {{(sum|same|again|through)}}
// MARKS-DAG: weavec-mark: use
// MARKS-DAG: weavec-mark: keep
// MARKS-NOT: weavec-mark: {{(sum|same|again|through)}}
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct word {
  long value;
};

struct holder {
  struct word *WEAVEC_BORROWED word;
  long size;
};

struct memo {
  struct word *last;
};

// A reference: what makes one marks the block.
struct named {
  struct word *word;
  long size;
};

static long sum(struct holder h) { return h.word->value + h.size; }
static struct holder same(struct holder h) { return h; }
static long through(struct holder h) {
  struct holder other = same(h);
  return sum(other) + sum(h);
}
static struct named again(struct named n) { return n; }
static void keep(struct memo *memo, struct named n) {
  memo->last = again(n).word;
}

static long use(long i) {
  struct word *w = malloc(sizeof *w);
  if (w == NULL)
    return 0;
  w->value = i;
  const struct holder h = {.word = w, .size = 1};
  const long result = through(h);
  free(w);
  return result;
}

static struct memo memo;

int main(void) {
  long total = 0;
  for (long i = 0; i < 1000; ++i)
    total += use(i);
  // CHECK: 1001000
  printf("%ld\n", total);
  struct word *w = malloc(sizeof *w);
  if (w == NULL)
    return 1;
  w->value = 7;
  const struct named n = {.word = w, .size = 1};
  keep(&memo, n);
  free(w);
  struct word *next = malloc(sizeof *next);
  if (next == NULL)
    return 1;
  next->value = 8;
  // CHECK: 0 8
  printf("%ld %ld\n", memo.last->value, next->value);
  free(next);
  return 0;
}
