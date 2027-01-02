// RFC 0070 §2: a function that takes a block may keep it where its declaration
// does not show (a global here). A local that the block refers to is then a
// block of its own, and a later use does not read another function's frame.
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t
// RUN: not --crash %t 2>&1 | FileCheck %s
// CHECK: 115
// CHECK: weavec: pointer-out-of-bounds at {{.*}}block-of-a-local.c:{{[0-9]+}}
// CHECK: the block was released
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct lexer {
  const char *WEAVEC_BORROWED at;
  int line;
};
static struct lexer *WEAVEC_OWNED current;

struct lexer *WEAVEC_OWNED lexer_new(const char *source WEAVEC_LIFETIMEBOUND) {
  struct lexer *lx = calloc(1, sizeof *lx);
  if (lx != NULL)
    lx->at = source;
  return lx;
}
void use(struct lexer *WEAVEC_OWNED lx) {
  free(current);
  current = lx;
}
__attribute__((noinline)) static int peek(void) {
  return current != NULL ? *current->at : -1;
}
__attribute__((noinline)) static void start(void) {
  char text[8] = "secret";
  use(lexer_new(text));
  fprintf(stderr, "%d\n", peek());
}
__attribute__((noinline)) static int clobber(int n) {
  volatile char frame[64];
  for (int i = 0; i < 64; i++)
    frame[i] = (char)(n + i);
  return frame[5];
}
int main(void) {
  start();
  clobber(65);
  fprintf(stderr, "%d\n", peek());
  free(current);
  current = NULL;
  return 0;
}
