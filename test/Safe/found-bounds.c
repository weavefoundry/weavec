// RFC 0056 §1, §10: under the default (`-fweavec-safe-bounds=found`) a
// pointer with no declared bound is indexed, stepped and handed to a
// library function or to a declared bound with no error: its bound is found
// when the function runs. `index-single` keeps what no record can answer (a
// pointer to no element type), and `call-args` what the compiler decides (an
// object it sees and more bytes than it has).
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -fsyntax-only -fweavec-safe-bounds=found -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe-bounds=some %s 2>&1 | FileCheck %s --check-prefix=VALUE
// VALUE: error: invalid value 'some' in '-fweavec-safe-bounds=some'
#include <stddef.h>
#include <string.h>
#include <weavec.h>

struct buffer { char *data; size_t length; };
struct message { char name[8]; int id; };

// A parameter, a member, a result and a global, indexed and stepped.
WEAVEC_SAFE int third(const int *p) { return p[2]; }
WEAVEC_SAFE void put(struct buffer *b, size_t i, char c) { b->data[i] = c; }
WEAVEC_SAFE const char *skip(const char *p WEAVEC_LIFETIMEBOUND) {
  while (*p == ' ')
    p++;
  return p;
}
int *table(void);
WEAVEC_SAFE int entry(int i) { return table()[i]; }
extern int *shared;
WEAVEC_SAFE int global(int i) { return *(shared + i); }
WEAVEC_SAFE int below(const int *p) { return p[-1]; }

// A local made from one shares its bound.
WEAVEC_SAFE int local(const int *p, int n) {
  const int *q = p + 1;
  int total = 0;
  for (int i = 0; i + 1 < n; ++i)
    total += q[i];
  return total;
}

// §5: a library call that accesses a range or reads a string through one.
WEAVEC_SAFE void copy(char *to, const char *from, size_t n) { memcpy(to, from, n); }
WEAVEC_SAFE void rename_to(char *name, const char *from) { strcpy(name, from); }
WEAVEC_SAFE size_t length(const char *text) { return strlen(text); }

// §5: where a declaration gives a bound, the count is compared with the
// found one.
WEAVEC_SAFE int sum(const int *WEAVEC_COUNTED_BY(n) values, size_t n);
WEAVEC_SAFE int some(const int *p, size_t n) { return sum(p, n); }
WEAVEC_SAFE void keep(struct message *m, const char *WEAVEC_NULL_TERMINATED s);
WEAVEC_SAFE void named(struct message *m, const char *s) { keep(m, s); }

// §10: what `index-single` keeps: no record says what a `void *` steps over.
WEAVEC_SAFE void bytes(void *p) {
  p = p + 1;                      // expected-error {{'p' points to no element type and cannot be indexed or offset [weavec-safe:index-single]}}
  (void)p;
}

// §10: what `call-args` keeps: the compiler sees the object, and more bytes
// than it has. Through a parameter the same call is compared with the found
// bound when it runs.
WEAVEC_SAFE void clear(struct message *m, char *to, const char *from) {
  int one = 0;
  memset(&one, 0, sizeof one);
  memset(&one, 0, 8);             // expected-error {{'&one' points to one object, and 'memset' may access more than its 4 bytes through it [weavec-safe:call-args]}} expected-warning {{will always overflow}}
  memset(&m->id, 0, 8);           // expected-error {{[weavec-safe:call-args]}}
  memcpy(to, from, 2);
}

// Amendment 46: the bytes a library call reads through a `void *`, clears, or
// writes to what a call has just returned have a found bound too. Bytes it
// writes through a parameter or a member may be a pointer of the caller's
// object, and their number is declared.
void *plain(size_t size);
struct opaque { void *bytes; };
WEAVEC_SAFE void joined(const char *s) { strcpy(plain(4), s); }
WEAVEC_SAFE void filled(const char *s, size_t n) { memcpy(plain(n), s, n); }
WEAVEC_SAFE void cleared(void *p, size_t n) { memset(p, 0, n); }
WEAVEC_SAFE int equal(const void *a, const struct opaque *b, size_t n) {
  return memcmp(a, b->bytes, n);
}
WEAVEC_SAFE void sized(void *WEAVEC_SIZED_BY(n) p, const char *s, size_t n) {
  memcpy(p, s, n);
}
WEAVEC_SAFE void unknown(void *p, const char *s) {
  strcpy(p, s); // expected-error {{'strcpy' accesses bytes through 'p', and nothing says how many it has [weavec-safe:call-args]}}
}
WEAVEC_SAFE void through(struct opaque *b, int c, size_t n) {
  memset(b->bytes, c, n); // expected-error {{'memset' accesses bytes through 'b->bytes', and nothing says how many it has [weavec-safe:call-args]}}
}
