// The locals that a computed goto leaves end there (RFC 0043, amendment
// 311).
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <string>
#include <vector>
int run2(const std::vector<int> &code) {
  static const void *const go[] = {&&add, &&make, &&stop};
  int sum = 0;
  std::size_t i = 0;
  const int *at = &sum;
  // expected-error@+1 {{a computed 'goto' is not followed by the rules [weavec-safe:not-modeled]}}
  goto *go[code[i] % 3];
add:
  {
    int here = code[i++];
    at = &here;
    sum += *at;
    // expected-error@+1 {{a computed 'goto' is not followed by the rules [weavec-safe:not-modeled]}}
    goto *go[code[i] % 3];
  }
make:
  {
    int &s = sum;
    s += 2;
    i++;
    // expected-error@+1 {{a computed 'goto' is not followed by the rules [weavec-safe:not-modeled]}}
    goto *go[code[i] % 3];
  }
stop:
  // expected-error@+1 {{'at' points into 'here', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return sum + *at;
}
