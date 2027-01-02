// RFC 0056 amendment 67: what a pointer that goes on to another function is
// indexed with is no bound of it, and no count is written as 0.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix --bounds=likely set.c -- -fweavec-safe
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix --bounds=likely stack.c -- -fweavec-safe
// RUN: not grep "COUNTED_BY(2) p" %t/set.c
// RUN: not grep "COUNTED_BY(0)" %t/stack.c
// RUN: %weavec_cc -O2 -fweavec-safe %t/set.c -o %t/set && %t/set | FileCheck %s --check-prefix=SET
// RUN: %weavec_cc -O2 -fweavec-safe %t/stack.c -o %t/stack && %t/stack | FileCheck %s --check-prefix=STACK
// SET: {{^}}1{{$}}
// STACK: {{^}}4{{$}}

//--- set.c
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <weavec.h>
static bool in_set(int c, const char *p, const char *end) {
  for (p++; p < end; p++)
    if (*p == c)
      return true;
  return false;
}
static bool single(int c, const char *p, const char *end) {
  switch (*p) {
  case '%':
    return p[1] == c;
  case '[':
    return in_set(c, p, end - 1);
  default:
    return *p == c;
  }
}
int main(int argc, char **argv) {
  const char *pattern = argc > 1 ? argv[1] : "[abcdef]";
  printf("%d\n", single('e', pattern, pattern + strlen(pattern)));
  return 0;
}

//--- stack.c
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct stack {
  int *WEAVEC_OWNED block;
  int *last, *top;
};
static void push(struct stack *s, int v) {
  if (s->top == s->last)
    abort();
  *s->top++ = v;
}
static int *base_of(const struct stack *s) { return s->block; }
static int *slot(const struct stack *s, int index) {
  int *base = base_of(s);
  if (index > 0)
    return index <= s->top - base ? base + index - 1 : NULL;
  if (index < 0 && -index <= s->top - base)
    return s->top + index;
  return NULL;
}
int main(void) {
  struct stack s = {.block = calloc(16, sizeof(int))};
  if (!s.block)
    return 1;
  s.last = s.block + 15;
  s.top = s.block;
  push(&s, 3);
  push(&s, 4);
  const int *v = slot(&s, -1);
  printf("%d\n", v ? *v : 0);
  free(s.block);
  return 0;
}
