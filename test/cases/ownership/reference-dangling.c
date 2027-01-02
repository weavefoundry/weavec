// RFC 0043 §7, RFC 0058 §9: a reference (a pointer field that is not
// WEAVEC_OWNED) to a block its owner released stops the program where a
// safe function uses it in the checked build, at the access's guard. The
// fast build reads the dead block, zeroed (test/Guards/reference-load.c).
// FLAGS: -O2 -fweavec-safe -fweavec-safe-checks=full
#include <weavec.h>
#include <stdlib.h>

struct item { int v; };
struct cache { struct item *last; };

// (Where the compiler sees the release and the reference that is left, it
// says so: `escape`, RFC 0043 amendment 223. Here each is in a function of
// its own.)
__attribute__((noinline)) void drop(struct item *WEAVEC_OWNED it) { free(it); }

__attribute__((noinline)) void keep(struct cache *c,
                                    struct item *WEAVEC_ESCAPES it) {
  c->last = it;
}

__attribute__((noinline)) int recall(const struct cache *c) {
  return c->last->v; // TRAP: heap-use-after-free
}

WEAVEC_GUARDED int main(void) {
  struct cache c = {0};
  struct item *it = calloc(1, sizeof *it);
  if (it == NULL)
    return 1;
  it->v = 6;
  keep(&c, it);
  drop(it);
  return recall(&c);
}
