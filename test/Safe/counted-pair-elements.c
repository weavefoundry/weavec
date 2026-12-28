// RFC 0042 amendment 42: a pointer and its count in one element of an array are
// a pair, if both statements name it by the same index.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <stdlib.h>
#include <weavec.h>
struct part { const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(len) data; size_t len; };
struct block { char *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) data; size_t len; };
struct row { struct part parts[4]; };
void literal(const char *WEAVEC_COUNTED_BY(n) s, size_t n) {
  struct part two[2] = {{NULL, 0}, {NULL, 0}};
  two[1].data = s;
  two[1].len = n;
  if (two[1].len) (void)two[1].data[0];
}
void element(struct block *WEAVEC_COUNTED_BY(n) blocks, size_t n, size_t i, size_t len) {
  if (i >= n || blocks[i].data) return;
  char *fresh = malloc(len);
  if (!fresh) abort();
  blocks[i].data = fresh;
  blocks[i].len = len;
}
void count_first(struct block *WEAVEC_COUNTED_BY(n) blocks, size_t n, int i, size_t len) {
  if (i < 0 || (size_t)i >= n || blocks[i].data) return;
  char *fresh = malloc(len);
  if (!fresh) abort();
  blocks[i].len = len;
  blocks[i].data = fresh;
}
void next_one(struct block *WEAVEC_COUNTED_BY(n) blocks, size_t n, size_t i, size_t len) {
  if (i + 1 >= n || blocks[i + 1].data) return;
  char *fresh = malloc(len);
  if (!fresh) abort();
  blocks[i + 1].data = fresh;
  blocks[i + 1].len = len;
}
void another(struct block *WEAVEC_COUNTED_BY(n) blocks, size_t n, size_t i, size_t j, size_t len) {
  if (i >= n || j >= n || blocks[i].data) return;
  char *fresh = malloc(len);
  if (!fresh) abort();
  blocks[i].data = fresh;
// expected-error@+1 {{'len' bounds 'data' and is assigned without it [weavec-safe:counted-pair]}}
  blocks[j].len = len;
}
void stepped(struct block *WEAVEC_COUNTED_BY(n) blocks, size_t n, size_t i, size_t len) {
  if (i + 1 >= n || blocks[i].data) return;
  char *fresh = malloc(len);
  if (!fresh) abort();
  blocks[i++].data = fresh;
// expected-error@+1 {{'len' bounds 'data' and is assigned without it [weavec-safe:counted-pair]}}
  blocks[i].len = len;
}
void changed(struct block *WEAVEC_COUNTED_BY(n) blocks, size_t n, size_t i, size_t len) {
  if (i + 1 >= n || blocks[i].data) return;
  char *fresh = malloc(len);
  if (!fresh) abort();
  blocks[i].data = fresh;
  i++;
// expected-error@+1 {{'len' bounds 'data' and is assigned without it [weavec-safe:counted-pair]}}
  blocks[i].len = len;
}
