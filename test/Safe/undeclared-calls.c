// RFC 0051 amendment 27: nothing compares the arguments of a call with what the
// function reads if no declaration gives its parameters. Clang's own errors say
// so where the language does not allow it.
// RUN: %weavec_cc -std=gnu89 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %s 2>&1 | FileCheck --implicit-check-not="error:" %s
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Wno-implicit-function-declaration -DNEW -Xclang -verify=new -Xclang -verify-ignore-unexpected=note %s

int undeclared(char *text) {
  // CHECK: [[@LINE+1]]:{{[0-9]+}}: error: call to undeclared function 'fill'
  return fill(text, 3); /* expected-error {{'fill' is called, and nothing declares it [weavec-safe:variadic]}} new-error {{'fill' is called, and nothing declares it [weavec-safe:variadic]}} */
}

/* A builtin has no declaration, and says itself what it takes. */
int constant(int n) { return __builtin_constant_p(n) ? 1 : 2; }

int declared(char *text, int n);
int is_declared(char *text) { return declared(text, 3); }
