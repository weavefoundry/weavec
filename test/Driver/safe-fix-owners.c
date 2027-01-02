// RFC 0061: `weavec fix` writes the owners of ordinary C from its uses. A
// vector of strings in a header and two sources, with no annotation, is
// safe after it, and runs as before.
// RUN: rm -rf %t && mkdir -p %t && cp %S/Inputs/owners/vec.h %S/Inputs/owners/vec.c %t/ && cp %s %t/main.c
// RUN: cd %t && not %weavec check . -- -std=gnu11 | FileCheck %s --check-prefix=BEFORE
// RUN: cd %t && %weavec fix . -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: cd %t && %weavec check . -- -std=gnu11 | FileCheck %s --check-prefix=AFTER
// RUN: FileCheck %s --check-prefix=HEADER < %t/vec.h
// RUN: FileCheck %s --check-prefix=SOURCE < %t/vec.c
// RUN: cd %t && %weavec_cc -std=gnu11 -O1 main.c vec.c -o prog && ./prog one two | FileCheck %s --check-prefix=OUT
// BEFORE: weavec: 7 errors
// BEFORE: weavec: 'weavec fix' can write 6 of them
// FIX: no errors after
// FIX: weavec: fix: nothing is left
// AFTER: weavec: no errors
// HEADER: char *WEAVEC_OWNED *WEAVEC_OWNED items;
// HEADER: struct vec *WEAVEC_OWNED vec_new(void);
// HEADER-NEXT: int vec_add(struct vec *v, const char *text);
// HEADER-NEXT: const char *vec_at(const struct vec *v WEAVEC_LIFETIMEBOUND, size_t i);
// HEADER-NEXT: void vec_clear(struct vec *WEAVEC_DROPS v);
// HEADER-NEXT: void vec_free(struct vec *WEAVEC_OWNED v);
// SOURCE: struct vec *WEAVEC_OWNED vec_new(void) {
// SOURCE: void vec_clear(struct vec *WEAVEC_DROPS v) {
// SOURCE: void vec_free(struct vec *WEAVEC_OWNED v) {
// OUT: one
// OUT-NEXT: two
#include "vec.h"
#include <stdio.h>

int main(int argc, char **argv) {
  struct vec *v = vec_new();
  if (v == NULL)
    return 1;
  for (int i = 1; i < argc; i++)
    if (vec_add(v, argv[i]) != 0) {
      vec_free(v);
      return 1;
    }
  for (size_t i = 0; i < v->count; i++)
    puts(vec_at(v, i));
  vec_free(v);
  // What a function of another file releases, its declaration says.
  struct vec local = {0};
  vec_add(&local, "three");
  vec_clear(&local);
  return 0;
}
