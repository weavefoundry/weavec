// A local that was an owner, and is used for something else afterwards:
// where the source shows what it is given last, nothing else is taken to be
// the owner (RFC 0061, amendment 89).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/main.c %t/words.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/main.c --check-prefix=MAIN_C
// RUN: FileCheck %s --input-file=%t/words.h --check-prefix=WORDS_H
// RUN: %weavec_cc -O1 -fno-weavec %t/main.c %t/words.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// FIX: errors before, 2 after
// OUT: {{^}}looking for "one"{{$}}
// OUT-NEXT: {{^}}42{{$}}
// WORDS_H: char *skip(char *s WEAVEC_LIFETIMEBOUND);
// WORDS_H-NEXT: char *WEAVEC_OWNED quote(const char *s);
// MAIN_C: static int number(char **at) {
//--- words.h
#ifndef WORDS_H
#define WORDS_H
char *skip(char *s);
char *quote(const char *s);
#endif
//--- main.c
#include "words.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int number(char **at) {
  int value = 0;
  while (**at >= '0' && **at <= '9')
    value = value * 10 + *(*at)++ - '0';
  return value;
}

static int find(const char *tag, const char *const *lines, int count) {
  char line[32];
  char *p;
  int total = 0;

  p = quote(tag);
  printf("looking for %s\n", p);
  free(p);
  for (int i = 0; i < count; i++) {
    strncpy(line, lines[i], sizeof line - 1);
    line[sizeof line - 1] = '\0';
    if (strncmp(line, tag, strlen(tag)) != 0)
      continue;
    p = skip(line + strlen(tag));
    if (*p == '\0')
      continue;
    total += number(&p);
  }
  return total;
}

int main(void) {
  const char *const lines[] = {"one  12", "two 7", "one 30", "one"};
  printf("%d\n", find("one", lines, 4));
  return 0;
}
//--- words.c
#include "words.h"

#include <stdlib.h>
#include <string.h>

char *skip(char *s) {
  while (*s == ' ')
    s++;
  return s;
}

char *quote(const char *s) {
  size_t n = strlen(s);
  char *made = malloc(n + 3);
  if (!made)
    abort();
  made[0] = '"';
  memcpy(made + 1, s, n);
  made[n + 1] = '"';
  made[n + 2] = '\0';
  return made;
}
