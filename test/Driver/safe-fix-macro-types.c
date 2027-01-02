// A macro that only writes a type, as a typedef does, is the type of other
// declarations too: an annotation goes after its name in the one that it is
// about (RFC 0061, amendments 87 and 88).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/main.c %t/pattern.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/pattern.c --check-prefix=PATTERN_C
// RUN: FileCheck %s --input-file=%t/pattern.h --check-prefix=PATTERN_H
// RUN: %weavec_cc -O1 -fno-weavec %t/main.c %t/pattern.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/main.c %t/pattern.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}1 0{{$}}
// OUT-NEXT: {{^}}0 1{{$}}
// PATTERN_H: #define PATTERN struct pattern *{{$}}
// PATTERN_H: int pattern_make(const char *text, PATTERN WEAVEC_OWNED *out);
// PATTERN_H-NEXT: int pattern_match(PATTERN p, const char *line);
// PATTERN_H-NEXT: void pattern_free(PATTERN WEAVEC_OWNED *p);
// PATTERN_C: static int match(PATTERN p, const char *line) {
// PATTERN_C-NEXT:   int matched = strstr(line, p->text) != NULL;
// PATTERN_C-NEXT:   return matched;
//--- pattern.h
#ifndef PATTERN_H
#define PATTERN_H
struct pattern {
  char text[16];
};
#define PATTERN struct pattern *
int pattern_make(const char *text, PATTERN *out);
int pattern_match(PATTERN p, const char *line);
void pattern_free(PATTERN *p);
#endif
//--- main.c
#include "pattern.h"

#include <stdio.h>

static PATTERN last;

int main(void) {
  if (pattern_make("ab", &last) != 0)
    return 1;
  printf("%d %d\n", pattern_match(last, "cabin"), pattern_match(last, "cob"));
  if (pattern_make("co", &last) != 0)
    return 1;
  printf("%d %d\n", pattern_match(last, "cabin"), pattern_match(last, "cob"));
  pattern_free(&last);
  return 0;
}
//--- pattern.c
#include "pattern.h"

#include <stdlib.h>
#include <string.h>

int pattern_make(const char *text, PATTERN *out) {
  PATTERN p = calloc(1, sizeof *p);
  if (!p)
    return -1;
  strncpy(p->text, text, sizeof p->text - 1);
  if (*out)
    free(*out);
  *out = p;
  return 0;
}

static int match(PATTERN p, const char *line) {
  int matched = strstr(line, p->text) != NULL;
  return matched;
}

int pattern_match(PATTERN p, const char *line) { return match(p, line); }

void pattern_free(PATTERN *p) {
  if (*p) {
    free(*p);
    *p = NULL;
  }
}
