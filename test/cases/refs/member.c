// RFC 0058: a reference kept in a member. Its block, released, waits for a
// sweep: the next object of its type is another block, and the stale
// reference reads its own dead object, zeroed, never the new one.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct account { long owner; long balance; };
struct request { struct account *account; };

__attribute__((noinline)) long balance(const struct request *r) {
  return r->account->balance;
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
  root->owner = 1;
  root->balance = 1000000;
  const long seen = balance(&r);
  printf("%ld\n", seen);
  if (seen != 0 || root->balance != 1000000)
    abort();
  free(root);
  return 0;
}
