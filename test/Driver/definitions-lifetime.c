// RFC 0051 §5: a declaration that does not say what its definition does of a
// result (WEAVEC_LIFETIMEBOUND) is a different one: its callers would keep a
// local they pass in their own frame, while the result points into it.
// RUN: rm -rf %t && mkdir -p %t
// RUN: %weavec_cc -O1 -fweavec-safe -DDEFINES -c %s -o %t/skip.o
// RUN: %weavec_cc -O1 -fweavec-safe -c %s -o %t/main.o
// RUN: not %weavec_cc %t/skip.o %t/main.o -o %t/prog 2>&1 | FileCheck %s
// RUN: %weavec_cc -O1 -fweavec-safe -DAGREES -c %s -o %t/main.o
// RUN: %weavec_cc %t/skip.o %t/main.o -o %t/prog && %t/prog
// CHECK: weavec-cc: error: 'skip' is declared differently in two safe units [weavec-safe:definition-mismatch]
// CHECK: note: here it is '{{.*}}WEAVEC_LIFETIMEBOUND{{.*}}' (
#include <weavec.h>
#ifdef DEFINES
const char *skip(const char *WEAVEC_NULL_TERMINATED text WEAVEC_LIFETIMEBOUND) {
  while (*text == ' ')
    text++;
  return text;
}
#else
#ifdef AGREES
const char *skip(const char *WEAVEC_NULL_TERMINATED text WEAVEC_LIFETIMEBOUND);
#else
const char *skip(const char *WEAVEC_NULL_TERMINATED text);
#endif
int main(void) { return *skip("  a") == 'a' ? 0 : 1; }
#endif
