// RFC 0069 §3: a declaration that does not say what its definition keeps is
// `definition-mismatch` at the link; the parameters' names do not matter.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec_cc -fweavec-safe -c a.c b.c
// RUN: cd %t && not %weavec_cc a.o b.o -o x 2>&1 | FileCheck %s
// CHECK: error: 'unsaid' is declared differently in two safe units [weavec-safe:definition-mismatch]
// CHECK: error: 'found' is declared differently in two safe units [weavec-safe:definition-mismatch]
// CHECK-NOT: error: 'renamed'
//--- a.c
#include <weavec.h>
struct lexer {
  const char *WEAVEC_BORROWED at;
};
void unsaid(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) s) { lx->at = s; }
void renamed(struct lexer *l, const char *WEAVEC_KEPT_BY(l) s) { l->at = s; }
void found(struct lexer *lx, const char *s) { lx->at = s; }
//--- b.c
#include <weavec.h>
struct lexer {
  const char *WEAVEC_BORROWED at;
};
void unsaid(struct lexer *lx, const char *s);
void renamed(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) s);
void found(struct lexer *lx, const char *s);
int main(void) {
  struct lexer lx = {0};
  unsaid(&lx, "a");
  renamed(&lx, "a");
  found(&lx, "a");
  return 0;
}
