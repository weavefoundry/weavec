// RFC 0051 amendment 29: a local that is read before anything was stored in it
// is an error in a safe unit, under Clang's own names. It would read as zero.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -Werror %s
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -fno-caret-diagnostics %s 2>&1 | FileCheck %s
#include <stddef.h>

int never(void) {
  int x;
  return x + 1; // expected-error {{variable 'x' is uninitialized when used here}}
}
// CHECK: error: variable 'x' is uninitialized when used here [-Werror,-Wuninitialized]
// CHECK: note: initialize the variable 'x' to silence this warning

int oneArm(int c) {
  const char *p;
  if (c) // expected-error {{variable 'p' is used uninitialized whenever 'if' condition is false}}
    p = "a";
  return p != NULL;
}
// CHECK: error: variable 'p' is used uninitialized whenever 'if' condition is false [-Werror,-Wsometimes-uninitialized]

int noDefault(int c) {
  int x;
  switch (c) {
  case 0:
    x = 1;
    break;
  default: // expected-error {{variable 'x' is used uninitialized whenever switch default is taken}}
    break;
  }
  return x;
}

// Assigned on every path, or by a call that is given the address.
void get(int *p);
int filled(void) {
  int x;
  get(&x);
  return x;
}
int bothArms(int c) {
  int x;
  if (c)
    x = 1;
  else
    return 0;
  return x;
}
int once(int c) {
  int x;
  do {
    x = c--;
  } while (c > 0);
  return x;
}
