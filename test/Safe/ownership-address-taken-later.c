// RFC 0043, amendment 301: a struct whose address is taken only later, or on
// another path, is lent to nobody when a call is given what it owned.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
// owner-slot on a by-value parameter: "'j.text' is moved out and still holds
// the pointer when 'val_free' runs". Nothing can reach 'j' when val_free(x)
// runs: its address is taken only later, on the other path.
#include <weavec.h>
typedef struct {
  char *WEAVEC_OWNED text;
} val;
void val_free(val v);
static val *slot_of(val *v) { return v; }
val set(val j, int i, val x) {
  if (i < 0) {
    val_free(j);
    val_free(x); // error here
    return (val){0};
  }
  val *slot = slot_of(&j);
  val_free(*slot);
  *slot = x;
  return j;
}
