// RFC 0043 amendment 101: a pointer that was released is compared with null;
// nothing is read through it.
//
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct item {
  char *WEAVEC_OWNED name;
};
extern void look(const char *p);

int result(const char *WEAVEC_NULL_TERMINATED WEAVEC_COUNTED_BY(4) from) {
  char *text = malloc(4);
  if (text)
    text[0] = from[0];
  free(text);
  return text ? 0 : -1;
}
int negated(void) {
  char *text = malloc(4);
  free(text);
  return !text || text == NULL;
}
int member(struct item *it) {
  free(it->name);
  const int had = it->name != NULL;
  it->name = NULL;
  return had;
}
int borrowed(void) {
  char *text = malloc(4);
  char *same = text;
  free(text);
  return same != NULL;
}

#ifndef ACCEPT
void tested(void) {
  char *text = malloc(4);
  free(text);
  if (text)
    // CHECK: :[[#@LINE+1]]:10: error: 'text' is used after it was released by 'free' [weavec-safe:owner-moved]
    free(text);
}
void given(void) {
  char *text = malloc(4);
  free(text);
  if (text != NULL)
    // CHECK: :[[#@LINE+1]]:10: error: 'text' is used after it was released by 'free' [weavec-safe:owner-moved]
    look(text);
}
int read(void) {
  char *text = malloc(4);
  char *same = text;
  free(text);
  // CHECK: :[[#@LINE+1]]:18: error: 'same' points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]
  return same && same[0];
}
// Whether it is another pointer depends on what became of the block.
int compared(const char *other) {
  char *text = malloc(4);
  free(text);
  // CHECK: :[[#@LINE+1]]:10: error: 'text' is used after it was released by 'free' [weavec-safe:owner-moved]
  return text == other;
}
char *chosen(char *other WEAVEC_LIFETIMEBOUND) {
  char *text = malloc(4);
  free(text);
  // CHECK: :[[#@LINE+1]]:17: error: 'text' {{.*}} [weavec-safe:
  return text ? text : other;
}
#endif
