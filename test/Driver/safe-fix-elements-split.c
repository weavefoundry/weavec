// RFC 0072 §2 and §4: a function that divides a text into an array of its parts,
// as an out parameter: the fixer says that the array owns none of them, and
// what they are parts of.
// RUN: cp %s %t.c && %weavec fix %t.c -- -std=gnu17 -fweavec-safe | FileCheck %s
// RUN: FileCheck %s --check-prefix=FIXED < %t.c
// RUN: %weavec_cc -std=gnu17 -fweavec-safe %t.c -o %t && %t | FileCheck %s --check-prefix=PRINTS
// CHECK: 0 after
// FIXED: static int split(char *WEAVEC_KEPT_BY(out) text, char *WEAVEC_BORROWED *WEAVEC_OWNED *out) {
// PRINTS: one
// PRINTS-NEXT: two
// PRINTS-NEXT: three
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int split(char *text, char ***out) {
  int n = 0, cap = 0;
  char **parts = NULL;
  for (char *save, *at = strtok_r(text, " ", &save); at;
       at = strtok_r(NULL, " ", &save)) {
    if (n == cap) {
      cap = cap ? cap * 2 : 4;
      char **more = realloc(parts, (size_t)cap * sizeof *more);
      if (!more) {
        free(parts);
        return -1;
      }
      parts = more;
    }
    parts[n++] = at;
  }
  *out = parts;
  return n;
}

int main(void) {
  char *text = strdup("one two three");
  if (!text)
    return 1;
  char **parts = NULL;
  int n = split(text, &parts);
  for (int i = 0; i < n; i++)
    printf("%s\n", parts[i]);
  free(parts);
  free(text);
  return n < 0;
}
