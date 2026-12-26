// RFC 0043 amendment 40: where a shifting loop leaves the last element there
// twice, `weavec fix` clears each that it moved from; the program is the same.
// (Where a count beside the array goes down, the compiler clears the last:
// amendment 136. Here the caller has the count.)
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: %weavec_cc -O2 -fweavec-safe %t/f.c -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// RUN: %weavec_cc -O2 %s -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// OUT: {{^}}b f e a{{$}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct set {
  char **keys;
  size_t n, cap;
};
static void insert_at(struct set *s, size_t i, const char *text) {
  if (s->n == s->cap) {
    s->cap = s->cap ? 2 * s->cap : 4;
    s->keys = realloc(s->keys, s->cap * sizeof *s->keys);
    if (!s->keys)
      abort();
  }
  char *copy = strdup(text);
  if (!copy)
    abort();
  // CHECK: {{^}}    s->keys[j] = s->keys[j - 1];
  // CHECK-NEXT: {{^}}  s->keys[i] = copy;
  for (size_t j = s->n; j > i; j--)
    s->keys[j] = s->keys[j - 1];
  s->keys[i] = copy;
  s->n++;
}
static size_t remove_at(char **keys, size_t n, size_t i) {
  free(keys[i]);
  // CHECK: {{^}}  keys[i] = NULL;
  // CHECK: {{^}}    { keys[j] = keys[j + 1]; keys[j + 1] = NULL; }
  for (size_t j = i; j + 1 < n; j++)
    keys[j] = keys[j + 1];
  return n - 1;
}
static void clear(struct set *s) {
  for (size_t i = 0; i < s->n; i++)
    free(s->keys[i]);
  free(s->keys);
  s->keys = NULL;
  s->n = s->cap = 0;
}
int main(void) {
  struct set s = {0};
  const char *names[] = {"d", "b", "a", "c", "e", "f"};
  for (int i = 0; i < 6; i++)
    insert_at(&s, i / 2, names[i]);
  s.n = remove_at(s.keys, s.n, 1);
  s.n = remove_at(s.keys, s.n, 4);
  for (size_t i = 0; i < s.n; i++)
    printf("%s%s", i ? " " : "", s.keys[i]);
  puts("");
  clear(&s);
  return 0;
}
