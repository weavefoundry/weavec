// RFC 0061 §2: a pointer to a function that is given to another one, which
// says who owns what, is said the same where it is declared.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: %weavec fix %t/f.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/f.c
#include <stdlib.h>
#include <weavec.h>

// FIX: weavec: fix: 3 edits in 1 file; 2 errors before, 0 after

struct hooks {
  // FIXED: void *WEAVEC_OWNED (*malloc_fn)(size_t size);
  void *(*malloc_fn)(size_t size);
  // FIXED: void (*free_fn)(void *WEAVEC_OWNED p);
  void (*free_fn)(void *p);
};
struct inner {
  void *WEAVEC_OWNED (*allocate)(size_t size);
  void (*release)(void *WEAVEC_OWNED p);
};
static struct inner all = {malloc, free};

void set_hooks(const struct hooks *hooks) {
  if (hooks->malloc_fn)
    all.allocate = hooks->malloc_fn;
  if (hooks->free_fn)
    all.release = hooks->free_fn;
}
