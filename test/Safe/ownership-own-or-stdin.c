// RFC 0043 amendment 197: a file is one that the function opened or `stdin`,
// and a flag, or the test that chose it, says which.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
int a(const char *path) {
  bool is_stdin = strcmp(path, "-") == 0;
  FILE *f;
  if (is_stdin) f = stdin; else f = fopen(path, "rb");
  if (!f) return -1;
  int c = fgetc(f);
  if (!is_stdin) fclose(f);
  return c;
}
int b(const char *path) {
  FILE *f = stdin;
  bool opened = false;
  if (strcmp(path, "-") != 0) { f = fopen(path, "rb"); if (!f) return -1; opened = true; }
  int c = fgetc(f);
  if (opened) fclose(f);
  return c;
}
int c(const char *path) {
  bool is_stdin = strcmp(path, "-") == 0;
  FILE *f = is_stdin ? stdin : fopen(path, "rb");
  if (!f) return -1;
  int c = fgetc(f);
  if (!is_stdin) fclose(f);
  return c;
}
int d(const char *path) {
  FILE *f = strcmp(path, "-") == 0 ? stdin : fopen(path, "rb");
  if (!f) return -1;
  int c = fgetc(f);
  if (f != stdin) fclose(f);
  return c;
}
int bad1(const char *path) {
  bool is_stdin = strcmp(path, "-") == 0;
  FILE *f = is_stdin ? stdin : fopen(path, "rb");
  if (!f) return -1;
  int c = fgetc(f);
  if (is_stdin) fclose(f);
// expected-error@+1 {{returning while 'f' may still own its block, when 'is_stdin' is false [weavec-safe:owner-leak]}}
  return c;
}
int e(char *given) {
  bool own = given == NULL;
  char *f = own ? malloc(10) : given;
  if (!f) return -1;
  f[0] = 1;
  int c = f[0];
  if (own) free(f);
  return c;
}
int g(int argc, char **argv) {
  FILE *out = argc > 1 ? fopen(argv[1], "w") : stdout;
  if (!out) return 1;
  fputs("x", out);
  if (argc > 1) fclose(out);
  return 0;
}
