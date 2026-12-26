// RFC 0042 amendment 32: a definition (or a later declaration) that says
// nothing of a pointer means what an earlier declaration says of it, with its
// own names for the parameters. One that says something else is an error.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct text {
  char *WEAVEC_OWNED bytes;
};
void take(char *WEAVEC_OWNED p);
void text_clear(struct text *WEAVEC_DROPS t);
int sum(const int *WEAVEC_COUNTED_BY(count) values, size_t count);
char *WEAVEC_OWNED copy(const char *WEAVEC_NULL_TERMINATED);
int make(char *WEAVEC_OWNED *out);
static int first(const int *WEAVEC_COUNTED_BY(n), size_t n);
void give(char *WEAVEC_OWNED p);
int unnamed(const int *WEAVEC_COUNTED_BY(n) values, size_t n);
const char *end_of(const char *WEAVEC_COUNTED_BY(n) text WEAVEC_LIFETIMEBOUND,
                   size_t n);

void take(char *p) { free(p); }
void text_clear(struct text *t) {
  free(t->bytes);
  t->bytes = NULL;
}
int sum(const int *const v, size_t n) {
  int total = 0;
  for (size_t i = 0; i < n; i++)
    total += v[i];
  return total;
}
char *copy(const char *text) { return strdup(text); }
int make(char **out) {
  *out = copy("x");
  return *out ? 0 : -1;
}
static int first(const int *v, size_t length) { return length ? v[0] : 0; }
void give(char *p) {} // expected-error {{'p' may still own its block}}
// expected-error@+1 {{this declaration of 'unnamed' gives its pointers other bounds than an earlier one}}
int unnamed(const int *WEAVEC_COUNTED_BY(2) values, size_t n) {
  return n ? values[0] : 0;
}

int use(void) {
  int a[2] = {1, 2};
  char *c = copy("x");
  take(c);
  char *d = NULL;
  if (make(&d) == 0)
    take(d);
  return sum(a, 2) + first(a, 2);
}
int leaks(void) {
  char *c = copy("x");
  return c != NULL; // expected-error {{'c' may still own its block}}
}
const char *end_of(const char *t, size_t length) { return t + length; }
