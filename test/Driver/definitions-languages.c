// RFC 0051 amendment 28: a header that a C file and a C++ file include says one
// thing: a pointer to a function with no parameters, `wchar_t`, a `bool`,
// a struct and an enumeration with no name of their own.
// RUN: rm -rf %t && mkdir -p %t
// RUN: %weavec_cc -std=c17 -fweavec-safe -DUSES -c %s -o %t/uses.o
// RUN: %weavec_cxx -std=c++20 -fweavec-safe -x c++ -DDEFINES -c %s -o %t/defines.o
// RUN: %weavec_cxx %t/uses.o %t/defines.o -o %t/prog
// RUN: %t/prog | FileCheck %s
// CHECK: 1.5 3 7 b
// A real difference is one still.
// RUN: %weavec_cc -std=c17 -fweavec-safe -DUSES -DOTHER -c %s -o %t/uses.o
// RUN: not %weavec_cxx %t/uses.o %t/defines.o -o %t/prog 2>&1 | FileCheck %s --check-prefix=OTHER
// OTHER: error: 'define' is declared differently in two safe units [weavec-safe:definition-mismatch]
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <weavec.h>

#ifdef __cplusplus
extern "C" {
#endif
#ifdef OTHER
typedef double (*fun0)(int);
#else
typedef double (*fun0)(void);
#endif
typedef enum { OFF, ON } state;
typedef struct {
  fun0 call;
  void (*done)(void);
  state now;
  struct inner {
    wchar_t letter;
    bool set;
  } in;
  union {
    int count;
    unsigned bits;
  } u;
} table;
double define(fun0 f);
int width(const wchar_t *text, wchar_t until);
int run(const table *t, void (*each)(void));
char first(const char *text);
#ifdef __cplusplus
}
#endif

#ifdef DEFINES
double define(fun0 f) { return f(); }
int width(const wchar_t *text, wchar_t until) {
  int n = 0;
  while (text[n] != 0 && text[n] != until)
    ++n;
  return n;
}
int run(const table *t, void (*each)(void)) {
  each();
  return t->now == ON && t->in.set ? 7 : 0;
}
char first(const char *text) { return *text; }
#else
#ifdef OTHER
static double one(int x) { return x; }
#else
static double one(void) { return 1.5; }
#endif
static void nothing(void) {}
int main(void) {
  const table t = {one, nothing, ON, {L'x', true}, {0}};
  printf("%g %d %d %c\n", define(one), width(L"abcd", L'd'), run(&t, nothing),
         first("bc"));
  return 0;
}
#endif
