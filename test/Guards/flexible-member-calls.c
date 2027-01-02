// RFC 0056 amendment 66: the flexible array that ends a struct reaches to the
// end of the block, whatever the size that a conversion to the struct proves.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t0 && %t0 hello | FileCheck %s
// RUN: %weavec_cc -O1 -fweavec-safe %s -o %t1 && %t1 hello | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t2 && %t2 hello | FileCheck %s
// RUN: not --crash %t2 long hello 2>&1 | FileCheck %s --check-prefix=BAD
// CHECK: {{^}}hello{{$}}
// BAD: weavec: heap-buffer-overflow at {{.*}}flexible-member-calls.c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct WEAVEC_ALIASED obj { int type; struct obj *WEAVEC_OWNED next; };
struct string { struct obj obj; size_t length; char chars[]; };
struct heap { struct obj *WEAVEC_OWNED objects; size_t count; };
static struct obj *new_object(struct heap *h, size_t size) {
  struct obj *o = calloc(1, size);
  if (!o)
    abort();
  h->count++;
  o->next = h->objects;
  h->objects = o;
  return o;
}
struct string *new_string(struct heap *h WEAVEC_LIFETIMEBOUND, const char *text, size_t length) {
  struct string *s =
      (struct string *)new_object(h, sizeof(struct string) + length + 1);
  s->length = length;
  memcpy(s->chars, text, length);
  s->chars[length] = '\0';
  return s;
}
int main(int argc, char **argv) {
  static struct heap h;
  struct string *s = new_string(&h, argv[argc - 1], strlen(argv[argc - 1]));
  puts(s->chars);
  if (argc > 2)
    memset(s->chars, 'x', 4096);
  return 0;
}
