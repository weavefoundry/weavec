// RFC 0041 §3, rules int-to-pointer, pointer-cast, pointer-bytes and
// union-pointer: no pointer is forged from an integer, from bytes of
// another type, or from a union member that may hold something else.
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include "Inputs/returned.h"
#include <weavec.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct pair { int a, b; };
union cell { int *p; long l; };
struct tagged { int tag; union cell c; };
void opaque(void *context);

WEAVEC_SAFE int *forge(uintptr_t x) {
  return (int *)x;                // expected-error {{an integer cannot become a pointer in a safe function [weavec-safe:int-to-pointer]}}
}

WEAVEC_SAFE int *null(void) { return (int *)0; }

WEAVEC_SAFE struct node *typed(void *v, char *WEAVEC_SIZED_BY(n) b, size_t n) {
  struct pair *p = (struct pair *)b;   // no pointers: a view of bytes
  (void)p;
  struct node *fresh = malloc(sizeof *fresh);
  free(fresh);
  return (struct node *)v;        // RFC 0054: checked where it is made. expected-error {{'v' is borrowed for this call and cannot be returned}}
}

// An allocation sized for 'char *' holds 'const char *'.
WEAVEC_SAFE size_t constNames(size_t n) {
  const char **all = calloc(n, sizeof(char *));
  if (!all)
    return 0;
  all[0] = "first";
  size_t length = strlen(all[0]);
  free(all);
  return length;
}

WEAVEC_SAFE void bytes(struct node *n, struct node *m, struct pair *q) {
  memcpy(n, m, sizeof *n);        // a copy between two struct node
  memset(n, 0, sizeof *n);        // a fill with zero
  memset(n, 1, sizeof *n);        // expected-error {{writing 'struct node' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
  memcpy(n, q, sizeof *q);        // expected-error {{[weavec-safe:pointer-bytes]}}
  unsigned char *b = (unsigned char *)n; // expected-error {{[weavec-safe:pointer-bytes]}}
  const unsigned char *c = (const unsigned char *)n;  // read-only
  (void)b;
  (void)c;
  opaque(n);                      // a function that is not safe keeps it
}

WEAVEC_SAFE int *unions(struct tagged *t, int *p) {
  long l = t->c.l;                // no pointer in the member read
  (void)l;
  t->c.p = 0;                     // written, not read
  return t->c.p;                  // expected-error {{reading union member 'p' may reinterpret another member's bytes as a pointer [weavec-safe:union-pointer]}}
}

typedef int (*unary)(int);
typedef long (*other)(long);
WEAVEC_SAFE other functions(unary f) {
  return (other)f;                // expected-error {{a function pointer cannot convert to another type in a safe function}}
}

WEAVEC_SAFE int present(unary f) { return f != NULL; }

WEAVEC_SAFE void names(char **WEAVEC_COUNTED_BY(4) dst,
                       const char *const *WEAVEC_COUNTED_BY(4) src) {
  memcpy(dst, src, 4 * sizeof *dst); // const-ness of the pointees forges nothing
}

WEAVEC_SAFE void explicit_casts(struct node *d, const struct node *s) {
  memcpy((void *)d, (const void *)s, sizeof *d); // the same type on both sides
}

// RFC 0045 §2: an allocation that becomes a 'T *' is sized by 'T' when its
// size names a type, for its block is reused for the type its size names;
// bytes of a type without pointers may be any such type's.
struct wide { long a, b, c; };
WEAVEC_SAFE void sized(size_t n) {
  struct node *a = malloc(sizeof *a);              // sized by what it holds
  struct node *b = calloc(n, sizeof(struct node)); // the same
  struct node *c = malloc(sizeof(struct wide));    // expected-error {{converting an allocation sized by 'struct wide' to 'struct node *': its block is reused for a 'struct wide' [weavec-safe:pointer-cast]}}
  long *d = malloc(n * sizeof(int));               // expected-error {{converting an allocation sized by 'int' to 'long *'}}
  char *e = malloc(sizeof(struct pair) + n);       // bytes of a type without pointers
  char *f = malloc(sizeof(struct node) + n);       // expected-error {{converting an allocation sized by 'struct node' to 'char *'}}
  struct node *g = malloc(sizeof(struct node[4])); // an array of what it holds
  free(a);
  free(b);
  free(c);
  free(d);
  free(g);
  free(e);
  free(f);
}

// '%p' prints the address and reads nothing through it (issue 116), however
// its 'void *' is written; every other use of the argument still counts.
__attribute__((format(printf, 1, 2))) void logged(const char *format, ...);
WEAVEC_SAFE void addresses(const struct node *n, int **pp, const char *format) {
  printf("node %p\n", (void *)n);
  printf("%5d %*.*f %" "p\n", 1, 2, 3, 4.0, (void *)pp);
  printf("%2$p %1$d %2$p\n", 1, (void *)n);
  logged("%s: %p", "n", (void *)n);
  printf("%n %p\n", (void *)pp, (void *)n); // expected-error {{writing 'int *' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}} expected-warning {{format specifies type 'int *'}}
  printf("%1$p %1$s\n", (void *)pp); // expected-error {{[weavec-safe:pointer-bytes]}} expected-warning {{format specifies type 'char *'}}
  printf("%d\n", 1, (void *)pp);     // expected-error {{[weavec-safe:pointer-bytes]}} expected-warning {{data argument not used by format string}}
  sscanf("1", "%p", (void *)pp);     // expected-error {{[weavec-safe:pointer-bytes]}} expected-warning {{format specifies type 'void **'}}
  printf(format, (void *)pp);        // expected-error {{[weavec-safe:pointer-bytes]}}
}

// Amendment 23: an integer that is only compared makes no pointer.
#include <signal.h>
#include <sys/mman.h>
WEAVEC_SAFE int compared(void *p, uintptr_t at, void (*handler)(int)) {
  if (p == MAP_FAILED || (void *)at != p || handler == SIG_ERR)
    return 1;
  void *kept = MAP_FAILED; // expected-error {{[weavec-safe:int-to-pointer]}}
  return p == (kept = (void *)at); // expected-error {{[weavec-safe:int-to-pointer]}}
}
