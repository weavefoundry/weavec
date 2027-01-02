// RFC 0041 amendment 42: an annotation that stands where it says nothing is an
// error that says where it goes, with the change that puts it there.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify %t/places.h
// RUN: %weavec_cxx -x c++ -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify %t/places.h
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify %t/references.cpp
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -fdiagnostics-parseable-fixits %t/places.h 2>&1 | FileCheck %s --check-prefix=FIX
// FIX: places.h":{5:9-5:9}:"WEAVEC_OWNED "
// FIX: places.h":{5:13-5:26}:""
// FIX: places.h":{14:{{[0-9]+-14:[0-9]+}}}:""
// FIX: places.h":{14:{{[0-9]+-14:[0-9]+}}}:" WEAVEC_LIFETIMEBOUND"

//--- places.h
#include <stddef.h>
#include <weavec.h>

struct entry {
  char *name WEAVEC_OWNED; // expected-error {{'WEAVEC_OWNED' goes after the '*', before the name: '*WEAVEC_OWNED name' [weavec-safe:bad-annotation]}}
  int *data WEAVEC_BORROWED WEAVEC_COUNTED_BY(size); // expected-error {{'WEAVEC_BORROWED' goes after the '*', before the name: '*WEAVEC_BORROWED data'}} expected-error {{'WEAVEC_COUNTED_BY' goes after the '*', before the name: '*WEAVEC_COUNTED_BY(size) data'}}
  size_t size;
  const char *WEAVEC_LIFETIMEBOUND text; // expected-error {{a member that points to what something else owns is 'WEAVEC_BORROWED' [weavec-safe:bad-annotation]}}
};
size_t sum(const int *p WEAVEC_COUNTED_BY(n), size_t n); // expected-error {{'*WEAVEC_COUNTED_BY(n) p'}}
void take(WEAVEC_OWNED char *p); // expected-error {{'*WEAVEC_OWNED p'}}
void walk(struct entry *const e WEAVEC_PRESERVES); // expected-error {{'*WEAVEC_PRESERVES e'}}
size_t both(const char *s WEAVEC_ESCAPES, int n); // expected-error {{'*WEAVEC_ESCAPES s'}}
const char *text(const char *WEAVEC_LIFETIMEBOUND p); // expected-error {{'WEAVEC_LIFETIMEBOUND' goes after the name of the parameter that the result points into: 'p WEAVEC_LIFETIMEBOUND' [weavec-safe:bad-annotation]}}
const char *part(const char *p, size_t at) WEAVEC_LIFETIMEBOUND; // expected-error {{'WEAVEC_LIFETIMEBOUND' goes after the name of the parameter that the result points into [weavec-safe:bad-annotation]}}
/* Right. */
int *WEAVEC_COUNTED_BY(n) make(size_t n);
const char *rest(const char *p WEAVEC_LIFETIMEBOUND, size_t at);

//--- references.cpp
#include <string>
#include <string_view>
#include <weavec.h>

class Names {
public:
  void keep(const std::string &name WEAVEC_ESCAPES) { last_ = &name; } // expected-error {{'WEAVEC_ESCAPES' goes after the '&', before the name: '&WEAVEC_ESCAPES name'}}
  void keep_moved(WEAVEC_ESCAPES std::string &&name); // expected-error {{'&&WEAVEC_ESCAPES name'}}
  void name(std::string_view text WEAVEC_ESCAPES); // expected-error {{'WEAVEC_ESCAPES' goes before the name: 'WEAVEC_ESCAPES text'}}
  const std::string *WEAVEC_BORROWED last_ = nullptr;
};
