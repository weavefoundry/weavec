// What a header says inside the type of a pointer to a function holds in the
// definition too (RFC 0042, amendment 54).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct vec {
  void *data;
  void (*release)(void *item);
} vec;
typedef struct own {
  void *WEAVEC_OWNED data;
  void (*release)(void *WEAVEC_OWNED item);
} own;
void vec_init(vec *v, void (*release)(void *WEAVEC_OWNED item));
void own_init(own *v, void (*release)(void *WEAVEC_OWNED item));
void twice(void *WEAVEC_OWNED p, void (*release)(void *WEAVEC_OWNED item));
void once(void *WEAVEC_OWNED p, void (*release)(void *WEAVEC_OWNED item));
void through(void *WEAVEC_OWNED p, void (*release)(void *WEAVEC_OWNED item));
// expected-error@+1 {{'release' takes an owner as parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
void vec_init(vec *v, void (*release)(void *item)) { v->release = release; }
void own_init(own *v, void (*release)(void *item)) { v->release = release; }
void twice(void *p, void (*release)(void *item)) {
  release(p);
// expected-error@+1 {{'p' is used after it was moved to 'release' [weavec-safe:owner-moved]}}
  release(p);
}
void once(void *p, void (*release)(void *item)) { release(p); }
void through(void *p, void (*release)(void *item)) { (*release)(p); }
