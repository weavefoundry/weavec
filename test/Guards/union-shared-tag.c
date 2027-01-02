// RFC 0054 amendment 26: one tag of two unions, with a mask that a macro
// names: storing it clears each, `&=` and `|=` are stores of the bits they may
// change, and an anonymous union is not named in a message.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.full
// RUN: %t.fast | FileCheck %s
// RUN: %t.full | FileCheck %s
// RUN: not --crash %t.fast wrong 2>&1 | FileCheck %s --check-prefix=WRONG
// RUN: not %weavec_cc -fsyntax-only -DBAD %s 2>&1 | FileCheck %s \
// RUN:   --check-prefix=BAD --implicit-check-not=error:
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

#define IS_REFERENCE 256
#define IS_SEEN 512
struct item {
  int type;
  union {
    char *WEAVEC_OWNED text WEAVEC_WHEN(0);
    const char *shared WEAVEC_WHEN(IS_REFERENCE);
    long number;
  } WEAVEC_TAGGED_BY(type, IS_REFERENCE);
  union {
    char *WEAVEC_OWNED name WEAVEC_WHEN(0);
    const char *constant WEAVEC_WHEN(IS_REFERENCE);
  } WEAVEC_TAGGED_BY(type, IS_REFERENCE);
};

static const char *get(const struct item *i) {
  return (i->type & IS_REFERENCE) ? i->shared : i->text;
}
static void empty(struct item *i) {
  if (!(i->type & IS_REFERENCE)) {
    free(i->text);
    free(i->name);
  }
  i->type &= ~IS_REFERENCE;
  i->text = NULL;
  i->name = NULL;
}
#ifndef BAD
static void take(struct item *i, char *WEAVEC_OWNED text) {
  empty(i);
  i->text = text;
  // (Another bit: the text stays.)
  i->type |= IS_SEEN;
}

int main(int argc, char **argv) {
  (void)argv;
  struct item i = {0};
  take(&i, strdup("own"));
  puts(get(&i)); // CHECK: own
  empty(&i);
  i.type |= IS_REFERENCE;
  i.shared = "shared";
  i.constant = "constant";
  puts(get(&i)); // CHECK-NEXT: shared
  i.type = 0;
  // CHECK-NEXT: 1 1
  printf("%d %d\n", i.text == NULL, i.name == NULL);
  if (argc > 1)
    // WRONG: weavec: union-member at {{.*}}: 'constant'
    puts(i.constant);
  return 0;
}
#else
void lose(struct item *i, char *WEAVEC_OWNED text) {
  empty(i);
  i->text = text;
  // BAD: union-shared-tag.c:[[@LINE+1]]:6: error: 'i->text' is cleared by the store of 'type' while it may still own its block [weavec-safe:owner-leak]
  i->type |= IS_REFERENCE;
}
#endif
