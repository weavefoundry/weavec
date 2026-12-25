// RFC 0043 amendment 94: a pointer that steps along an array and releases each
// element's owner, and then the array goes.
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -O2 -DRUN %s -o %t && %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct item {
  char *WEAVEC_OWNED name;
  int n;
};
char *WEAVEC_OWNED *WEAVEC_OWNED copies(size_t n) {
  char *WEAVEC_OWNED *v = calloc(n + 1, sizeof *v);
  for (size_t i = 0; v && i < n; i++) {
    v[i] = strdup("name");
    if (!v[i])
      abort();
  }
  return v;
}
void each(char *WEAVEC_OWNED *WEAVEC_OWNED v) {
  if (!v)
    return;
  for (char **p = v; *p; p++)
    free(*p);
  free(v);
}
void step_inside(char *WEAVEC_OWNED *WEAVEC_OWNED v) {
  char **p = v;
  while (*p)
    free(*p++);
  free(v);
}
void counted(char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) v,
             size_t n) {
  for (char **p = v; p < v + n; ++p)
    free(*p);
  free(v);
}
void members(struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) v, size_t n) {
  struct item *p = v, *end = v + n;
  while (p != end) {
    free(p->name);
    p++;
  }
  free(v);
}
void index_step(char *WEAVEC_OWNED *WEAVEC_OWNED v) {
  size_t i = 0;
  while (v[i]) {
    free(v[i]);
    i++;
  }
  free(v);
}
int main(void) {
  each(copies(3));
  step_inside(copies(0));
  counted(copies(4), 4);
  index_step(copies(2));
  struct item *items = calloc(2, sizeof *items);
  if (!items)
    return 1;
  items[1].name = strdup("last");
  members(items, 2);
  puts("done"); // CHECK: done
}

#ifndef RUN
void stays(char *WEAVEC_OWNED *WEAVEC_OWNED v) {
  for (char **p = v; *p;) // expected-error {{'*p' is '*v', which may have been released by 'free' [weavec-safe:owner-moved]}}
    free(*p);
  free(v);
}
void back(char *WEAVEC_OWNED *WEAVEC_OWNED v, int again) {
  for (char **p = v; *p; p++) { // expected-error {{'*p' may be '*v', which may have been released by 'free' [weavec-safe:owner-moved]}}
    free(*p); // expected-error {{'*p' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    if (p == v + 3 && again--)
      p = v;
  }
  free(v);
}
void sometimes(char *WEAVEC_OWNED *WEAVEC_OWNED v, int (*skip)(void)) {
  char **p = v;
  while (*p) { // expected-error {{'*p' may be '*v', which may have been released by 'free' [weavec-safe:owner-moved]}}
    free(*p); // expected-error {{'*p' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    if (skip())
      p++;
  }
  free(v);
}
int read_after(char *WEAVEC_OWNED *WEAVEC_OWNED v) {
  for (char **p = v; *p; p++)
    free(*p); // expected-error {{'*p' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  int first = v[0] != NULL; // expected-error {{'v[0]' may be '*v', which may have been released by 'free' [weavec-safe:owner-moved]}}
  free(v);
  return first;
}
void twice(char *WEAVEC_OWNED *WEAVEC_OWNED v) {
  for (int i = 0; i < 2; i++) {
    char **p = v;
    while (*p)
      free(*p++); // expected-error {{'*p++' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  }
  free(v);
}
#endif
