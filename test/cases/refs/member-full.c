// RFC 0058: the checked build of member.c stops where the stale reference
// is used.
// FLAGS: -O2 -fweavec-safe -fweavec-safe-checks=full
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct account { long owner; long balance; };
struct request { struct account *account; };

__attribute__((noinline)) long balance(const struct request *r) {
  return r->account->balance; // TRAP: heap-use-after-free
}

int main(void) {
  struct request r = {0};
  struct account *guest = calloc(1, sizeof *guest);
  if (guest == NULL)
    return 1;
  guest->balance = 10;
  r.account = guest;
  free(guest);
  struct account *root = calloc(1, sizeof *root);
  if (root == NULL)
    return 1;
  root->balance = 1000000;
  printf("%ld\n", balance(&r));
  free(root);
  return 0;
}
