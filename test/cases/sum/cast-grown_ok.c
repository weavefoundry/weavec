// RFC 0054 §2.2, amendment 22: the twin of cast-grown.c: a block `calloc`
// made for 6 elements and `realloc` grew to 7 through a `void *` is read at
// element 6; an `int` array converted from a `void *` is
// read at its last element; the first struct of a block whose type
// begins with it is read; and so is the first copy of a struct nested in
// each element of an array member, and the last element of a `long` array
// member beside a pointer.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct b { long n; long m; };
struct outer { struct b first; long rest[2]; };
struct cell { struct b c; long y; };
struct row { struct cell cells[3]; };
struct tally { long xs[4]; char *p; };

__attribute__((noinline)) long grown(void) {
  struct b *WEAVEC_OWNED bs = calloc(6, sizeof *bs);
  if (bs == NULL)
    return -1;
  void *WEAVEC_OWNED g = realloc(bs, 7 * sizeof *bs);
  if (g == NULL) {
    free(bs);
    return -1;
  }
  struct b *WEAVEC_OWNED ds = g;
  ds[6].n = 42;
  long v = ds[6].n;
  free(ds);
  return v;
}

__attribute__((noinline)) long ints(void) {
  void *WEAVEC_OWNED g = calloc(5, sizeof(int));
  if (g == NULL)
    return -1;
  int *WEAVEC_OWNED xs = g;
  xs[4] = 7;
  long v = xs[4];
  free(xs);
  return v;
}

__attribute__((noinline)) long member(void) {
  struct outer *WEAVEC_OWNED os = calloc(4, sizeof *os);
  if (os == NULL)
    return -1;
  void *WEAVEC_OWNED g = os;
  struct b *WEAVEC_OWNED first = g;
  long v = first[0].m;
  free(first);
  return v;
}

__attribute__((noinline)) long nested(void) {
  struct row *WEAVEC_OWNED rs = calloc(1, sizeof *rs);
  if (rs == NULL)
    return -1;
  void *WEAVEC_OWNED g = rs;
  struct b *WEAVEC_OWNED c = g;
  c[0].m = 5;
  long v = c[0].m;
  free(c);
  return v;
}

__attribute__((noinline)) long scalars(void) {
  void *WEAVEC_OWNED g = calloc(1, sizeof(struct tally));
  if (g == NULL)
    return -1;
  long *WEAVEC_OWNED xs = g;
  xs[3] = 9;
  long v = xs[3];
  free(xs);
  return v;
}

WEAVEC_GUARDED int main(void) {
  printf("%ld %ld %ld %ld %ld\n", grown(), ints(), member(), nested(),
         scalars());
  return 0;
}
