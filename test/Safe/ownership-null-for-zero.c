// A function of the program through which it allocates, resizes and releases,
// as interpreters have one: with a size of 0 it returns null, so its result
// need not be kept (RFC 0043, amendment 176).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

static size_t allocated;
static void *WEAVEC_OWNED resize(void *WEAVEC_OWNED old, size_t from,
                                 size_t to) {
  allocated += to - from;
  if (to == 0) {
    free(old);
    return NULL;
  }
  void *result = realloc(old, to);
  if (result == NULL)
    exit(1);
  return result;
}
#define FREE(type, pointer) resize(pointer, sizeof(type), 0)

// The other order, and `!size`.
static void *WEAVEC_OWNED resize_not(void *WEAVEC_OWNED old, size_t to) {
  if (!to) {
    free(old);
    return NULL;
  } else {
    void *result = realloc(old, to);
    if (result == NULL)
      exit(1);
    return result;
  }
}

// The size is changed before it is tested.
static void *WEAVEC_OWNED resize_more(void *WEAVEC_OWNED old, size_t to) {
  to += 8;
  if (to == 0) {
    free(old);
    return NULL;
  }
  void *result = realloc(old, to);
  if (result == NULL)
    exit(1);
  return result;
}

// Something else is returned first.
static void *WEAVEC_OWNED resize_first(void *WEAVEC_OWNED old, size_t to) {
  if (old == NULL)
    return malloc(8);
  if (to == 0) {
    free(old);
    return NULL;
  }
  void *result = realloc(old, to);
  if (result == NULL)
    exit(1);
  return result;
}

struct point {
  int x, y;
};
void all(int n) {
  struct point *p = resize(NULL, 0, sizeof *p);
  p->x = n;
  FREE(struct point, p);
  char *text = resize_not(NULL, 10);
  resize_not(text, 0);
  char *more = resize_more(NULL, 10);
  resize_more(more, 0); // expected-error {{the result of 'resize_more' owns a block and is not kept in an owner}}
  char *first = resize_first(NULL, 10);
  resize_first(first, 0); // expected-error {{the result of 'resize_first' owns a block and is not kept in an owner}}
  char *big = resize_not(NULL, 10);
  resize_not(big, 20); // expected-error {{the result of 'resize_not' owns a block and is not kept in an owner}}
}
