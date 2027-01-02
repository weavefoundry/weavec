// RFC 0041 §6, amendment 20: what a safe function returns does not point to a
// local of its own, however the address got there.
// FLAGS: -O1
#include <weavec.h>

struct node { int *at; };

WEAVEC_SAFE struct node made(int x) {
  int v = x;
  struct node n = {0};
  n.at = &v;
  return n;
} // TRAP: stack-escape

int main(void) { return *made(3).at; }
