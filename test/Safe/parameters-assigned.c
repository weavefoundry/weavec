// RFC 0041 amendment 40, RFC 0069 amendment 4: a parameter that was assigned or
// stepped before it is kept or returned.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <weavec.h>

struct item {
  int v;
};
struct holder {
  const struct item *item;
};
const struct item *second(const struct item *p,
                          const struct item *q WEAVEC_LIFETIMEBOUND);
const struct item *sometimes(const struct item *p,
                             const struct item *q WEAVEC_LIFETIMEBOUND, int c);
const struct item *earlier(const struct item *p,
                           const struct item *q WEAVEC_LIFETIMEBOUND);
const struct item *in_loop(const struct item *p,
                           const struct item *q WEAVEC_LIFETIMEBOUND, int n);
void keep(struct holder *to, const struct item *p,
          const struct item *WEAVEC_ESCAPES q);
void keep_before(struct holder *to, const struct item *p,
                 const struct item *WEAVEC_ESCAPES q);
void keep_jump(struct holder *to, const struct item *p,
               const struct item *WEAVEC_ESCAPES q, int n);

const struct item *second(const struct item *p, const struct item *q) {
  p = q;
  return p;
}
const struct item *sometimes(const struct item *p, const struct item *q,
                             int c) {
  if (c)
    p = q;
  return p; // bad
}
const struct item *earlier(const struct item *p, const struct item *q) {
  const struct item *r = p;
  p = q;
  return r; // bad
}
const struct item *in_loop(const struct item *p, const struct item *q, int n) {
  while (n--) {
    if (n == 3)
      return p; // bad
    p = q;
  }
  p = q;
  return p;
}
void keep(struct holder *to, const struct item *p, const struct item *q) {
  p = q;
  to->item = p;
}
void keep_before(struct holder *to, const struct item *p,
                 const struct item *q) {
// expected-error@+1 {{'p' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  to->item = p; // bad
  p = q;
}
void keep_jump(struct holder *to, const struct item *p, const struct item *q,
               int n) {
  if (n)
    goto end;
  p = q;
end:
// expected-error@+1 {{'p' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  to->item = p; // bad
}

void skip(const char *WEAVEC_NULL_TERMINATED WEAVEC_KEPT_BY(next) p,
          const char *WEAVEC_BORROWED *next);
void skip(const char *WEAVEC_NULL_TERMINATED WEAVEC_KEPT_BY(next) p,
          const char *WEAVEC_BORROWED *next) {
  while (*p == ' ')
    p++;
  *next = p;
}
void either(const char *WEAVEC_NULL_TERMINATED WEAVEC_KEPT_BY(next) p,
            const char *WEAVEC_BORROWED *next,
            const char *WEAVEC_NULL_TERMINATED other);
void either(const char *WEAVEC_NULL_TERMINATED WEAVEC_KEPT_BY(next) p,
            const char *WEAVEC_BORROWED *next,
            const char *WEAVEC_NULL_TERMINATED other) {
  if (*p == '\0')
    p = other;
  *next = p; // bad
}
