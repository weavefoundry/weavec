// RFC 0061 amendments 12 to 15: what 'weavec fix' writes for an owner taken
// out of an array, for one chosen by '?:', for one released again where the
// call that takes it was one of several tests, and for a member that may own
// a string already.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c --match-full-lines --strict-whitespace
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -fno-caret-diagnostics %t/f.c 2>&1 | FileCheck %s --check-prefix=LEFT --implicit-check-not=error:
// FIX: 10 errors before, 2 after
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct entry {
  char *WEAVEC_OWNED key;
  int value;
};
struct stack {
  int n;
  char *WEAVEC_OWNED items[8];
  struct entry entries[8];
  char *WEAVEC_OWNED name;
};

// The last one, whose count says that it went.
char *WEAVEC_OWNED pop(struct stack *s) {
  if (s->n == 0)
    return NULL;
  // CHECK:  char *taken = s->items[--s->n];
  // CHECK-NEXT:  s->items[s->n] = NULL;
  // CHECK-NEXT:  return taken;
  return s->items[--s->n];
}
struct entry pop_entry(struct stack *s) {
  // CHECK:  struct entry taken = s->entries[--s->n];
  // CHECK-NEXT:  s->entries[s->n] = (struct entry){0};
  // CHECK-NEXT:  return taken;
  return s->entries[--s->n];
}
char *WEAVEC_OWNED pop_any(struct stack *s) {
  // CHECK:  if (s->n > 0)
  // CHECK-NEXT:    { char *taken = s->items[--s->n]; s->items[s->n] = NULL; return taken; }
  // CHECK-NEXT:  return NULL;
  return s->n > 0 ? s->items[--s->n] : NULL;
}
// Nothing says that this one is no element now.
char *WEAVEC_OWNED at(struct stack *s, int i) {
  // LEFT: :[[#]]:10: error: 's->items[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]
  // LEFT-NEXT: note: choice: take it into a local, write 's->items[i] = NULL;', and then return the local, if nothing reads it as a reference after this
  // CHECK:  return s->items[i];
  return s->items[i];
}
// The upper half goes to another, and the count is lowered after that; what
// is left goes to a third, which ends the block.
void split(struct stack *s, struct stack *to) {
  int half = s->n / 2;
  for (int j = half; j < s->n; j++) {
    if (to->items[j - half])
      abort();
    // CHECK:    to->items[j - half] = s->items[j];
    // CHECK-NEXT:    s->items[j] = NULL;
    to->items[j - half] = s->items[j];
  }
  to->n = s->n - half;
  s->n = half;
}

// A function that takes both, whatever it returns.
bool put(struct stack *s, char *WEAVEC_OWNED key, char *WEAVEC_OWNED value);
int add(struct stack *s, const char *k, const char *v) {
  char *key = strdup(k);
  char *value = strdup(v);
  // Where the call was not made, one of them may be there.
  // CHECK:  if (!key || !value) {
  // CHECK-NEXT:    free(key);
  // CHECK-NEXT:    free(value);
  // CHECK-NEXT:    return -1;
  // CHECK-NEXT:  }
  // CHECK-NEXT:  if (!put(s, key, value)) {
  // CHECK-NEXT:    return -1;
  // CHECK-NEXT:  }
  if (!key || !value || !put(s, key, value)) {
    free(key);
    free(value);
    return -1;
  }
  return 0;
}
bool push(struct stack *s, char *WEAVEC_OWNED item);
int add_one(struct stack *s, const char *k) {
  char *item = strdup(k);
  // Where it was not made, there is none.
  // CHECK:  if (!item || !push(s, item)) {
  // CHECK-NEXT:    return -1;
  // CHECK-NEXT:  }
  if (!item || !push(s, item)) {
    free(item);
    return -1;
  }
  return 0;
}

// The struct was initialized: the function reads it.
void rename_stack(struct stack *s, const char *name) {
  if (s->n == 0)
    return;
  // CHECK:  free(s->name);
  // CHECK-NEXT:  s->name = strdup(name);
  s->name = strdup(name);
}
// Nothing says so here.
void name_stack(struct stack *s, const char *name) {
  // LEFT: :[[#]]:6: error: 's->name' is assigned over while it may still own its block [weavec-safe:owner-leak]
  // LEFT-NEXT: note: choice: write 'free(s->name);' before this, if what the struct held was initialized
  // CHECK:  s->name = strdup(name);
  s->name = strdup(name);
}
// (It releases what it does not take.)
bool push(struct stack *s, char *WEAVEC_OWNED item) {
  if (s->n < 0 || s->n >= 8) {
    free(item);
    return false;
  }
  free(s->items[s->n]);
  s->items[s->n++] = item;
  return true;
}
