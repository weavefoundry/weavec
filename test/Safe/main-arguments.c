// The strings that the system gives `main` are no blocks of the heap: nothing
// there is an owner (RFC 0061 amendment 45).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

int main(int argc, char *WEAVEC_OWNED *argv) { // expected-error {{WEAVEC_OWNED is on what the system gives 'main', which is no block of the heap}}
  if (argc > 0) {
    free(argv[0]);
    argv[0] = NULL;
  }
  return 0;
}
