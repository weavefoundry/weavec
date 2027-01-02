// RFC 0069 amendment 6: a caller in another file goes by the types, so a
// function that keeps or returns the bytes of the struct itself, where they
// look like what it holds, is an error.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <weavec.h>
#include "Inputs/held-as-bytes.h"
// expected-error@+1 {{what is returned may point to the bytes of what 'r' points to, which callers take to be only what that holds [weavec-safe:escape]}}
struct slice ext_result(struct words *r WEAVEC_LIFETIMEBOUND) { return (struct slice){.at = (const char *)r->words, .length = sizeof r->words}; }
// expected-error@+1 {{what is kept may point to the bytes of what 'r' points to, which callers take to be only what that holds [weavec-safe:escape]}}
void ext_keep(struct words *WEAVEC_KEPT_BY(out) r, struct request *out) { out->name = (struct slice){.at = (const char *)r->words, .length = sizeof r->words}; }
const char *ext_plain(struct plain *r WEAVEC_LIFETIMEBOUND) { return (const char *)r->words; }
struct slice ext_in(struct words *r WEAVEC_LIFETIMEBOUND) { return r->in; }
