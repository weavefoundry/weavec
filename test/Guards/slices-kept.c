// RFC 0069 amendment 5: slices that a parser takes from one another, in local
// structs, and keeps in the struct of its caller. RFC 0043 amendment 212: a
// swap of one element with itself.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast && %t.fast | FileCheck %s
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.plain && %t.plain | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-checks=verify %s -o %t.verify
// RUN: %t.verify | FileCheck %s
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct slice {
  const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(length) data;
  size_t length;
};
struct request {
  struct slice method, path, names[4];
  size_t count;
};
static bool take(struct slice *rest, char end, struct slice *out) {
  const char *at = memchr(rest->data, end, rest->length);
  if (at == NULL)
    return false;
  size_t n = (size_t)(at - rest->data);
  out->data = rest->data;
  out->length = n;
  rest->length -= n + 1;
  rest->data += n + 1;
  return true;
}
static bool parse(struct slice input, struct request *out) {
  struct slice rest = input, line, name;
  if (!take(&rest, '\n', &line) || !take(&line, ' ', &out->method))
    return false;
  out->path = line;
  while (take(&rest, '\n', &line) && take(&line, ':', &name) && out->count < 4)
    out->names[out->count++] = name;
  return true;
}
struct job {
  int due;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
};
static void swap(struct job *a, struct job *b) {
  struct job kept = *a;
  *a = *b;
  *b = kept;
}
static void sort(struct job *WEAVEC_COUNTED_BY(n) jobs, int n) {
  for (int i = 0; i < n; i++) {
    int least = i;
    for (int j = i; j < n; j++)
      if (jobs[j].due < jobs[least].due)
        least = j;
    swap(&jobs[i], &jobs[least]);
  }
}
int main(void) {
  const char text[] = "GET /a\nHost: x\nDate: y\n";
  struct request r = {0};
  if (!parse((struct slice){text, sizeof text - 1}, &r))
    return 1;
  // CHECK: GET /a Host Date
  printf("%.*s %.*s", (int)r.method.length, r.method.data, (int)r.path.length,
         r.path.data);
  for (size_t i = 0; i < r.count; i++)
    printf(" %.*s", (int)r.names[i].length, r.names[i].data);
  puts("");
  struct job jobs[3] = {
      {2, strdup("two")}, {1, strdup("one")}, {3, strdup("three")}};
  sort(jobs, 3);
  // CHECK: one two three
  for (int i = 0; i < 3; i++) {
    printf("%s ", jobs[i].name);
    free(jobs[i].name);
    jobs[i].name = NULL;
  }
  puts("");
  return 0;
}
