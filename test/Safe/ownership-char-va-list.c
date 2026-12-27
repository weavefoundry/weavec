// RFC 0066 amendment 5: what a `va_list` leads to is lent; where one is a
// `char *`, as on 32-bit x86 and on macOS, an owned `char *` is an owner still.
// RUN: %weavec_cc --target=i386-linux-gnu -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
struct state {
  char *WEAVEC_OWNED name;
};
void taker(struct state *s);
void puts_all(struct state *WEAVEC_PRESERVES s, const char *WEAVEC_NULL_TERMINATED format, __builtin_va_list list);
// expected-error@+1 {{'s' is WEAVEC_PRESERVES, and 'gives' calls 'taker', which may release what 's' owns [weavec-safe:owner-path]}}
void gives(struct state *WEAVEC_PRESERVES s) { taker(s); }
void prints(struct state *WEAVEC_PRESERVES s, const char *WEAVEC_NULL_TERMINATED format, __builtin_va_list list) {
  puts_all(s, format, list);
}
