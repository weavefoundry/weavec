// RFC 0069 §4: a cast, or `?:` between functions, hides nothing of what a
// function keeps.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
struct Cur { const char *at; };
// expected-error@+1 {{every thread can reach the global 'kept', and 'const char *' is not safe to share [weavec-safe:thread-share]}}
static const char *kept;
static void keep(const char *WEAVEC_ESCAPES p) { kept = p; }
using plain = void (*)(const char *);
// expected-error@+1 {{'keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
plain a() { return (plain)keep; }
// expected-error@+1 {{'keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
plain b() { return static_cast<plain>(keep); }
// expected-error@+1 {{'keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
plain c() { return plain(keep); }
// expected-error@+1 {{'keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
void d() { char t[4] = "abc"; ((plain)keep)(t); }
// expected-error@+1 {{'keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
void e() { char t[4] = "abc"; auto f = static_cast<plain>(keep); f(t); }
// expected-error@+1 {{'keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
void g(bool x, plain h) { char t[4] = "abc"; (x ? keep : h)(t); }
// expected-error@+1 {{'keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
void i(bool x, plain h) { char t[4] = "abc"; (x ? h : keep)(t); }
// expected-error@+1 {{a borrow of 't' is stored in what the function it is given to keeps, which outlives it [weavec-safe:escape]}}
void j() { char t[4] = "abc"; auto f = keep; f(t); }
