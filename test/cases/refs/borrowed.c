// RFC 0062: a caller keeps a pointer to a block that the function it calls
// releases through another pointer to the same table. The block waits for a
// sweep while the caller borrows its type: the pointer reads its own dead
// object, zeroed, never the one allocated after it.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct account { long owner; long balance; };
struct table { struct account *WEAVEC_OWNED current; };
struct request { struct table *table; };

static struct account *WEAVEC_OWNED opened(long owner, long balance) {
  struct account *made = calloc(1, sizeof *made);
  if (made == NULL)
    abort();
  made->owner = owner;
  made->balance = balance;
  return made;
}

__attribute__((noinline)) void change(struct table *table) {
  free(table->current);
  table->current = NULL;
  table->current = opened(2, 1000000);
}

__attribute__((noinline)) long serve(const struct request *r,
                                     struct table *table) {
  const struct account *account = r->table->current;
  if (account == NULL)
    return -1;
  change(table);
  return account->balance;
}

int main(void) {
  struct table table = {opened(1, 5)};
  const struct request request = {&table};
  const long balance = serve(&request, &table);
  free(table.current);
  printf("%ld\n", balance);
  return balance == 0 ? 0 : 1;
}
