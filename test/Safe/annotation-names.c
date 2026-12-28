// RFC 0041 amendment 41: a name that begins as an annotation does, stands where
// one goes and is no macro is one error, with the annotation that was meant,
// and ends the compile: the parser would take it for the name of what is
// declared.
//
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -Xclang -verify %t/names.c
// RUN: %weavec_cc -fsyntax-only -Xclang -verify %t/names.c
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -Xclang -verify %t/header.c
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -Xclang -verify %t/own.c
// RUN: %weavec_cxx -fsyntax-only -fweavec-safe -Xclang -verify %t/own.cpp

//--- names.c
#include <stddef.h>
#include <weavec.h>

// (Not in a comment, WEAVEC_SOMETHING, nor in a string.)
static const char text[] = "WEAVEC_STRING x";

struct buffer {
  char *WEAVEC_OWNED WEAVEC_CSTR name; // expected-error {{'WEAVEC_CSTR' is not an annotation of <weavec.h> [weavec-safe:bad-annotation]}} expected-note {{a string is 'WEAVEC_NULL_TERMINATED'}}
  char *WEAVEC_CSTR other;
  int *WEAVEC_COUNTED(size) data; // expected-error {{'WEAVEC_COUNTED' is not an annotation of <weavec.h>}} expected-note {{a number of elements is 'WEAVEC_COUNTED_BY(count)'}}
  size_t size;
  const char *note WEAVEC_BOROWED; // expected-error {{'WEAVEC_BOROWED' is not an annotation of <weavec.h>}} expected-note {{did you mean 'WEAVEC_BORROWED'?}}
};
int check(const char *WEAVEC_NONNULL p); // expected-error {{'WEAVEC_NONNULL' is not an annotation of <weavec.h>}} expected-note {{write nothing: an access through a pointer that is null stops the program}}

//--- header.c
char *WEAVEC_OWNED copy(const char *text); // expected-error {{'WEAVEC_OWNED' needs '#include <weavec.h>' [weavec-safe:bad-annotation]}}
int more(const char *WEAVEC_NULL_TERMINATED text);

//--- own.c
// expected-no-diagnostics
// Names of the program's own that begin alike.
enum WEAVEC_KIND { WEAVEC_ONE, WEAVEC_TWO = 2 };
typedef int WEAVEC_INT;
struct WEAVEC_PAIR {
  WEAVEC_INT WEAVEC_FIRST;
  int WEAVEC_SECOND, *WEAVEC_THIRD;
};
static int WEAVEC_ADD(int a, int b);
static int WEAVEC_ADD(int a, int b) { return a + b * WEAVEC_TWO; }
int sum(struct WEAVEC_PAIR *p, enum WEAVEC_KIND kind) {
  WEAVEC_INT all = p->WEAVEC_FIRST + p->WEAVEC_SECOND;
  if (kind == WEAVEC_ONE)
    goto WEAVEC_END;
  all = WEAVEC_ADD(all, (int)WEAVEC_TWO);
WEAVEC_END:
  return all;
}

//--- own.cpp
// expected-no-diagnostics
namespace WEAVEC_SPACE {
class WEAVEC_CLASS final {
public:
  using WEAVEC_TYPE = int;
  static constexpr WEAVEC_TYPE WEAVEC_VALUE = 3;
  WEAVEC_TYPE WEAVEC_GET() const { return WEAVEC_VALUE; }
};
template <typename WEAVEC_T> WEAVEC_T twice(WEAVEC_T x) { return x + x; }
} // namespace WEAVEC_SPACE
int all(const WEAVEC_SPACE::WEAVEC_CLASS &c) {
  WEAVEC_SPACE::WEAVEC_CLASS::WEAVEC_TYPE n = c.WEAVEC_GET();
  const auto WEAVEC_LOCAL = [&](int k) { return n + k; };
  return WEAVEC_SPACE::twice(WEAVEC_LOCAL(1));
}
