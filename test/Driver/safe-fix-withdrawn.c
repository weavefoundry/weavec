// RFC 0061 amendment 34: what the fixer writes because a function returns an
// owner goes with that annotation. Until `push` says that it takes the node,
// `record` seems to return a block that nothing owns, and its caller to have to
// release it.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: %weavec_cc -O2 -fweavec-safe %t/f.c -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// FIX: 1 owner withdrawn
// FIX: errors before, 0 after
// OUT: {{^}}new old{{$}}
// OUT: {{^}}more{{$}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct edit {
  char *text, *previous;
  struct edit *next;
};
struct editor {
  struct edit *undo;
};

static void edits_free(struct edit **list) {
  while (*list) {
    struct edit *e = *list;
    *list = e->next;
    free(e->text);
    free(e->previous);
    free(e);
  }
}
// CHECK: static void push(struct edit *WEAVEC_OWNED *list, struct edit *WEAVEC_OWNED e) {
static void push(struct edit **list, struct edit *e) {
  e->next = *list;
  *list = e;
}
// CHECK: {{^}}static struct edit *record(struct editor *e) {
static struct edit *record(struct editor *e) {
  struct edit *made = calloc(1, sizeof *made);
  if (made == NULL)
    abort();
  push(&e->undo, made);
  return made;
}
// CHECK-LABEL: static void replace(
// CHECK-NEXT: struct edit *made = record(e);
// CHECK-NEXT: made->previous = strdup(was);
// CHECK-NEXT: made->text = strdup(s);
// CHECK-NEXT: }
static void replace(struct editor *e, const char *was, const char *s) {
  struct edit *made = record(e);
  made->previous = strdup(was);
  made->text = strdup(s);
}
// CHECK-LABEL: static void insert(
// CHECK-NEXT: char *copy = strdup(s);
// CHECK-NEXT: record(e)->text = copy;
// CHECK-NEXT: }
static void insert(struct editor *e, const char *s) {
  char *copy = strdup(s);
  record(e)->text = copy;
}
int main(void) {
  struct editor e = {0};
  replace(&e, "old", "new");
  printf("%s %s\n", e.undo->text, e.undo->previous);
  insert(&e, "more");
  puts(e.undo->text);
  edits_free(&e.undo);
  return 0;
}
