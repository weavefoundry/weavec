// What is null gives nothing up: it is null after 'free' too, whether the
// function set it so or tested it. (RFC 0043, amendment 295.)
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct Buf {
  char *WEAVEC_OWNED text;
  size_t n;
  struct Buf *WEAVEC_OWNED next;
} Buf;
void reset(Buf *b) {
  free(b->text);
  b->text = NULL;
  b->n = 0;
}
void a1(Buf *b, const char *s) {
  free(b->text);
  b->text = NULL;
  if (!s) {
    free(b->text);
    return;
  }
  b->text = strdup(s);
}
int a2(Buf *b, int k) {
  free(b->text);
  b->text = NULL;
  if (k > 0)
    b->text = malloc(k);
  if (k > 9)
    goto out;
  return 1;
out:
  free(b->text);
  b->text = NULL;
  return 0;
}
void a3(Buf *b) {
  while (b->text) {
    free(b->text);
    b->text = NULL;
  }
  free(b->text);
  b->text = NULL;
}
void a4(Buf *b) {
  for (int i = 0; i < 3; i++) {
    free(b->text);
    b->text = NULL;
  }
}
void b1(Buf *b, int k) {
// expected-error@+1 {{'b->text' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  b->text = NULL;
  if (k)
    b->text = strdup("a");
  free(b->text);
  if (b->text)
// expected-error@+1 {{'b->text' is used after it was released by 'free' [weavec-safe:owner-moved]}}
    puts(b->text);
// expected-error@+1 {{'b->text' is left moved when 'b1' returns [weavec-safe:owner-moved]}}
}
void b2(Buf *b) {
  free(b->text);
  b->text = NULL;
  for (int i = 0; i < 3; i++) {
// expected-error@+1 {{'b->text' is used after it may have been released by 'free' [weavec-safe:owner-moved]}}
    free(b->text);
    if (i == 1)
      b->text = strdup("a");
  }
// expected-error@+1 {{'b->text' is left moved when 'b2' returns [weavec-safe:owner-moved]}}
}
Buf *WEAVEC_OWNED a5(Buf *b) {
  if (b->next)
    return NULL;
  return b->next;
}
void a6(Buf *b, Buf *c) {
  if (b->next == NULL && c->next == NULL)
    c->next = b->next;
}
void a7(void) {
  Buf b = {0};
  free(b.text);
  free(b.text);
  b.text = strdup("x");
  reset(&b);
  free(b.text);
}
void b3(void) {
  Buf b = {0};
  b.text = strdup("x");
  free(b.text);
// expected-error@+1 {{'b.text' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  free(b.text);
}
void b4(Buf *b) {
  b->next = NULL;
  Buf *n = calloc(1, sizeof *n);
  if (!n)
    return;
  b->next = n;
  free(b->next);
// expected-error@+1 {{'b->next' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  free(b->next);
}
void c1(Buf *n) {
  free(n->text);
  n->text = NULL;
  free(n->text);
  if (n->text != NULL)
    puts(n->text);
}
void c2(Buf *n) {
  free(n->text);
  n->text = NULL;
  free(n->text);
}
void c3(Buf *n) {
  if (n->text)
    return;
  free(n->text);
  if (n->text)
    puts(n->text);
}
void c4(Buf *n) {
  free(n->text);
  n->text = NULL;
  if (n->text != NULL)
    puts(n->text);
}
void d1(Buf *n) {
  free(n->text);
  if (n->text != NULL)
// expected-error@+1 {{'n->text' is used after it was released by 'free' [weavec-safe:owner-moved]}}
    puts(n->text);
// expected-error@+1 {{'n->text' is left moved when 'd1' returns [weavec-safe:owner-moved]}}
}
