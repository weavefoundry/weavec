// RFC 0063 amendment 4: what a function returns may be known by the tests
// around the 'return', or before it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

long copy_line(const char *in, char *WEAVEC_OWNED_IF(return > 0) *out) {
  long n = (long)strlen(in);
  char *p = strdup(in);
  if (!p)
    return -1;
  if (n > 0) {
    *out = p;
    return n;
  }
  free(p);
  return 0;
}

long read_line(FILE *f, char *WEAVEC_OWNED_IF(return > 0) *out) {
  char buf[64];
  if (!fgets(buf, sizeof buf, f))
    return -1;
  long n = (long)strlen(buf);
  if (n == 0)
    return n;
  if (n < 0)
    return n;
  char *p = strdup(buf);
  if (!p)
    return -1;
  *out = p;
  return n;
}

long bad(const char *in, char *WEAVEC_OWNED_IF(return > 0) *out) {
  long n = (long)strlen(in);
  char *p = strdup(in);
  if (!p)
    return -1;
  *out = p;
  return n; // expected-error {{returning 'n', which may be negative, while '*out' may own a block, and with 'WEAVEC_OWNED_IF(return > 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
}

long bad2(const char *in, char *WEAVEC_OWNED_IF(return > 0) *out) {
  long n = (long)strlen(in);
  if (n < 0)
    return -1;
  char *p = strdup(in);
  if (!p)
    return -1;
  *out = p;
  return n; // expected-error {{returning 'n', which may be 0, while '*out' may own a block, and with 'WEAVEC_OWNED_IF(return > 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
}

long bad3(const char *in, char *WEAVEC_OWNED_IF(return > 0) *out) {
  long n = (long)strlen(in);
  if (n <= 0)
    return -1;
  char *p = strdup(in);
  if (!p)
    return -1;
  *out = p;
  n -= 5;
  return n; // expected-error {{returning 'n', which may be negative, while '*out' may own a block, and with 'WEAVEC_OWNED_IF(return > 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
}

long bad4(const char *in, char *WEAVEC_OWNED_IF(return > 0) *out) {
  long n = (long)strlen(in);
  if (n <= 0)
    return -1;
  char *p = strdup(in);
  if (!p)
    return -1;
  *out = p;
  for (;;) {
    if (n < -10)
      return n; // expected-error {{returning 'n', which may be negative, while '*out' may own a block, and with 'WEAVEC_OWNED_IF(return > 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
    --n;
  }
}
