// RFC 0043 amendment 37: a function that sets the owner that a parameter
// points to, and does not look at it first, sets it without a question; a
// caller in the file is told if the owner may have a block, and knows what the
// call left by its result.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

static int copy(const char *text, char *WEAVEC_OWNED *out) {
  char *WEAVEC_OWNED p = strdup(text);
  if (!p)
    return -1;
  *out = p;
  return 0;
}
static int hands_on(char *WEAVEC_OWNED *out) { return copy("a", out); }
static int sometimes(char *WEAVEC_OWNED *out, int n) {
  if (n > 3) {
    *out = strdup("a");
    return 1;
  }
  return 0;
}
static int fill(int **WEAVEC_OWNED *out, size_t most) {
  int count = 0;
  int **WEAVEC_OWNED all = calloc(most, sizeof *all);
  if (!all)
    return -1;
  for (size_t i = 0; i < most; i += 2)
    count++;
  *out = all;
  return count;
}

int uses(void) {
  char *WEAVEC_OWNED s;
  if (copy("x", &s) != 0)
    return 1;
  free(s);
  return 0;
}
int uses_handed(void) {
  char *WEAVEC_OWNED s = NULL;
  if (hands_on(&s))
    return 1;
  free(s);
  return 0;
}
int uses_sometimes(void) {
  char *WEAVEC_OWNED s = NULL;
  if (!sometimes(&s, 5))
    return 1;
  free(s);
  return 0;
}
int uses_count(void) {
  int **WEAVEC_OWNED all;
  int n = fill(&all, 8);
  if (n < 0)
    return 1;
  free(all);
  return n;
}
struct pair {
  char *WEAVEC_OWNED first, *WEAVEC_OWNED second;
};
static int set_first(struct pair *p, int n) {
  if (n < 0)
    return -1;
  free(p->first);
  p->first = strdup("x");
  return 0;
}
int uses_pair(void) {
  struct pair p = {0};
  if (set_first(&p, 1))
    return 1;
  free(p.first);
  return 0;
}

// The caller's block would be lost.
int replaces(void) {
  char *WEAVEC_OWNED s = strdup("y");
  if (copy("x", &s) != 0) // expected-error {{'s' is replaced by 'copy' while it may still own its block [weavec-safe:owner-leak]}}
    return 1; // expected-error {{returning while 's' may still own its block}}
  free(s);
  return 0;
}
int leaks(void) {
  char *WEAVEC_OWNED s = NULL;
  if (copy("x", &s) == 0)
    return 1; // expected-error {{returning while 's' may still own its block}}
  free(s);
  return 0;
}
// What the function set, or was asked about, it knows.
static int twice(char *WEAVEC_OWNED *out) {
  *out = strdup("a");
  return copy("b", out); // expected-error {{'*out' is replaced by 'copy' while it may still own its block}}
}
static int each(char *WEAVEC_OWNED *out, int n) {
  for (int i = 0; i < n; i++)
    *out = strdup("a"); // expected-error {{'*out' is assigned over while it may still own its block}}
  return 0;
}
static int looks(char *WEAVEC_OWNED *out) {
  if ((*out)[0])
    return 0;
  *out = strdup("a"); // expected-error {{'*out' is assigned over while it may still own its block}}
  return 1;
}
static int another(char *WEAVEC_OWNED *out, char *WEAVEC_OWNED *more) {
  out = more;
  *out = strdup("a"); // expected-error {{'*more' is assigned over while it may still own its block}}
  return 0;
}
// A change through a copy of the pointer is not taken for none.
static int through(char *WEAVEC_OWNED *out, int n) {
  char *WEAVEC_OWNED *to = out;
  if (n > 3) {
    *to = strdup("x"); // expected-error {{'*out' is assigned over while it may still own its block}}
    return -1;
  }
  return 0;
}
int uses_through(void) {
  char *WEAVEC_OWNED s = NULL;
  if (through(&s, 5) < 0)
    return 1; // expected-error {{returning while 's' may still own its block}}
  free(s);
  return 0;
}
