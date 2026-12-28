// RFC 0041 §4: an allocation's bounds are its requested size, so an index
// past it stops even inside the block's slot. (`a[n]` would be an error:
// RFC 0071.)
// FLAGS: -O2
#include <weavec.h>
#include <stdlib.h>

WEAVEC_SAFE int at(size_t n, size_t i) {
  int *a = calloc(n, sizeof *a);
  int r = a[i]; // TRAP: pointer-out-of-bounds
  free(a);
  return r;
}

int main(void) { return at(5, 5); }
