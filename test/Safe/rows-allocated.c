// An array of rows is allocated as an array of anything: by the size of a row,
// or by the size of the whole (RFC 0045 amendment 24).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>

enum { Height = 8, Width = 16 };

int by_rows(void) {
  double(*rows)[Width] = malloc(Height * sizeof *rows);
  unsigned char(*bytes)[Width] = calloc(Height, sizeof *bytes);
  int sum = 0;
  if (rows != NULL && bytes != NULL) {
    rows[1][2] = 3;
    bytes[1][2] = 4;
    sum = (int)rows[1][2] + bytes[1][2];
  }
  free(rows);
  free(bytes);
  return sum;
}

int as_a_whole(void) {
  double(*rows)[Width] = malloc(sizeof(double[Height][Width]));
  int(*cube)[4][4] = calloc(4, sizeof *cube);
  int sum = rows != NULL && cube != NULL;
  free(rows);
  free(cube);
  return sum;
}

int flat(int n) {
  int *cells = malloc(sizeof(int[Width]) * (size_t)n);
  int made = cells != NULL;
  free(cells);
  return made;
}

int of_another_type(void) {
  double(*rows)[Width] = malloc(sizeof(long[Height][Width])); // expected-error {{allocation sized by 'long' to 'double (*)[16]'}}
  int made = rows != NULL;
  free(rows);
  return made;
}
