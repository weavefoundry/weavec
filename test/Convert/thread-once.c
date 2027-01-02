// A table that `pthread_once` fills (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
static pthread_once_t once = PTHREAD_ONCE_INIT;
static unsigned table[256];
static void init(void) { for (unsigned i = 0; i < 256; i++) { unsigned c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; table[i] = c; } }
static unsigned crc(const char *s) { pthread_once(&once, init); unsigned c = ~0u; for (; *s; s++) c = table[(c ^ (unsigned char)*s) & 255] ^ (c >> 8); return ~c; }
struct task { const char *text; unsigned out; };
static void *run(void *arg) { struct task *t = arg; t->out = crc(t->text); return NULL; }
int main(void) {
  struct task a = { "hello", 0 }, b = { "world", 0 }; pthread_t x, y;
  if (pthread_create(&x, NULL, run, &a)) return 1;
  if (pthread_create(&y, NULL, run, &b)) { pthread_join(x, NULL); return 1; }
  pthread_join(x, NULL); pthread_join(y, NULL);
  printf("%08x %08x\n", a.out, b.out);
}
