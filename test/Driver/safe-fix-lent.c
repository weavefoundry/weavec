// RFC 0043 amendment 125: a struct whose member owns, given a buffer of the
// caller's. That the member is not released is no error of its own, whose fix
// would release the caller's buffer.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix x.c | FileCheck %s
// RUN: FileCheck %s --check-prefix=AFTER --implicit-check-not='free(o.buffer)' < %t/x.c
// RUN: cd %t && %weavec_cc x.c -o x && ./x | FileCheck %s --check-prefix=RAN
// CHECK: 1 after: 1 with a choice or a withdrawn fix, 0 with no fix
// AFTER: WEAVEC_OWNED buffer; int length; int noalloc;
// AFTER: struct out o = { buffer, length, 1 };
// AFTER-NEXT: return emit(&o, s);
// RAN: hello
//--- x.c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct out { char *buffer; int length; int noalloc; };
static int emit(struct out *o, const char *s) {
  int need = (int)strlen(s) + 1;
  if (o->noalloc && need > o->length) return 0;
  if (!o->noalloc) { free(o->buffer); o->buffer = malloc((size_t)need); }
  if (o->buffer == NULL) return 0;
  memcpy(o->buffer, s, (size_t)need);
  return 1;
}
char *print(const char *s) {
  struct out o = { NULL, 0, 0 };
  emit(&o, s); return o.buffer;
}
int print_into(const char *s, char *buffer, int length) {
  struct out o = { buffer, length, 1 };
  return emit(&o, s);
}
int main(void) {
  char b[16]; char *p = print("hello");
  if (!p || !print_into(p, b, sizeof b)) return 1;
  puts(b); free(p);
  return 0;
}
