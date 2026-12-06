// RFC 0057 §3.5: a function the program gives a foreign function to call
// back is called with what the contract's parameter type says, so its own
// parameters say the same: a bound the contract declares and the function
// does not is call-args, with the fix that writes it. A function that
// declares what the contract does, and a callback of a row of the table,
// are accepted.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -fdiagnostics-parseable-fixits %s 2>&1 | FileCheck %s --check-prefix=FIXIT
#include <weavec.h>
#include <stddef.h>
#include <stdlib.h>

struct lib_parser;
typedef int lib_on_data(void *user, const char *WEAVEC_COUNTED_BY(len) data, size_t len);
WEAVEC_FOREIGN void lib_set_handler(struct lib_parser *p, lib_on_data *handler, void *user);
WEAVEC_FOREIGN int lib_each(struct lib_parser *p,
                            int (*visit)(const char *WEAVEC_NULL_TERMINATED key, void *user),
                            void *user);

WEAVEC_SAFE int counted(void *user, const char *WEAVEC_COUNTED_BY(len) data, size_t len) {
  return len > 0 ? data[0] + (user != NULL) : 0;
}
WEAVEC_SAFE int bare(void *user, const char *data, size_t len) {
  return len > 0 && user != NULL ? data[0] : 0;
}
WEAVEC_SAFE int key_string(const char *WEAVEC_NULL_TERMINATED key, void *user) {
  return key[0] + (user != NULL);
}
WEAVEC_SAFE int key_bare(const char *key, void *user) {
  return key[0] + (user != NULL);
}
WEAVEC_SAFE int by_value(const void *a, const void *b) {
  return *(const int *)a - *(const int *)b;
}

WEAVEC_SAFE int gives(struct lib_parser *p, int *WEAVEC_COUNTED_BY(n) v, size_t n) {
  lib_set_handler(p, counted, NULL);
  lib_set_handler(p, bare, NULL);    // expected-error {{'bare' is passed where 'lib_set_handler' declares 'WEAVEC_COUNTED_BY(len)' for parameter 2, and declares none [weavec-safe:call-args]}}
  qsort(v, n, sizeof(int), by_value); // a row of the table
  return lib_each(p, key_string, NULL) +
         lib_each(p, key_bare, NULL); // expected-error {{'key_bare' is passed where 'lib_each' declares 'WEAVEC_NULL_TERMINATED' for parameter 1, and declares none [weavec-safe:call-args]}}
}
// The fix writes what the contract declares on the function's parameter.
// FIXIT: note: fix (certain): declare it 'WEAVEC_COUNTED_BY(len) data'
// FIXIT: fix-it:"{{.*}}foreign-callback.c":{23:46-23:46}:"WEAVEC_COUNTED_BY(len) "
// FIXIT: note: fix (certain): declare it 'WEAVEC_NULL_TERMINATED key'
// FIXIT: fix-it:"{{.*}}foreign-callback.c":{29:38-29:38}:"WEAVEC_NULL_TERMINATED "
