// RFC 0072 §4: the fixer says of a pointer to pointers which functions keep
// none of them, in the header too, and what a function keeps in one of them;
// one that keeps what it finds there says nothing.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix lib.c use.c -- | FileCheck %s
// RUN: FileCheck %s --check-prefix=HEADER < %t/lib.h
// RUN: cd %t && %weavec_cc lib.c use.c -o x && ./x
// CHECK: 0 after
// HEADER: int skip(const char *WEAVEC_BORROWED *at);
// HEADER: int count(struct node *WEAVEC_BORROWED *v, size_t n);
// HEADER: void remember(struct node **v);
//--- lib.h
#ifndef LIB_H
#define LIB_H
#include <stddef.h>
struct node {
  struct node *next;
  int value;
};
int skip(const char **at);
int count(struct node **v, size_t n);
void remember(struct node **v);
int next(const char *text, size_t it, const char **word);
#endif
//--- lib.c
#include "lib.h"
static struct node *last;
int skip(const char **at) {
  int n = 0;
  while (**at == ' ') {
    ++*at;
    n++;
  }
  return n;
}
int count(struct node **v, size_t n) {
  int s = 0;
  for (size_t i = 0; i < n; i++)
    s += v[i]->value;
  return s;
}
void remember(struct node **v) { last = *v; }
int next(const char *text, size_t it, const char **word) {
  *word = text + it;
  return text[it] != 0;
}
//--- use.c
#include "lib.h"
static int words(const char *text) {
  int n = skip(&text);
  return n + (*text != 0);
}
static int two(struct node *a, struct node *b) {
  struct node *v[] = {a, b};
  return count(v, 2);
}
static int chars(const char *text) {
  const char *w = text;
  int n = 0;
  while (next(text, (size_t)n, &w))
    n += *w != 0;
  return n;
}
int main(void) {
  static struct node a = {NULL, 1};
  struct node b = {NULL, 2};
  struct node *kept = &a;
  remember(&kept);
  return words("  x") + two(&a, &b) + chars("abc") - 9;
}
